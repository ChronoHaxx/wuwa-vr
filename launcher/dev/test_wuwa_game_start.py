"""Inert filesystem/settings tests. Never launch Steam, inject, or read a real profile."""
import importlib.util
import json
import subprocess
import tempfile
import threading
import unittest
from pathlib import Path
from unittest.mock import patch


def load(name):
    spec = importlib.util.spec_from_file_location(name, Path(__file__).with_name(name + '.py'))
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


game = load('wuwa_game_start')
player = load('wuwa_player')


class SteamStartTests(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory(prefix='wuwa-steam-fixture-')
        self.addCleanup(self.temp.cleanup)
        self.root = Path(self.temp.name)
        self.apps = self.root / 'steamapps'
        self.install = self.apps / 'common/Wuthering Waves'
        self.bootstrap = self.install / 'Wuthering Waves.exe'
        self.shipping = self.install / 'Client/Binaries/Win64/Client-Win64-Shipping.exe'
        for file in (self.bootstrap, self.shipping):
            file.parent.mkdir(parents=True, exist_ok=True)
            file.write_text('inert fixture, never execute')
        self.manifest = self.apps / 'appmanifest_3513350.acf'
        self.manifest.write_text('"AppState" { "appid" "3513350" "installdir" "Wuthering Waves" }')
        self.official = self.root / 'official/launcher.exe'
        self.official.parent.mkdir()
        self.official.write_text('inert fixture')

    def test_exact_identity_and_required_shipping(self):
        self.assertEqual(game.validate_steam(str(self.bootstrap)), str(self.bootstrap))
        self.shipping.unlink()
        with self.assertRaises(ValueError):
            game.validate_steam(str(self.bootstrap))

    def test_manifest_mismatch_duplicate_and_path_rejection(self):
        for text in ('"appid" "123" "installdir" "Wuthering Waves"',
                     '"appid" "3513350" "installdir" "Other Game"',
                     '"appid" "3513350" "appid" "3513350" "installdir" "Wuthering Waves"'):
            self.manifest.write_text(text)
            with self.assertRaises(ValueError):
                game.validate_steam(str(self.bootstrap))
        for path in ('Wuthering Waves.exe', r'\\server\steamapps\common\Wuthering Waves\Wuthering Waves.exe', str(self.bootstrap) + '\n'):
            # Trailing whitespace is harmlessly trimmed by the settings contract;
            # injected embedded newlines are rejected.
            if path.endswith('\n'):
                path = str(self.bootstrap).replace('common', 'com\nmon')
            with self.assertRaises(ValueError):
                game.validate_steam(path)

    def test_library_metadata_discovers_valid_install_only(self):
        other = self.root / 'Steam client'
        (other / 'steamapps').mkdir(parents=True)
        escaped = str(self.root).replace('\\', '\\\\')
        (other / 'steamapps/libraryfolders.vdf').write_text('"libraryfolders" { "1" { "path" "' + escaped + '" } }')
        self.assertEqual(game.steam_candidates([str(other)]), [str(self.bootstrap)])
        self.manifest.write_text('"appid" "3513350" "installdir" "../../elsewhere"')
        self.assertEqual(game.steam_candidates([str(other)]), [])

    def test_saved_choices_are_not_replaced_by_discovery(self):
        detected = [{'kind': 'steam', 'path': str(self.bootstrap)}, {'kind': 'official', 'path': str(self.official)}]
        for mode, path in (('manual', ''), ('launcher', str(self.official)), ('steam', str(self.bootstrap))):
            with patch.object(player, 'detect_games', return_value=detected), patch.object(player, 'settings', return_value={'gameStart': mode, 'gameLauncher': path}):
                actual = player.game_status()
                self.assertEqual((actual['mode'], actual['problem']), (mode, ''))
                self.assertEqual(Path(actual['launcher']).resolve(), Path(path).resolve())
        with patch.object(player, 'detect_games', return_value=detected), patch.object(player, 'settings', return_value={'gameStart': 'steam', 'gameLauncher': str(self.root / 'missing.exe')}):
            actual = player.game_status()
            self.assertEqual(actual['mode'], 'steam')
            self.assertTrue(actual['problem'])

    def test_settings_endpoint_validates_before_save(self):
        handler = object.__new__(player.Handler)
        with patch.object(player, 'save_settings') as save, patch.dict(player.JOB, running=False):
            self.assertTrue(handler.post_action('/api/settings', {'gameStart': 'steam', 'gameLauncher': str(self.bootstrap)})['ok'])
            save.assert_called_once_with({'gameStart': 'steam', 'gameLauncher': str(self.bootstrap)})
            save.reset_mock()
            with self.assertRaises(ValueError):
                handler.post_action('/api/settings', {'gameStart': 'steam', 'gameLauncher': str(self.official)})
            save.assert_not_called()

    def test_missing_saved_choice_only_defaults_to_sole_steam(self):
        with patch.object(player, 'settings', return_value={}), patch.object(player, 'detect_games', return_value=[{'kind': 'steam', 'path': str(self.bootstrap)}]):
            self.assertEqual(player.game_status()['mode'], 'steam')
        with patch.object(player, 'settings', return_value={}), patch.object(player, 'detect_games', return_value=[{'kind': 'steam', 'path': str(self.bootstrap)}, {'kind': 'official', 'path': str(self.official)}]):
            self.assertTrue(player.game_status()['problem'])
        with patch.object(player, 'settings', return_value={'gameStart': 'unknown'}), patch.object(player, 'detect_games', return_value=[{'kind': 'steam', 'path': str(self.bootstrap)}]):
            self.assertTrue(player.game_status()['problem'])


class SavedSettingsTests(unittest.TestCase):
    """settings.json: the game's location and the risk tick (28 Dec 2026)."""
    good = {'gameStart': 'launcher', 'gameLauncher': r'D:\Games\Wuthering Waves\launcher.exe', 'riskAcknowledgedAt': '2026-12-01', 'newerField': 'x'}

    def setUp(self):
        temp = tempfile.TemporaryDirectory(prefix='wuwa-settings-')
        self.addCleanup(temp.cleanup)
        self.root = Path(temp.name)
        before = player.CONFIG
        self.addCleanup(setattr, player, 'CONFIG', before)
        player.CONFIG = player.Config(app=Path(__file__).parents[1], data=self.root, profile=self.root / 'profile')
        self.file = player.config().settings_file

    def saved(self):
        return {k: v for k, v in json.loads(self.file.read_text(encoding='utf-8')).items() if k != 'updatedAt'}

    def test_two_saves_at_once_both_count(self):
        for _ in range(40):
            self.file.write_text(json.dumps(self.good), encoding='utf-8')
            failed = []

            def save(change):
                try:
                    player.save_settings(change)
                except Exception as error:
                    failed.append(error)
            threads = [threading.Thread(target=save, args=({key: 'new'},)) for key in ('riskAcknowledgedAt', 'gameStart', 'third')]
            for thread in threads:
                thread.start()
            for thread in threads:
                thread.join()
            self.assertEqual(failed, [])
            self.assertEqual(self.saved(), self.good | {'riskAcknowledgedAt': 'new', 'gameStart': 'new', 'third': 'new'})
        self.assertEqual(list(self.root.glob('*.tmp')), [])

    def test_a_damaged_file_is_brought_back_and_kept(self):
        self.file.write_text(json.dumps(self.good), encoding='utf-8')
        player.save_settings({'gameStart': 'steam'})
        whole = self.file.read_bytes()
        for damage in (b'', whole[:70], b'\0' * 200, b'[]', b'\xff\xfe{"a'):
            for old in self.root.glob('settings.damaged-*'):
                old.unlink()
            self.file.write_bytes(damage)
            self.assertEqual(player.settings()['gameStart'], 'steam')
            player.save_settings({'riskAcknowledgedAt': 'now'})
            self.assertEqual(self.saved(), self.good | {'gameStart': 'steam', 'riskAcknowledgedAt': 'now'})
            self.assertEqual([copy.read_bytes() for copy in self.root.glob('settings.damaged-*')], [damage])
        # No spare copy yet, as after an update from an older launcher: the new value is saved, the damaged file is kept.
        self.file.with_name('settings.json.bak').unlink()
        for old in self.root.glob('settings.damaged-*'):
            old.unlink()
        self.file.write_bytes(whole[:70])
        player.save_settings({'riskAcknowledgedAt': 'now'})
        self.assertEqual(self.saved(), {'riskAcknowledgedAt': 'now'})
        self.assertEqual([copy.read_bytes() for copy in self.root.glob('settings.damaged-*')], [whole[:70]])

    def test_a_file_in_use_is_never_taken_for_empty(self):
        self.file.write_text(json.dumps(self.good), encoding='utf-8')
        before = self.file.read_bytes()
        with patch.object(Path, 'read_bytes', side_effect=PermissionError('in use')), patch.object(player.time, 'sleep'):
            with self.assertRaises(PermissionError):
                player.save_settings({'riskAcknowledgedAt': 'now'})
        self.assertEqual(self.file.read_bytes(), before)

    def test_the_version_in_use_survives_a_damaged_state_file(self):
        (self.root / 'state.json.bak').write_text('{"selected": "b2", "originalBackup": "x"}', encoding='utf-8')
        for damage in ('', '{"selected": "b', '{}'):
            (self.root / 'state.json').write_text(damage, encoding='utf-8')
            self.assertEqual(player.build_state()['selected'], 'b2')
        (self.root / 'state.json').write_text('{"selected": "b3"}', encoding='utf-8-sig')
        self.assertEqual(player.build_state()['selected'], 'b3')


class SettingsQuestionTests(unittest.TestCase):
    """Which settings a version change uses: asked through the helper, answered in the launch request (28 Dec 2026)."""
    def setUp(self):
        temp = tempfile.TemporaryDirectory(prefix='wuwa-choice-')
        self.addCleanup(temp.cleanup)
        before = player.CONFIG
        self.addCleanup(setattr, player, 'CONFIG', before)
        player.CONFIG = player.Config(app=Path(__file__).parents[1], data=Path(temp.name), profile=Path(temp.name) / 'profile')
        self.handler = object.__new__(player.Handler)
        self.ran = []
        self.reply = {'kind': 'own', 'options': [{'key': 'saved', 'build': 'b2', 'name': '', 'changedAt': '2026-12-20T10:00:00'},
                                                 {'key': 'current', 'build': 'b1', 'name': 'One', 'changedAt': '2026-12-28T10:00:00'}]}
        self.code = 0

        def powershell(*arguments, encoding='oem'):
            self.ran.append(arguments)
            action = arguments[arguments.index('-Action') + 1]
            text = json.dumps(self.reply) if action == 'SettingsChoice' else json.dumps({'changed': True, 'settings': 'saved'}) if action == 'Select' else ''
            return subprocess.CompletedProcess(arguments, self.code, text if not self.code else 'It failed')

        def job(kind, message, operation, prepare=None):
            self.output = operation()
        for target, name, value in ((player, 'powershell', powershell), (player, 'begin_job', job), (player, 'require_idle', lambda: None),
                                    (player, 'require_launch_runtime', lambda: None), (player, 'build_by_id', lambda id: {'id': id, 'name': id} if id == 'b2' else None),
                                    (player, 'settings', lambda: {'riskAcknowledgedAt': 'x'}), (player, 'game_status', lambda: {'problem': '', 'saved': True})):
            patcher = patch.object(target, name, value)
            patcher.start()
            self.addCleanup(patcher.stop)

    def test_the_question_changes_nothing(self):
        answer = self.handler.post_action('/api/settings-choice', {'id': 'b2'})
        self.assertEqual((answer['kind'], [o['key'] for o in answer['options']]), ('own', ['saved', 'current']))
        self.assertEqual([a[a.index('-Action') + 1] for a in self.ran], ['SettingsChoice'])
        for nothing in ({'kind': '', 'options': []}, {'kind': 'own', 'options': [self.reply['options'][0]]}, {'kind': 'own', 'options': None}, []):
            self.reply = nothing
            self.assertEqual(self.handler.post_action('/api/settings-choice', {'id': 'b2'}), {'ok': True, 'kind': '', 'options': []})
        with self.assertRaises(ValueError):
            self.handler.post_action('/api/settings-choice', {'id': 'other'})
        self.code = 1
        with self.assertRaises(player.OperationError):
            self.handler.post_action('/api/settings-choice', {'id': 'b2'})

    def test_the_answer_reaches_the_version_change(self):
        for path in ('/api/launch', '/api/apply'):
            for answer in (None, '', 'current', 'saved', 'supplied'):
                self.ran.clear()
                self.assertIs(self.handler.post_action(path, {'id': 'b2'} if answer is None else {'id': 'b2', 'settings': answer}), True)
                select = next(a for a in self.ran if a[a.index('-Action') + 1] == 'Select')
                self.assertEqual(select[select.index('-Settings') + 1] if '-Settings' in select else '', answer or '')
            self.ran.clear()
            for wrong in ('everything', None, ['saved'], '-ResetToSupplied'):
                with self.assertRaises((ValueError, TypeError)):
                    self.handler.post_action(path, {'id': 'b2', 'settings': wrong})
            self.assertEqual(self.ran, [])
        self.assertIn('your saved settings', self.output)


if __name__ == '__main__':
    unittest.main()
