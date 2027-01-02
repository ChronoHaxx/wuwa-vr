"""A recording of more than 5 minutes: one video, the mod's camera data in pieces beside it (4.0.1)."""
import argparse
import contextlib
import importlib.util
import json
from pathlib import Path
import tempfile
import threading
import time
import types
import unittest
from unittest.mock import patch

spec = importlib.util.spec_from_file_location('record_long', Path(__file__).with_name('record-wuwa.py'))
r = importlib.util.module_from_spec(spec)
spec.loader.exec_module(r)
now = lambda: int(time.time() * 1000)


class Game:
    """The mod's side of record_motion: a row every 20 ms into one file at a time; refuses a second one while one runs."""
    def __init__(self, profile, hang=()):
        self.profile, self.pid, self.hang = profile, 4242, set(hang)
        self.asked, self.active, self.count, self.quest = [], None, 0, 'A'
        (profile / 'recordings').mkdir(parents=True)

    def assert_live(self):
        return {}

    @contextlib.contextmanager
    def exclusive(self):
        yield

    def request(self, op, seconds=0, recording_id=None):
        assert op == 'record_motion'
        self.asked.append(seconds)
        if len(self.asked) in self.hang:
            raise TimeoutError('no answer')
        if not seconds:
            if self.active:
                self.active['stop'].set(); self.active['thread'].join(); self.active = None
            return {}
        if self.active:
            raise RuntimeError('A motion recording is already active')
        self.count += 1
        path, stop, name = self.profile / f'recordings/motion-{self.count}.jsonl', threading.Event(), f'id{self.count}'

        def write():
            rows = 0
            with path.open('w', encoding='utf-8') as file:
                file.write(json.dumps({'type': 'header', 'id': name}) + '\n')
                while not stop.wait(.02):
                    scene = {'full': True, 'texts': {'UiView_Quest/Text': self.quest}} if rows % 5 == 0 else None
                    file.write(json.dumps({'type': 'frame', 'unix_ms': now(), 'camera': {'n': rows, 'scene': scene}}) + '\n'); file.flush(); rows += 1
        thread = threading.Thread(target=write); thread.start()
        self.active = dict(stop=stop, thread=thread)
        return {'recording': {'id': name, 'path': str(path)}}


class LongRecording(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory(prefix='WuWa long '); self.addCleanup(temp.cleanup)
        self.root = Path(temp.name); self.out = self.root / 'rec'
        self.game = None

    def record(self, video_seconds=2.3, seconds=1800, hang=(), crash=None, piece=.5):
        self.game = Game(self.root / 'profile', hang)

        def recorder(command, **_):
            self.out.mkdir(); start = now()
            (self.out / 'recording.json').write_text(json.dumps({'status': 'recording', 'started_unix_ms': start}))
            with (self.out / 'frames.jsonl').open('w') as frames:
                n = 0
                while (now() - start) / 1000 < video_seconds:
                    t = now(); frames.write(json.dumps({'frame': n, 'video_seconds': (t - start) / 1000, 'capture_begin_ms': t, 'capture_end_ms': t}) + '\n')
                    frames.flush(); n += 1; time.sleep(1 / 60)
                    if (now() - start) / 1000 > video_seconds / 2:
                        self.game.quest = 'B'
                    if crash and (now() - start) / 1000 > crash:
                        self.there = {p.name for p in self.out.iterdir()}   # what a dead PC would leave
                        raise KeyboardInterrupt
            (self.out / 'recording.json').write_text(json.dumps({'status': 'recorded', 'end_reason': 'time_limit', 'started_unix_ms': start}))
            return types.SimpleNamespace(returncode=0, stderr='')
        args = argparse.Namespace(output=self.out, seconds=seconds, fps=30, eye_width=2048, pid=None, profile=None, video_only=False,
                                  stop_file=self.root / 'stop', style='sbs')
        with patch.object(r.live, 'LiveTest', lambda **_: self.game), patch.object(r, 'recorder_command', lambda a, c: ('steamvr', ['x'])), \
             patch.object(r.subprocess, 'run', recorder), patch.object(r, 'PIECE_SECONDS', piece):
            return r.record(args)

    def page(self, name):
        text = (self.out / name).read_text(encoding='utf-8')
        return json.loads(text.split('<script id="data" type="application/json">')[1].split('</script>')[0]), text

    def tearDown(self):
        if self.game and self.game.active:
            self.game.request('record_motion')

    def test_one_video_with_its_camera_data_in_pieces(self):
        self.assertEqual(self.record().name, 'replay.html')
        pieces = sorted(p.name for p in self.out.glob('motion*.jsonl'))
        self.assertGreaterEqual(len(pieces), 4); self.assertIn('motion.jsonl', pieces); self.assertIn('motion-2.jsonl', pieces)
        self.assertEqual(len(list(self.out.glob('replay*.html'))), len(pieces), 'each piece has its page')
        self.assertTrue(all(s in (0, 300) for s in self.game.asked), 'the mod takes 300 s at most')
        covered = []
        for n in range(1, len(pieces) + 1):
            data, text = self.page(r.piece_name('replay.html', n))
            self.assertTrue(data['frames'] and data['samples'], f'page {n}')
            self.assertIn('id="recording-piece"', text)
            covered += [f['time'] for f in data['frames']]
        frames = [json.loads(line)['video_seconds'] for line in (self.out / 'frames.jsonl').read_text().splitlines()]
        self.assertEqual(covered, sorted(set(covered)), 'no picture on two pages')
        self.assertGreater(len(covered), .8 * len(frames)); self.assertGreater(covered[-1], frames[-1] - .1)
        report = json.loads((self.out / 'replay.json').read_text())
        self.assertEqual(len(report['pieces']), len(pieces)); self.assertIsNone(report['error']); self.assertEqual(report['purpose'], 'playtest')
        self.assertFalse(list(self.out.glob('*.new')))

    def test_what_the_game_showed_is_listed_once_across_the_pieces(self):
        self.record()
        rows = [json.loads(line) for line in (self.out / 'scene.jsonl').read_text(encoding='utf-8').splitlines()]
        self.assertEqual([next(iter(row['set'].values())) for row in rows], ['A', 'B'])
        self.assertAlmostEqual(rows[1]['t'], 2.3 / 2, delta=.35)
        before = (self.out / 'scene.txt').read_text(encoding='utf-8')
        self.assertEqual(r.scene_module().write(self.out), 2, 'the same when made again from the files')
        self.assertEqual((self.out / 'scene.txt').read_text(encoding='utf-8'), before)

    def test_a_game_that_does_not_answer_at_a_change_costs_camera_data_not_the_video(self):
        with patch.object(threading.Event, 'wait', lambda self, t=None, wait=threading.Event.wait: wait(self, .5 if t == 10 else t)):
            self.record(hang=(3,))    # the second piece cannot start
        report = json.loads((self.out / 'replay.json').read_text())
        self.assertIn('no answer', report['motion_trouble'][0]); self.assertGreaterEqual(len(report['pieces']), 2)

    def test_a_crash_keeps_the_pieces_finished_before_it(self):
        with self.assertRaises(KeyboardInterrupt):
            self.record(crash=1.7)
        self.assertLessEqual({'motion.jsonl', 'motion-2.jsonl', 'replay.html', 'replay.json', 'recording.json'}, self.there)

    def test_a_short_recording_is_what_it_always_was(self):
        self.record(video_seconds=.6, seconds=120)
        self.assertEqual(self.game.asked, [130, 0])
        self.assertEqual([p.name for p in self.out.glob('motion*')], ['motion.jsonl'])
        data, text = self.page('replay.html')
        self.assertTrue(data['samples']); self.assertNotIn('recording-piece', text)
        self.assertNotIn('pieces', json.loads((self.out / 'replay.json').read_text()))
        self.assertTrue((self.out / 'scene.txt').is_file())

    def test_the_longest_part_is_an_hour(self):
        for seconds in (0, 3601, 1.5):
            with self.assertRaises(ValueError):
                self.record(seconds=seconds)
            self.game = None; (self.root / 'profile/recordings').rmdir(); (self.root / 'profile').rmdir()


if __name__ == '__main__':
    unittest.main()
