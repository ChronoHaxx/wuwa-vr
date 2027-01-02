#!/usr/bin/env python3
"""Build the SteamVR recorder (launcher/dev/steamvr-capture/record.cpp) and run its self-tests.

    python dev/build-recorder.py [--out builds/next-release-1.2.4/recorder]

Builds in %TEMP%/wuwa-recorder-build (the system SSD, not the USB drive), then runs the GPU and encoder
self-tests: side by side, the showcase view, a 1440p High-profile encode, and the largest side-by-side
video (4096x2048) with a sound track, the sound mixer and the microphone list, then crash safety: a killed writer and a blocked capture loop must
leave playable files (checked with ffprobe when present). Pictures that stay on the graphics card and the older path
through main memory are both tested. With --out, the tested
wuwa-recorder.exe is copied there (for dev/candidate.py --recorder or a release). No game or VR access.
"""
import argparse
import os
import re
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

REPO = Path(__file__).resolve().parents[1]
SOURCE = REPO / 'launcher/dev/steamvr-capture'
CMAKE = Path(r'C:\Program Files\CMake\bin\cmake.exe')
FFPROBE = r'C:\Users\ChronoHax\ffmpeg-2023-11-02-git-4dbfb52230-full_build\bin\ffprobe.exe'


def run(*command, **environment):
    print('>', *(f'{k}={v}' for k, v in environment.items()), ' '.join(str(c) for c in command), flush=True)
    subprocess.run([str(c) for c in command], check=True, env={**os.environ, **environment})


def fake_openvr(upstream: Path, folder: Path):
    """fake-openvr.cpp implements a few of OpenVR's functions; the header says what the others are: they do nothing."""
    text = re.sub(r'/\*.*?\*/|//[^\n]*', '', (upstream / 'UEVR/dependencies/openvr/headers/openvr.h').read_text(encoding='utf-8'), flags=re.S)
    own = set(re.findall(r'(\w+)\([^;{]*\) override \{', (SOURCE / 'fake-openvr.cpp').read_text(encoding='utf-8')))
    folder.mkdir(parents=True, exist_ok=True)
    for name in ('System', 'Compositor'):
        body = text.split(f'class IVR{name}\n', 1)[1].split('\n};', 1)[0]
        lines = []
        for returns, function, arguments in re.findall(r'virtual\s+([^;(]*?)(\w+)\s*\(([^;]*?)\)\s*=\s*0\s*;', body):
            if function not in own:
                arguments = re.sub(r'\s*=\s*[^,]+', '', ' '.join(arguments.split()))
                done = '{}' if returns.strip() == 'void' else '{ return {}; }'
                lines.append(f'{" ".join(returns.split())} {function}({arguments}) override {done}')
        (folder / f'fake_{name.lower()}.inc').write_text('\n'.join(lines) + '\n', encoding='utf-8')


def main(argv=None) -> int:
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument('--upstream', type=Path, default=REPO.parent / 'upstream', help='the workspace folder with the UEVR checkout')
    p.add_argument('--out', type=Path, help='folder for the tested wuwa-recorder.exe')
    a = p.parse_args(argv)
    cmake = CMAKE if CMAKE.exists() else shutil.which('cmake')
    if not cmake:
        sys.exit('CMake is missing')
    build = Path(os.environ.get('TEMP', tempfile.gettempdir())) / 'wuwa-recorder-build'
    fake_openvr(a.upstream, build / 'fake')
    run(cmake, '-S', SOURCE, '-B', build, '-G', 'Visual Studio 17 2022', '-A', 'x64',
        f'-DWUWA_UPSTREAM={a.upstream.as_posix()}', f'-DWUWA_FAKE_OPENVR={(build / "fake").as_posix()}')
    run(cmake, '--build', build, '--config', 'Release', '--target', 'wuwa-recorder', 'fake-openvr', '--', '/m', '/v:minimal')
    exe = build / 'Release/wuwa-recorder.exe'
    with tempfile.TemporaryDirectory(prefix='wuwa-recorder-test ') as scratch:
        run(exe, '--self-test', Path(scratch) / 'sbs.mp4', '60')
        run(exe, '--self-test-showcase', Path(scratch) / 'showcase.mp4')
        # 2048 px per eye (4096x2048) with a sound track, and 1.2 s of real loopback when there is an output.
        run(exe, '--self-test-large', Path(scratch) / 'large.mp4')
        # Pictures that stay on the graphics card (4.0.1): the trial each recording starts with (and drivers that crash
        # or hang on it), the older path through main memory, the same even frame times
        # from both, and no picture in another one's place when they come fast.
        run(exe, '--self-test-card')
        run(exe, '--self-test-large', Path(scratch) / 'large-memory.mp4', WUWA_RECORDER_PICTURE='memory')
        run(exe, '--self-test-times', Path(scratch) / 'times')
        run(exe, '--self-test-order', Path(scratch) / 'order')
        # The GPU memory counters gpu.jsonl reads (1.2.7): the card in use, and this process's share of it.
        run(exe, '--self-test-gpu-memory')
        # The sound mixer (1.2.6): what the PC plays and a microphone, placed by time; synthetic, no devices.
        run(exe, '--self-test-mixer')
        # The microphone list the launcher shows (it may be empty).
        run(exe, '--list-microphones')
        # Crash safety (19 Oct 2026): a recorder killed mid-part, and one whose capture loop blocks, still leave a
        # playable file (fragmented MP4; the watchdog closes the file and writes the report).
        run(exe, '--self-test-kill', Path(scratch) / 'killed.mp4')
        run(exe, '--self-test-stall', Path(scratch) / 'stalled')
        run(exe, '--self-test-stall', Path(scratch) / 'locked', WUWA_RECORDER_TRIAL='locked')
        run(exe, '--self-test-kill', Path(scratch) / 'killed-memory.mp4', WUWA_RECORDER_PICTURE='memory')
        run(exe, '--self-test-stall', Path(scratch) / 'stalled-memory', WUWA_RECORDER_PICTURE='memory')
        # Whole recordings in every style, with a stand-in for SteamVR.
        run(sys.executable, REPO / 'dev/test-recorder-loop.py', exe, build / 'Release/fake-openvr.dll')
        ffprobe = shutil.which('ffprobe') or FFPROBE
        if Path(ffprobe).is_file():
            for name in ('killed.mp4', 'killed-memory.mp4', 'stalled/clean-sbs.mp4', 'stalled-memory/clean-sbs.mp4', 'locked/clean-sbs.mp4',
                         'large.mp4', 'large-memory.mp4'):
                video = Path(scratch) / name
                frames = subprocess.run([ffprobe, '-v', 'error', '-count_frames', '-select_streams', 'v:0', '-show_entries',
                                         'stream=nb_read_frames', '-of', 'csv=p=0', str(video)],
                                        capture_output=True, text=True, check=True).stdout.strip()
                print(f'ffprobe decodes {frames} frames of {video.name}', flush=True)
                if not frames.isdigit() or int(frames) < 40:
                    sys.exit(f'{video} does not decode: {frames!r}')
    if a.out:
        a.out.mkdir(parents=True, exist_ok=True)
        shutil.copy2(exe, a.out / exe.name)
        print('tested recorder:', a.out / exe.name)
    return 0


if __name__ == '__main__':
    sys.exit(main())
