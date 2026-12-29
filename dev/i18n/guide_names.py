"""The names the player guide prints in bold must be the names on the screen, in every language.

    python dev/i18n/guide_names.py        list the ones that differ; exit 1 if any

A bold name in the English guide that is an option in the VR menu or a text in the launcher must be, in each other
language, that option's translation. A renamed option otherwise lives on in the guide: in 2026 the guide sent players
to a "View" page the menu calls "Views".
"""
import json
from pathlib import Path
import re
import sys

ROOT = Path(__file__).resolve().parents[2]
LANGS = ['ar', 'de', 'es', 'fr', 'ja', 'ko', 'pt-BR', 'ru', 'zh-Hans']
# Bold in the English guide, but not the name of anything on a screen.
PLAIN = {'WuWa-VR-Setup.exe', 'WuWa VR Launcher.exe', 'WuWa-VR-Launcher.zip', '{version}', '{game}', 'WuWa VR',
         'Launcher app', 'VR package', 'L3', 'L3 / R3', 'L3 + R3', 'L3 + B', 'Insert', 'Ctrl+Shift+Home', 'Ctrl+Shift+End', 'left Menu',
         'Not sure? Hold L3, or LT + RT, for half a second:'}


def read(path):
    return json.loads((ROOT / path).read_text(encoding='utf-8'))


def texts(node, path=''):
    if isinstance(node, dict):
        for key, value in node.items():
            yield from texts(value, f'{path}.{key}' if path else key)
    elif isinstance(node, list):
        for i, value in enumerate(node):
            yield from texts(value, f'{path}[{i}]')
    elif isinstance(node, str):
        yield path, node


def names(text):
    """The bold pieces, with "Troubleshooting → More options" cut into its two names."""
    return [part.strip() for bold in re.findall(r'<strong>(.*?)</strong>', text) for part in re.split('[→←]', bold)]


def problems():
    out = []
    menu, launcher, guide = (read(f'{d}/en.json') for d in ('mod/localization/wuwa', 'launcher/native/locales', 'dev/i18n/guide'))
    menu, launcher, guide = menu['strings'], dict(texts(launcher)), dict(texts(guide))
    where = {}
    for path, text in launcher.items():
        where.setdefault(text, []).append(path)
    known = lambda name: name in menu or name in where
    for path, text in guide.items():
        for name in names(text):
            if name not in PLAIN and not name.endswith(':') and not known(name):
                out.append(f'en {path}: "{name}" is on no screen')
    pages = set(re.findall(r'Page page\{"([^"]+)"\}', (ROOT / 'mod/uevr/src/mods/vr/WuWaVrMenuHost.cpp').read_text(encoding='utf-8')))
    for path, text in guide.items():
        for name in re.findall(r'<strong>([^<]*)</strong> page', text):
            if name not in pages:
                out.append(f'en {path}: the menu has no page "{name}"')
    # The home page names the app's buttons: Install VR, Launch in VR, Play without VR, and the way to the uninstaller.
    for lang in ['en'] + LANGS:
        shown, home = read(f'launcher/native/locales/{lang}.json'), read(f'dev/i18n/home/{lang}.json')
        steps, answers = [step['name'] for step in home['start']['steps']], [item['a'] for item in home['faq']['items']]
        for key, said in [('install', steps[1]), ('launch', steps[2]), ('playFlat', answers[3]), ('troubleshooting', answers[4]), ('prepareUninstall', answers[4])]:
            if shown[key] not in said:
                out.append(f'{lang} home page: no "{shown[key]}" ({key}) in "{said[:60]}"')
    for lang in LANGS:
        m, l, g = read(f'mod/localization/wuwa/{lang}.json')['strings'], dict(texts(read(f'launcher/native/locales/{lang}.json'))), \
            dict(texts(read(f'dev/i18n/guide/{lang}.json')))
        for path, text in guide.items():
            said = names(g.get(path, ''))
            for name in names(text):
                if name in PLAIN or name.endswith(':') or not known(name):
                    continue
                shown = {m[name]} if name in m else set()
                shown |= {l[p] for p in where.get(name, []) if p in l}
                # The word order differs between languages, so look for the name anywhere in the same text.
                if not shown & set(said):
                    out.append(f'{lang} {path}: "{name}" is ' + ' or '.join(f'"{s}"' for s in sorted(shown)) + ' on the screen; the guide says '
                               + ', '.join(f'"{s}"' for s in said))
    return out


if __name__ == '__main__':
    found = problems()
    print('\n'.join(found) if found else 'Guide names match the screens in ten languages.')
    sys.exit(bool(found))
