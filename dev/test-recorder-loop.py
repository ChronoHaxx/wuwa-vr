#!/usr/bin/env python3
"""Whole recordings with the real recorder and a stand-in for SteamVR (launcher/dev/steamvr-capture/fake-openvr.cpp).

    python dev/test-recorder-loop.py RECORDER.exe FAKE.dll [folder]

A "game" shows numbered pictures at 40 a second and loses the scene for 0.8 s in the middle (or for 1.5 s right at the
start, as a loading screen does). Every style must give an even video in which each place shows the picture of its time, the pause holds the last one, and the report is right; both with
pictures that stay on the graphics card and through main memory. No headset, SteamVR or game. dev/build-recorder.py runs it.
"""
import json
import os
import subprocess
import sys
import tempfile
import time
from pathlib import Path

GAME, PAUSE, SECONDS = 40, (1500, 2300), 4


def record(exe, dll, folder, name, options, fps, width, memory=False, stop_after=None, trial='', pause=PAUSE, picture=87, **more):
    out, stop = folder / name, folder / f'{name}.stop'
    env = {**os.environ, 'FAKE_GAME_PID': str(os.getpid()), 'FAKE_GAME_FPS': str(GAME),
           'FAKE_PAUSE_FROM': str(pause[0]), 'FAKE_PAUSE_TO': str(pause[1]), 'FAKE_FORMAT': str(picture)}
    env.pop('WUWA_RECORDER_PICTURE', None)
    env['WUWA_RECORDER_TRIAL'] = trial
    env.update(more)
    if memory and not trial:
        env['WUWA_RECORDER_PICTURE'] = 'memory'
    p = subprocess.Popen([str(exe), *options, str(dll), str(os.getpid()), str(out), str(SECONDS), str(fps), str(width), str(stop)],
                         stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True, env=env)
    if stop_after:
        while not (out / 'frames.jsonl').exists() and p.poll() is None:
            time.sleep(.02)
        # From its first second on the report says what this is, for a PC that crashes before the end.
        time.sleep(.5)
        early = json.loads((out / 'recording.json').read_text(encoding='utf-8'))
        if early.get('status') != 'recording' or not early.get('started_unix_ms'):
            raise AssertionError(f'{name}: no report while recording: {early}')
        time.sleep(stop_after)
        stop.write_text('')
    said = p.communicate(timeout=SECONDS + 60)[0]
    if p.returncode:
        raise AssertionError(f'{name}: exit {p.returncode}: {said[-400:]}')
    return out, json.loads((out / 'recording.json').read_text(encoding='utf-8'))


def check(exe, out, report, video, eyes, fps, memory=False, stopped=False):
    wrong = []
    rows = [json.loads(line) for line in (out / 'frames.jsonl').read_text(encoding='utf-8').splitlines()]
    seen = json.loads(subprocess.run([str(exe), '--read-numbers', str(out / video), str(eyes)], capture_output=True, text=True, check=True).stdout)
    if report['picture']['path'] != ('main memory' if memory else 'graphics card'):
        wrong.append(f"pictures went another way: {report['picture']}")
    if report['picture']['left_out'] or report['picture'].get('skipped'):
        wrong.append(f"pictures left out: {report['picture']}")
    if report['end_reason'] != ('stopped' if stopped else 'time_limit') or len(report['scene_pauses']) != (0 if stopped else 1):
        wrong.append(f"report: {report['end_reason']}, pauses {report['scene_pauses']}")
    length = rows[-1]['video_seconds'] if stopped else SECONDS
    if abs(len(seen) - length * fps) > 3:
        wrong.append(f'{len(seen)} pictures for {length:.2f} s at {fps}')
    if any(abs(t - i * 1000 / fps) > 2 for i, (_, t) in enumerate(seen)):
        wrong.append('uneven times')
    if any(n < 0 for n, _ in seen):
        wrong.append(f'unreadable pictures at {[i for i, (n, _) in enumerate(seen) if n < 0][:8]}')
    # The game's frame at a place, from the recorder's own rows (scene_frame): the row nearest to the place's time.
    off = []
    for i, (number, _) in enumerate(seen):
        t = i / fps
        now = max((k for k, r in enumerate(rows) if r['video_seconds'] <= t + .5 / fps + 1e-4), default=0)
        shows = [(r['scene_frame'] - 1000) % 256 for r in rows[now:now + (2 if memory else 1)]]
        # Half a millisecond either side of a place's edge a neighbour is right too. In a gap the card path holds the
        # picture before it; the older path shows the one after it.
        if min(abs(number - n) for n in shows) > 1:
            off.append((i, number, shows))
    if off:
        wrong.append(f'{len(off)} places show another picture (place, shown, expected): {off[:8]}')
    print(f"{out.name}: {len(seen)} pictures at {fps}, {report['picture']}" + (': ' + '; '.join(wrong) if wrong else ': right'), flush=True)
    return not wrong


def check_busy(exe, out, report, fps, busy):
    """A card too busy for a second (1 Jan 2027): the last picture stays up, and every later one is in its own place.
    Before, the second was cut out of the video, and the picture ran ahead of the sound from then on."""
    wrong = []
    rows = [json.loads(line) for line in (out / 'frames.jsonl').read_text(encoding='utf-8').splitlines()]
    seen = json.loads(subprocess.run([str(exe), '--read-numbers', str(out / 'clean-sbs.mp4'), '2'], capture_output=True, text=True, check=True).stdout)
    lost = report['picture']['skipped'] + report['picture']['left_out']
    if report['picture']['path'] != 'graphics card' or lost < busy * fps / 8:
        wrong.append(f"the card was not busy: {report['picture']}")
    if abs(seen[-1][1] - (SECONDS * 1000 - 1000 / fps)) > 70:
        wrong.append(f'the video ends at {seen[-1][1]:.0f} ms')
    # After the gap the old picture stays until the first new one is there.
    gap = max(zip(rows, rows[1:]), key=lambda ab: ab[1]['video_seconds'] - ab[0]['video_seconds'])
    held = (gap[0]['video_seconds'] * 1000 - 40, gap[1]['video_seconds'] * 1000 + 20)
    late = [(round(t), n) for n, t in seen if not held[0] < t < held[1] and min((abs(n - (r['scene_frame'] - 1000) % 256) for r in rows if abs(r['video_seconds'] * 1000 - t) < 60), default=0) > 2]
    if late:
        wrong.append(f'{len(late)} pictures at a wrong time: {late[:6]}')
    print(f"{out.name}: {len(seen)} pictures, last at {seen[-1][1]:.0f} ms, {report['picture']}" + (': ' + '; '.join(wrong) if wrong else ': right'), flush=True)
    return not wrong


def main():
    exe, dll = Path(sys.argv[1]).resolve(), Path(sys.argv[2]).resolve()
    with tempfile.TemporaryDirectory(prefix='wuwa-recorder-loop ') as scratch:
        folder = Path(sys.argv[3]).resolve() if len(sys.argv) > 3 else Path(scratch)
        good = True
        for name, options, video, eyes, fps, width, more in (
                ('sbs', [], 'clean-sbs.mp4', 2, 30, 2048, {}),
                ('sbs-memory', [], 'clean-sbs.mp4', 2, 30, 2048, {'memory': True}),
                # The next part of a long recording goes the way the first one went, without another trial: a driver that
                # would crash on it does not matter.
                ('sbs-part2', [], 'clean-sbs.mp4', 2, 30, 2048, {'trial': 'crash', 'stop_after': 1.0}),
                ('sbs-memory-part2', [], 'clean-sbs.mp4', 2, 30, 2048, {'as_memory': True, 'stop_after': 1.0}),
                ('late', [], 'clean-sbs.mp4', 2, 30, 1024, {'pause': (0, 1500), 'picture': 28}),
                ('eye', ['--eye=left', '--sound'], 'left-eye.mp4', 1, 60, 1024, {'picture': 29}),
                ('showcase', ['--showcase', '--pitch=0'], 'showcase.mp4', 1, 60, 2048, {'picture': 91}),
                ('showcase-memory', ['--showcase', '--pitch=0'], 'showcase.mp4', 1, 60, 1024, {'memory': True}),
                ('stopped', [], 'clean-sbs.mp4', 2, 30, 1024, {'stop_after': 1.0}),
                # A driver that crashes on the trial: the recording goes through main memory and says why.
                ('driver-crash', [], 'clean-sbs.mp4', 2, 30, 1024, {'memory': True, 'trial': 'crash', 'stop_after': 1.0})):
            memory = more.pop('as_memory', False) or more.get('memory', False)
            out, report = record(exe, dll, folder, name, options, fps, width, **more)
            good &= check(exe, out, report, video, eyes, fps, memory, 'stop_after' in more)
        out, report = record(exe, dll, folder, 'busy', [], 30, 2048, pause=(90000, 90001), WUWA_RECORDER_TEST_FULL='1500-2500')
        good &= check_busy(exe, out, report, 30, 1)
        # A drive that is nearly full ends the recording, whole and with its reason.
        out, report = record(exe, dll, folder, 'disk-low', [], 30, 1024, WUWA_RECORDER_MIN_FREE_MB=str(10 ** 9))
        ok = report['end_reason'] == 'disk_low' and report['status'] == 'recorded' and (out / 'clean-sbs.mp4').stat().st_size > 1000 and not list(out.glob('*.new'))
        print('disk-low:', report['end_reason'], 'right' if ok else 'WRONG', flush=True)
        good &= ok
    return 0 if good else 1


if __name__ == '__main__':
    sys.exit(main())
