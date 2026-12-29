#!/usr/bin/env python3
"""The WuWa VR menu's real rows as JSON, read from mod/uevr/src/mods/vr/WuWaVrMenuHost.cpp, for the preview tool.

    python dev/imgui-preview/menu_rows.py OUT.json

Every row of every page function, in the order the code creates them: the rows of all camera modes and flying styles
follow each other, and More settings is always open. Values are the lowest and highest the row can show."""
import json
import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / 'dev/i18n'))
from mod_strings import arguments, tokens  # noqa: E402

SOURCE = ROOT / 'mod/uevr/src/mods/vr/WuWaVrMenuHost.cpp'
PAGES = ['view_page', 'camera_page', 'hud_page', 'controls_page', 'record_page']
ROW_CALLS = {'setting_toggle', 'setting_slider', 'setting_int_slider', 'setting_choice', 'action', 'make', 'section',
             'menu_angle_slider', 'height_slider'}


def text(arg):
    return ''.join(v for k, v in arg if k == 'str')


def number(arg, fallback=0.0):
    value = ''.join(v for _, v in arg).rstrip('f')
    try:
        return float(value)
    except ValueError:
        return fallback


def functions(toks):
    """Bodies of the file's Item / Page functions: name -> tokens."""
    out = {}
    for i in range(len(toks) - 2):
        if toks[i] in (('id', 'Item'), ('id', 'Page')) and toks[i + 1][0] == 'id' and toks[i + 2] == ('p', '('):
            j, depth = i + 2, 0
            while True:
                depth += (toks[j] == ('p', '(')) - (toks[j] == ('p', ')'))
                j += 1
                if depth == 0:
                    break
            if toks[j] != ('p', '{'):
                continue
            start, depth = j, 0
            while True:
                depth += (toks[j] == ('p', '{')) - (toks[j] == ('p', '}'))
                j += 1
                if depth == 0:
                    break
            out[toks[i + 1][1]] = toks[start:j]
    return out


def row(name, args):
    if name == 'section':
        return {'kind': 'section', 'label': text(args[0])}
    if name == 'height_slider':
        return {'kind': 'slider', 'label': 'Height', 'help': text(args[0]), 'min': number(args[2]), 'max': number(args[3]),
                'step': number(args[4]), 'format': text(args[5]), 'shown': 1.0}
    if name == 'menu_angle_slider':
        return {'kind': 'slider', 'label': text(args[0]), 'help': text(args[1]), 'min': -150.0, 'max': 150.0, 'step': 2.0,
                'format': '%.0f\u00b0', 'shown': 1.0}
    if name == 'action':
        return {'kind': 'action', 'label': text(args[0]), 'help': text(args[1])}
    if name == 'make':
        kind = args[0][-1][1].lower()
        return None if kind == 'text' or not text(args[1]) else {'kind': kind, 'label': text(args[1]),
                                                                  'help': text(args[2]) if len(args) > 2 else ''}
    out = {'kind': name.replace('setting_', '').replace('int_', ''), 'label': text(args[0]), 'help': text(args[1]), 'default': True}
    if name == 'setting_choice':
        out['choices'] = [v for k, v in args[3] if k == 'str']
    if name in ('setting_slider', 'setting_int_slider'):
        out.update(min=number(args[3]), max=number(args[4]), step=number(args[5]), format=text(args[6]),
                   shown=number(args[7], 1.0) if len(args) > 7 else 1.0)
    return out


def rows_of(name, bodies, seen=()):
    out, toks = [], bodies[name]
    for i, (kind, value) in enumerate(toks):
        if kind != 'id':
            continue
        call = i + 1 < len(toks) and toks[i + 1] == ('p', '(')
        if call and value in ROW_CALLS and value != name:
            made = row(value, arguments(toks, i + 1))
            if made:
                out.append(made)
        elif call and value == 'add_keys' and out:
            out[-1]['keys'] = out[-1].get('keys', 0) + 1  # the 3D controller takes a third of the help strip
        elif value == 'status' and i and toks[i - 1] == ('p', '.') and toks[i + 1] == ('p', '=') and out:
            out[-1]['status'] = True
        elif call and value in bodies and value not in seen and value != name:
            out += rows_of(value, bodies, (*seen, name))
        elif value in ('help_more', 'choices') and i and toks[i - 1] == ('p', '.') and toks[i + 1] == ('p', '=') and out:
            end = next(j for j in range(i, len(toks)) if toks[j] == ('p', ';'))
            found = [v for k, v in toks[i + 2:end] if k == 'str']
            if value == 'choices':
                out[-1]['choices'] = found
            elif found:
                out[-1]['more'] = max(found, key=len)
    return out


def pictures(source):
    """The table of moving pictures: (page or '', label) -> (picture, short line)."""
    table = source[source.index('constexpr PictureOf pictures_of[]{'):]
    table = table[:table.index('\n};')]
    found = re.findall(r'\{"([^"]*)", "([^"]+)", "([^"]+)", (?:nullptr|N_\("([^"]+)"\))\}', table)
    assert len(found) == table.count('\n    {'), 'a line of pictures_of was not read'
    return {(page, label): (picture, brief) for page, label, picture, brief in found}


def main():
    source = SOURCE.read_text(encoding='utf-8')
    shown_by = pictures(source)
    drawn = set(re.findall(r'^    \{"([a-z-]+)", \[\]', (SOURCE.parents[2] / 'utility/WuWaMenuPictures.cpp').read_text(encoding='utf-8'), re.M))
    used = {picture for picture, _ in shown_by.values()} | set(re.findall(r'\.picture = "([a-z-]+)"', source)) | set(re.findall(r'\}\}, "([a-z-]+)"\}', source))
    for picture in sorted(used ^ drawn):
        print('NO SUCH PICTURE:' if picture in used else 'PICTURE NOT USED:', picture)
    bodies = functions(tokens(source))
    pages = []
    for name in PAGES:
        title = next(v for k, v in bodies[name] if k == 'str')
        rows = rows_of(name, bodies)
        assert rows, name
        for r in rows:
            picture, brief = shown_by.get((title, r.get('label')), shown_by.get(('', r.get('label')), ('', '')))
            if picture:
                r['picture'] = picture
            if brief:
                r['brief'] = brief
        pages.append({'title': title, 'rows': rows})
    Path(sys.argv[1]).write_text(json.dumps(pages, ensure_ascii=False, indent=1), encoding='utf-8')
    print(', '.join(f"{p['title']} {len(p['rows'])}" for p in pages))
    # A text the string checker never saw stays English in every language.
    known = json.loads((SOURCE.parents[5] / 'mod/localization/wuwa/en.json').read_text(encoding='utf-8'))['strings']
    texts = {t for p in pages for r in p['rows'] for t in (r.get('label'), r.get('help'), r.get('more'), r.get('brief'), *r.get('choices', []))}
    for text in sorted(t for t in texts if t and any(c.isalpha() for c in t) and t not in known):
        print('NOT IN THE CATALOG:', text)


if __name__ == '__main__':
    main()
