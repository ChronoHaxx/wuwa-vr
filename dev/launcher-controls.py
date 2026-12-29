#!/usr/bin/env python3
"""The launcher's Controls page in ten languages, from the VR mod's own sources: every shortcut and what it does, and which
settings to try first for what bothers you. One file per language, embedded in the launcher (launcher/native/ControlsPage.cs).

    python dev/launcher-controls.py            write launcher/native/menu/<lang>.json
    python dev/launcher-controls.py --check    exit 1 when they are stale or a text has no translation

Sources: the changeable shortcuts, mod/uevr/src/utility/WuWaShortcutKeys.hpp; the fixed ones, mod/controls.json; the advice, the
Help page of the WuWa VR menu (WuWaVrMenuHost.cpp); the words, mod/localization/wuwa. Nothing is written twice by hand."""
import json
import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path[:0] = [str(ROOT / 'dev/i18n'), str(ROOT / 'dev/imgui-preview')]
import menu_rows  # noqa: E402
from mod_strings import LANGUAGES, tokens  # noqa: E402

OUT = ROOT / 'launcher/native/menu'
SHORTCUTS = ROOT / 'mod/uevr/src/utility/WuWaShortcutKeys.hpp'
NAMED_KEYS = ('VR key', 'Wheel', 'Mouse', 'Insert', 'Space', 'Ctrl', 'Shift')
# What a row of mod/controls.json with "when" belongs to, in the words of the cards.
CONTEXT = {'mouse': 'HUD / mouse mode', 'freecam': 'Freecam', 'uevr': 'WuWa VR menu', 'keyboard-freecam': 'Freecam'}
# The first hour in VR; the launcher's own texts (locales: advice1 to advice6) say what to do with each.
FIRST = [('Views', 'View mode'), ('Camera', 'Recenter view'), ('Camera', 'Smooth camera turns'), ('HUD', 'HUD size'),
         ('Views', 'Render resolution'), ('Camera', 'World scale')]


def shortcuts():
    source = SHORTCUTS.read_text(encoding='utf-8').replace(r'\xC3\x97', '×')
    entry = re.compile(r'\{"(WuWaControls_(?:Pad|Key)\w+)", (?:N_\("((?:[^"\\]|\\.)*)"\)|pad\[(\d)\]\.label), '
                       r'(?:N_\("((?:[^"\\]|\\.)*)"\)|pad\[(\d)\]\.help), (?:(\d+)|key_place\(\'(.)\'\))\}')
    keys = re.search(r'keys\{"([0-9A-Z]+)"\}', source).group(1)
    buttons = re.findall(r'"([^"]+)"', re.search(r'buttons\{([^}]+)\}', source).group(1))
    pad, keyboard = [], []
    for key, label, same, about, same_about, place, letter in entry.findall(source):
        one = {'key': key, 'name': label or pad[int(same)]['name'], 'help': about or pad[int(same_about)]['help'],
               'standard': int(place) if place else keys.index(letter)}
        (keyboard if '_Key' in key else pad).append(one)
    assert len(pad) == len(buttons) == 9 and len(keyboard) == 15 and len(keys) == 30, 'WuWaShortcutKeys.hpp was not read whole'
    return pad, buttons, keyboard, keys


def changeable(row, group, pad, buttons, keyboard, keys):
    """A row of mod/controls.json that is one of the changeable shortcuts; its words must be the same."""
    lead, places, listed = ('VR key + ', list(keys), keyboard) if group.get('device') == 'keyboard' else ('L3 + ', buttons, pad)
    if not row['keys'].startswith(lead) or row['keys'][len(lead):] not in places:
        return False
    return places.index(row['keys'][len(lead):]) in [s['standard'] for s in listed]


def fixed(controls, everything):
    for group in controls['groups']:
        rows = [r for r in group['rows'] if not changeable(r, group, *everything)]
        yield group, rows


def problems():
    source = menu_rows.SOURCE.read_text(encoding='utf-8')
    body = source[source.index('const std::vector<Problem>& problems() {'):]
    body = body[:body.index('\n}\n')]
    out = []
    for block in re.findall(r'\n        \{N_\((.*?)\}\}, "[a-z-]+"\}', body.replace('\r', ''), re.S):
        words = re.findall(r'"((?:[^"\\]|\\.)*)"', block)
        pairs = re.findall(r'\{"([^"]+)", "([^"]+)"\}', block + '}')
        title, about = words[0], words[1]
        intro = words[2] if 'try_these' not in block else re.search(r'try_these = N_\("([^"]+)"\)', body).group(1)
        out.append({'title': title, 'about': about, 'intro': intro, 'settings': pairs})
    assert len(out) == body.count('try_these,') + 2, 'the Help page was not read whole'
    return out


def build():
    everything = shortcuts()
    pad, buttons, keyboard, keys = everything
    controls = json.loads((ROOT / 'mod/controls.json').read_text(encoding='utf-8'))
    bodies = menu_rows.functions(tokens(menu_rows.SOURCE.read_text(encoding='utf-8')))
    about = {}
    for name in menu_rows.PAGES:
        title = next(v for k, v in bodies[name] if k == 'str')
        for r in menu_rows.rows_of(name, bodies):
            if r.get('help'):
                about.setdefault((title, r['label']), r['help'])
    topics = problems()
    missing = set()
    files = {}
    for code in ['en', *LANGUAGES]:
        words = json.loads((ROOT / f'mod/localization/wuwa/{code}.json').read_text(encoding='utf-8'))['strings']

        def t(text, needed=True):
            if needed and text not in words:
                missing.add((code, text))
            return words.get(text, text)

        def named(keys):
            return re.sub('|'.join(map(re.escape, NAMED_KEYS)), lambda m: t(m.group()), keys)

        def shown_keys(row, group):
            twice = re.fullmatch(r'(.*?)Double (L3|R3|Shift)', row['keys'])
            if twice: # in the words of the VR menu's own drawings
                return named(twice.group(1)) + t('Click {1} twice' if twice.group(2) != 'Shift' else 'Press {1} twice').replace('{1}', named(twice.group(2)))
            if group.get('device') == 'keyboard':
                return named(row['keys'])
            return t(row['keys'], False).replace('0.8 s', '0,8 s' if code in ('de', 'es', 'fr', 'pt-BR', 'ru') else '0.8 s')

        def setting(page, label):
            assert (page, label) in about, f'no such setting in the VR menu: {page}, {label}'
            return {'page': t(page), 'name': t(label), 'help': t(about[page, label])}

        def listed(shortcuts):
            return [{**s, 'name': t(s['name']), 'help': t(s['help'])} for s in shortcuts]

        files[code] = {
            'pad': listed(pad), 'keyboard': listed(keyboard), 'keys': keys,
            # Both brands' names on one button: the list is chosen from before a controller is even connected.
            'buttons': ['A / ✕', 'B / ○', 'LB / L1', 'RB / R1', 'LT / L2', 'RT / R2', f"{t('View')} / {t('Create')}",
                        f"{t('Menu')} / {t('Options')}", t('D-pad down')],
            'vrKey': t('VR key'), 'vrKeys': [t('Off'), t('Key left of 1'), t('Right Ctrl')], # the setting's three choices
            # "Hold L3" stands for the ones above that can move; the rest of that group, and the keyboard's, needs no title.
            'fixed': [{'device': 'keyboard' if g.get('device') == 'keyboard' else 'pad',
                       'title': '' if g['id'] in ('l3', 'keyboard') else re.sub(r'^\d+\s+', '', t(g['title'])),
                       'rows': [{'keys': shown_keys(r, g), 'does': t(r['action']), 'when': t(CONTEXT[r['when']]) if r.get('when') else ''} for r in rows]}
                      for g, rows in fixed(controls, everything)],
            'first': [setting(*one) for one in FIRST],
            'topics': [{'title': t(p['title']), 'about': t(p['about']), 'intro': t(p['intro']), 'settings': [setting(*one) for one in p['settings']]}
                       for p in topics]}
    return files, missing


def main():
    files, missing = build()
    stale = []
    for code, data in files.items():
        text = json.dumps(data, ensure_ascii=False, indent=1) + '\n'
        path = OUT / f'{code}.json'
        if '--check' in sys.argv:
            if not path.is_file() or path.read_text(encoding='utf-8') != text:
                stale.append(code)
        else:
            path.write_text(text, encoding='utf-8', newline='\n')
    for code, text in sorted(missing):
        print(f'{code}: no translation for {text!r}')
    if stale:
        print('stale, run python dev/launcher-controls.py:', ', '.join(stale))
    if not missing and not stale:
        print(f"OK: {len(files)} languages, {len(files['en']['pad'])} + {len(files['en']['keyboard'])} shortcuts, {len(files['en']['topics'])} topics")
    return 1 if missing or stale else 0


if __name__ == '__main__':
    sys.exit(main())
