#!/usr/bin/env python3
"""WuWa VR acceptance matrix (qa/matrix.json) and results (qa/results.jsonl). Read-only on the game.

    python dev/qa.py check                       validate the matrix
    python dev/qa.py plan --build ID [--since REV] [--out FILE]
                                                 checklist for a candidate: every cell of a feature whose
                                                 code changed since REV, the smoke cells, and anything that
                                                 last failed or was never checked
    python dev/qa.py record FEATURE STATE pass|fail|blocked --build ID --by WHO [--dims k=v,..] [--note TEXT]
    python dev/qa.py session LOG [--build ID] [--record] [--json]
                                                 turn a UEVR log.txt into automatic results (game build,
                                                 runtime, game-code checks, shared camera, layout resyncs,
                                                 automatic cinema events, errors)
    python dev/qa.py report                      write docs/QA-MATRIX.md
    python dev/qa.py unit [--cpp] [--only TEXT]  run every offline unit test: dev/test_*.lua (under lupa),
                                                 dev and launcher/dev test_*.py, and with --cpp the
                                                 single-file C++ tests (MSVC); exits 1 on any failure

docs/QA.md explains the process; docs/GAME-UPDATE.md uses `session` after a game update.
"""
from __future__ import annotations

import argparse
import fnmatch
import json
import re
import subprocess
import sys
from collections import Counter, defaultdict
from datetime import date
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
MATRIX = ROOT / 'qa' / 'matrix.json'
RESULTS = ROOT / 'qa' / 'results.jsonl'
REPORT = ROOT / 'docs' / 'QA-MATRIX.md'
RESULT_KINDS = ('pass', 'fail', 'blocked')
CHECK_KINDS = ('unit', 'invariant', 'simulator', 'tool', 'manual')
# Game image sizes seen (WuWaCodeCompatibility.hpp): which copy a log came from. 3.7 (0x6aa96d2d):
# ad21000 launcher, ad1c000 Steam; the 16 Oct hotfix (0x6ace6377): ad1e000 on both, so the session
# reads the copy from the log's game path first.
COPIES = {'ad21000': 'launcher', 'ad1c000': 'steam', 'ad1e000': 'launcher'}


def load_matrix(path: Path = MATRIX) -> dict:
    return json.loads(path.read_text(encoding='utf-8'))


def load_results(path: Path = RESULTS) -> list[dict]:
    if not path.exists():
        return []
    return [json.loads(line) for line in path.read_text(encoding='utf-8').splitlines() if line.strip()]


def validate(m: dict, root: Path = ROOT) -> list[str]:
    problems, seen = [], set()
    states, dims = m.get('states', {}), m.get('dimensions', {})
    for f in m.get('features', []):
        fid = f.get('id')
        if not fid or fid in seen:
            problems.append(f'feature id missing or duplicated: {fid!r}')
        seen.add(fid)
        for key in ('area', 'name', 'states', 'how', 'checks'):
            if not f.get(key):
                problems.append(f'{fid}: no {key}')
        for s in f.get('states', []):
            if s not in states:
                problems.append(f'{fid}: unknown state {s}')
        for d, values in f.get('dims', {}).items():
            if d not in dims or any(v not in dims[d] for v in values):
                problems.append(f'{fid}: unknown dimension {d}={values}')
        for c in f.get('checks', []):
            kind, _, target = c.partition(':')
            if kind not in CHECK_KINDS:
                problems.append(f'{fid}: unknown check {c}')
            if kind in ('unit', 'tool') and target and not (root / target).exists():
                problems.append(f'{fid}: {kind} {target} does not exist')
        for pattern in f.get('code', []):
            if not any(root.glob(pattern)):
                problems.append(f'{fid}: code pattern {pattern} matches no file')
    return problems


def cells(feature: dict) -> list[tuple[str, dict]]:
    """Every (state, dims) cell of a feature: the cartesian product of its declared dimensions."""
    combos = [{}]
    for d, values in sorted(feature.get('dims', {}).items()):
        combos = [dict(c, **{d: v}) for c in combos for v in values]
    return [(s, c) for s in feature['states'] for c in combos]


def key(feature: str, state: str, dims: dict) -> str:
    return feature + '|' + state + '|' + ','.join(f'{k}={v}' for k, v in sorted(dims.items()))


def latest(results: list[dict]) -> dict[str, dict]:
    out = {}
    for r in results:
        out[key(r['feature'], r['state'], r.get('dims', {}))] = r
    return out


def changed_files(since: str, root: Path = ROOT) -> list[str]:
    run = lambda *a: subprocess.run(['git', '-C', str(root), *a], capture_output=True, text=True, check=True).stdout
    names = set(run('diff', '--name-only', f'{since}..HEAD').split()) | set(run('diff', '--name-only').split())
    return sorted(names)


def touched(feature: dict, files: list[str]) -> list[str]:
    return [f for f in files if any(fnmatch.fnmatch(f, p) for p in feature.get('code', []))]


def plan(m: dict, results: list[dict], build: str, files: list[str] | None) -> str:
    last = latest(results)
    lines = [f'# Acceptance checklist for {build}', '',
             'Generated by `python dev/qa.py plan`. Record each cell with `python dev/qa.py record`.', '']
    for f in m['features']:
        why = []
        hit = touched(f, files) if files is not None else []
        if hit:
            why.append('changed: ' + ', '.join(hit[:3]) + (' ...' if len(hit) > 3 else ''))
        if f.get('smoke'):
            why.append('smoke')
        todo = []
        for state, dims in cells(f):
            r = last.get(key(f['id'], state, dims))
            if r and r['result'] == 'pass' and r.get('build') == build:
                continue
            if hit or f.get('smoke') or not r or r['result'] != 'pass':
                status = 'never checked' if not r else f"last {r['result']} on {r.get('build', '?')}"
                todo.append((state, dims, status))
        if not todo:
            continue
        if not why:
            why.append('open or unchecked')
        lines += [f"## {f['area']}: {f['name']} (`{f['id']}`)", '', f"Why: {'; '.join(why)}. How: {f['how']}",
                  f"Checks: {', '.join(f['checks'])}" + (f"  Open: {f['open']}" if isinstance(f.get('open'), str) else ''), '']
        for state, dims, status in todo:
            extra = ' '.join(f'{k}={v}' for k, v in sorted(dims.items()))
            lines.append(f"- [ ] {m['states'][state]}{' · ' + extra if extra else ''} ({status})")
        lines.append('')
    return '\n'.join(lines)


# ---- session log -----------------------------------------------------------------------------

LINE = re.compile(r'^\[(\d{4}-\d\d-\d\d) (\d\d:\d\d:\d\d)\.\d+\] \[[^\]]*\] \[(\w+)\] (.*)$')


# UI code checks that are refused on every game since 3.7 (diagnostics, qa/matrix.json known_off).
PINNED_UI_ROUTES = ('world-labels', 'stage0-recording')
VIEWS = ('full VR', 'stereo screen', 'mono theatre')
SWAPCHAIN_TROUBLE = re.compile(r'xr\w+SwapchainImage failed|Failed to create swapchain|make the OpenXR swapchains again|'
                               r'Making the OpenXR swapchains again|The runtime does not take back|Gave back \d+ image')


def facts(s: dict, clock: str, msg: str) -> None:
    """What the mod wrote down about the parts nobody has seen working yet (Test 36), for session_text()."""
    m = re.search(r'\[WuWaMemory\] (.+?): view (\d), eye (\w+), graphics card (\d+) of (\d+) MB, PC memory (\d+) MB', msg)
    if m:
        s['memory'].append({'at': clock, 'full': 'is full' in m.group(1), 'view': VIEWS[int(m.group(2))] if int(m.group(2)) < 3 else '?',
                            'eye': m.group(3), 'used': int(m.group(4)), 'budget': int(m.group(5)), 'pc': int(m.group(6))})
    m = re.search(r'\[WuWaScreenWait\] (?:shown=(\w+) )?panels=(\d+) average_ms=([\d.]+) longest_ms=([\d.]+) timeouts=(\d+)', msg)
    if m:
        s['screens'][m.group(1) or 'same_frame'].append((int(m.group(2)), float(m.group(3)), float(m.group(4)), int(m.group(5))))
    m = re.search(r'\[WuWaReflectionCapture\] captures=(\d+) corrected=(\d+) .*', msg)
    if m:
        s['mirrors'] = msg.split('] ', 1)[1] if msg.startswith('[WuWaReflectionCapture]') else m.group(0)
    if '[WuWaMirror]' in msg or re.search(r'\[WuWaCLV\] (one-eye rebuild detector|the game rebuilt|too many)', msg) or 'god-ray pass' in msg \
            or 'Depth for the runtime was turned on' in msg:
        short = re.sub(r'^.*?(\[WuWa|\[OpenXR)', lambda x: x.group(1), msg)[:200]
        s['notes'].append(f"{clock} {short}")
    if SWAPCHAIN_TROUBLE.search(msg):
        s['swapchains'][re.sub(r'\d+', '#', msg)[:110]] += 1


def session(text: str, known_off: list[dict] = ()) -> dict:
    pinned = [re.compile(k['match']) for k in known_off]
    mismatches = []  # code mismatch lines come before the summary line of their route
    s = {'runtime': None, 'copy': None, 'game_build': None, 'routes': {}, 'refused': [], 'known_off': [],
         'stereo_base': Counter(), 'hud': [], 'cinema': [], 'errors': Counter(), 'first': None, 'last': None,
         'pointer_rewrites': 0, 'pointer_layout': False, 'mouse_installed': None, 'mouse_rewrites': 0,
         'ui_routes': {}, 'ui_build': None, 'memory': [], 'screens': defaultdict(list), 'mirrors': None, 'notes': [], 'swapchains': Counter()}
    for raw in text.splitlines():
        m = LINE.match(raw)
        if not m:
            continue
        day, clock, level, msg = m.groups()
        s['first'] = s['first'] or f'{day} {clock}'
        s['last'] = f'{day} {clock}'
        if 'OpenXR system Name:' in msg:
            name = msg.split('OpenXR system Name:', 1)[1].strip()
            s['runtime'] = 'simulator' if 'Simulator' in name else 'headset'
            s['runtime_name'] = name
        # The game path names the copy; the image size only when the path is missing (the hotfix
        # 0x6ace6377 has one size on both copies).
        mp = re.search(r'\[PluginLoader\] Module path (.+Client-Win64-Shipping\.exe)', msg)
        if mp:
            s['copy_from_path'] = 'steam' if 'steamapps' in mp.group(1).lower() else 'launcher'
        r = re.search(r'\[WuWaStereoCode\] route=(.+?) verified_ranges=\d+ image_size=(\w+) timestamp=(\w+)', msg)
        if r:
            s['routes'][r.group(1)] = 'verified'
            s['copy'] = s.get('copy_from_path') or COPIES.get(r.group(2), f'unknown image {r.group(2)}')
            s['game_build'] = r.group(3)
        # The self-port's own summary (WuWaSelfPort.hpp): its "refused [...]" lists sites, not a route.
        sp = re.search(r'\[WuWaSelfPort\] game build (\w+) (?:is the reference build|\(reference (\w+)(, forced scan)?\): '
                       r'found (\d+)/(\d+) sites \((\d+) moved\) in (\d+) ms; ranges (\d+) unchanged, (\d+) changed, (\d+) not found)', msg)
        if sp:
            s['self_port'] = {'build': sp.group(1), 'reference': sp.group(2) or sp.group(1), 'forced': bool(sp.group(3)),
                              'found': int(sp.group(4) or 0), 'sites': int(sp.group(5) or 0), 'moved': int(sp.group(6) or 0),
                              'ms': int(sp.group(7) or 0), 'ranges_ok': int(sp.group(8) or 0),
                              'ranges_changed': int(sp.group(9) or 0), 'ranges_missing': int(sp.group(10) or 0)}
            continue
        facts(s, clock, msg)
        ui = re.search(r'\[WuWaLguiRedirect\] code compatibility route=(\S+) matched=(\d+)/(\d+) bytes=\d+(?: build=(\S+))?', msg)
        if ui:
            s['ui_routes'][ui.group(1)] = f'{ui.group(2)}/{ui.group(3)}'
            s['ui_build'] = ui.group(4) or s['ui_build']
            if ui.group(2) != ui.group(3) and ui.group(1) in PINNED_UI_ROUTES:
                s['known_off'].append(f'{clock} [WuWaLguiRedirect] {ui.group(1)}: {ui.group(2)} of {ui.group(3)} code ranges (diagnostic, pinned)')
            else:
                s['refused'] += mismatches
            mismatches = []
            continue
        if '[WuWaLguiRedirect] code mismatch' in msg and not any(k.search(msg) for k in pinned):
            mismatches.append(clock + ' ' + re.sub(r'^\[[^\]]*\] ', '', msg)[:160])
            continue
        # Test-control replies ([WuWaTest] {...}) and menu_stages lines are JSON whose field names include "refused".
        if 'menu_stages ' in msg:
            continue
        if re.search(r'unavailable|refused|code mismatch|code changed', msg) and re.search(r'\[WuWa\w*\]', msg) \
                and 'WuWaCinema' not in msg and 'HUD refresh unavailable' not in msg and '[WuWaTest] {' not in msg:
            text_ = re.sub(r'^\[[^\]]*\] ', '', msg)[:160]
            (s['known_off'] if any(k.search(msg) for k in pinned) else s['refused']).append(f'{clock} {text_}')
        v = re.search(r'\[WuWaLguiViewport\] .*pointer=(\d+)x\d+ pointer_rewrites=(\d+)', msg)
        if v:
            s['pointer_layout'] |= v.group(1) != '0'
            s['pointer_rewrites'] = max(s['pointer_rewrites'], int(v.group(2)))
        mo = re.search(r'\[WuWaLguiViewport\] .* mouse=(true|false) mouse_rewrites=(\d+)', msg)
        if mo:
            s['mouse_installed'] = mo.group(1) == 'true'
            s['mouse_rewrites'] = max(s['mouse_rewrites'], int(mo.group(2)))
        b = re.search(r'\[WuWaStereoBase\] action=(\w+) reason=(\w+)', msg)
        if b:
            s['stereo_base'][f'{b.group(1)}/{b.group(2)}'] += 1
        if 'WuWaHud: ' in msg:
            s['hud'].append(f"{clock} {msg.split('WuWaHud: ', 1)[1][:140]}")
        if 'WuWaCinema: ' in msg:
            status = msg.split('WuWaCinema: ', 1)[1].split(' [detection')[0]
            head = status.split('. ')[0]
            if not s['cinema'] or s['cinema'][-1][1] != head:
                s['cinema'].append((clock, head))
        if level in ('error', 'critical'):
            s['errors'][re.sub(r'0x[0-9a-fA-F]+|\b[0-9a-fA-F]*\d[0-9a-fA-F]*\b|\d+', '#', msg)[:120]] += 1
    s['refused'] += mismatches
    s['refused'] = sorted(set(s['refused']), key=s['refused'].index)
    s['known_off'] = sorted(set(s['known_off']), key=s['known_off'].index)
    return s


def invariants(s: dict, baseline: dict | None = None) -> list[tuple[str, str, str]]:
    """(invariant, pass|fail|unknown, detail) from a parsed session; a baseline session adds what changed."""
    out = []
    out.append(('runtime', 'pass' if s['runtime'] else 'unknown', s.get('runtime_name') or 'no OpenXR system line'))
    out.append(('game-build', 'pass' if s['game_build'] else 'unknown',
                f"{s['copy']} copy, build {s['game_build']}" if s['game_build'] else 'no verified route line'))
    lost = sorted(set(baseline['routes']) - set(s['routes'])) if baseline else []
    sp = s.get('self_port')
    if sp:
        if sp['reference'] == sp['build'] and not sp['sites']:
            out.append(('self-port', 'pass', f"build {sp['build']} is the reference build"))
        elif re.match(r'reviewed-|\d+\.\d+-sibling', s['ui_build'] or ''):
            # 3.8 and 4.0 changed code the 3.7 table cannot follow; their own reviewed tables decide (WuWaSelfPort.hpp).
            out.append(('self-port', 'pass', f"build {sp['build']} uses the tables of its own version ({s['ui_build']})"))
        else:
            # Moved builds pass when every found range is unchanged; refused sites leave their routes off.
            out.append(('self-port', 'fail' if sp['ranges_changed'] or not sp['found'] else 'pass',
                        f"build {sp['build']} from reference {sp['reference']}{' (forced scan)' if sp['forced'] else ''}: "
                        f"{sp['found']}/{sp['sites']} sites ({sp['moved']} moved, {sp['ms']} ms); ranges {sp['ranges_ok']} unchanged, "
                        f"{sp['ranges_changed']} changed, {sp['ranges_missing']} not found"))
    out.append(('code-checks', 'fail' if s['refused'] else ('pass' if s['routes'] else 'unknown'),
                f"{len(s['routes'])} routes verified; refused: {len(s['refused'])}; known off: {len(s['known_off'])}"
                + (f"; verified in the baseline but not here (not used yet, or broken): {', '.join(lost)}" if lost else '')))
    base = s['stereo_base']
    bad = sum(n for k, n in base.items() if k.startswith('refused') or k == 'ignored/disabled')
    out.append(('camera-shared', 'unknown' if not base else ('fail' if bad else 'pass'),
                ', '.join(f'{k} {n}' for k, n in base.most_common()) or 'no [WuWaStereoBase] lines'))
    loops = [h for h in s['hud'] if 'keeps changing' in h]
    checks = [h for h in s['hud'] if '(screen check)' in h or '(full VR check)' in h]
    out.append(('layout-resyncs', 'fail' if loops else 'pass',
                f"{len(checks)} resyncs by the layout check; {len(loops)} 'keeps changing' stops"))
    # In the taller layout the ray takes the window size for the mouse alone (test 17o; mouse= is sites
    # bit 7). 17n logged converted mouse positions in the same fields; 17l/17m builds gave every ray the
    # window size and log no mouse= field.
    if not s['pointer_layout']:
        mouse = ('unknown', 'taller layout not used in this session')
    elif s['mouse_installed'] is False:
        mouse = ('fail', "taller layout used but the mouse's ray is off (sites bit 7) or not installed")
    elif s['mouse_rewrites']:
        mouse = ('pass', f"{s['mouse_rewrites']} mouse rays given the window size in the taller layout")
    elif s['mouse_installed'] is None and s['pointer_rewrites']:
        mouse = ('pass', f"{s['pointer_rewrites']} mouse rays given the window size in the taller layout (17l/17m build)")
    else:
        mouse = ('unknown', 'mouse not used in the taller layout')
    out.append(('mouse-ray', *mouse))
    auto = [c for c in s['cinema'] if c[1].startswith('Automatic')]
    out.append(('cinema-events', 'pass' if auto else 'unknown',
                '; '.join(f'{t} {h}' for t, h in auto[:8]) or 'no automatic switch in this session'))
    if s['memory']:
        full, last = [m for m in s['memory'] if m['full']], s['memory'][-1]
        top = max(s['memory'], key=lambda m: m['used'])
        out.append(('graphics-memory', 'fail' if full else 'pass',
                    f"{len(s['memory']) - len(full)} view switches measured, {len(full)} times full; most {top['used']} of {top['budget']} MB "
                    f"({top['view']}, eye {top['eye']}, {top['at']}), last {last['used']} MB"))
    out.append(('swapchains', 'fail' if s['swapchains'] else ('pass' if s['routes'] else 'unknown'),
                '; '.join(f'{n}x {t}' for t, n in s['swapchains'].most_common(4)) or 'no trouble handing pictures to the headset'))
    if baseline is None:
        out.append(('errors', 'unknown', f"{sum(s['errors'].values())} error lines of {len(s['errors'])} kinds (no baseline)"))
    else:
        new = [e for e in s['errors'] if e not in baseline['errors']]
        s['new_errors'] = new
        out.append(('errors', 'fail' if new else 'pass',
                    f"{len(new)} error kinds not in the baseline; {sum(s['errors'].values())} error lines in all"))
    return out


def session_text(s: dict, inv: list) -> str:
    lines = [f"Session {s['first']} - {s['last']}: {s.get('runtime_name') or '?'}; {s['copy'] or '?'} copy, game build {s['game_build'] or '?'}"]
    for name, result, detail in inv:
        lines.append(f'  {result.upper():8s} {name:15s} {detail}')
    if s['refused']:
        lines.append('  Refused routes (a game update or a regression; docs/GAME-UPDATE.md):')
        lines += [f'    {r}' for r in s['refused'][:20]]
    if s['known_off']:
        lines.append('  Known off (qa/matrix.json known_off: pinned on purpose):')
        lines += [f'    {r}' for r in s['known_off'][:10]]
    if s['memory']:
        lines.append('  Graphics memory after each view switch (MB of the card, MB in the PC):')
        lines += [f"    {m['at']} {m['view']:13s} {m['eye']} {m['used']} of {m['budget']}, {m['pc']}{'  FULL' if m['full'] else ''}" for m in s['memory'][:40]]
    if s['screens']:
        lines.append('  Waiting for the screens\' pictures (stereo screen, mono theatre):')
        for how, rows in sorted(s['screens'].items()):
            n = sum(r[0] for r in rows)
            lines.append(f"    {'faster screens, one picture later' if how == 'next_frame' else 'usual'}: {n} pictures, "
                         f"{sum(r[0] * r[1] for r in rows) / n:.1f} ms on average, longest {max(r[2] for r in rows):.0f} ms, {sum(r[3] for r in rows)} given up")
    if s['mirrors'] or s['notes']:
        lines.append('  Mirrors, far lighting, god rays:')
        lines += [f'    {n}' for n in s['notes'][:40]] + ([f"    last count: {s['mirrors']}"] if s['mirrors'] else [])
    if s['cinema']:
        lines.append('  Automatic cinema status changes:')
        lines += [f'    {t} {h}' for t, h in s['cinema'][:30]]
    if s.get('new_errors'):
        lines.append('  Errors not in the baseline:')
        lines += [f"    {s['errors'][e]:4d}x {e}" for e in s['new_errors'][:12]]
    elif s['errors']:
        lines.append('  Errors (most frequent):')
        lines += [f'    {n:4d}x {e}' for e, n in s['errors'].most_common(8)]
    return '\n'.join(lines)


def session_results(m: dict, parsed: dict, inv: list, build: str, today: str) -> list[dict]:
    """Results for the `log` column: one per feature that names an invariant the session could decide."""
    by_inv = {name: (res, detail) for name, res, detail in inv}
    dims = {d: parsed[d] for d in ('copy', 'runtime') if parsed.get(d)}
    out = []
    for f in m['features']:
        names = [c.partition(':')[2] for c in f['checks'] if c.startswith('invariant:')]
        decided = [(n, *by_inv[n]) for n in names if by_inv.get(n, ('unknown',))[0] != 'unknown']
        if decided:
            res = 'fail' if any(r == 'fail' for _, r, _ in decided) else 'pass'
            out.append(dict(feature=f['id'], state='log', dims=dims, result=res, build=build, by='session log',
                            date=today, note='; '.join(f'{n}: {d}' for n, _, d in decided)))
    return out


# ---- unit tests --------------------------------------------------------------------------------

# Lua tests run under lupa (Lua 5.4) with arg = {[0] = test, [1] = the script its header names.
LUA_RUNNER = '''
import sys
from pathlib import Path
import lupa.lua54 as lupa
test, module = sys.argv[1], sys.argv[2]
lua = lupa.LuaRuntime(unpack_returned_tuples=True)
here = str(Path(module).parent).replace("\\\\", "/")
lua.execute('package.path = "' + here + '/?.lua;" .. package.path')
lua.execute('arg = {[0] = "' + test + '", [1] = "' + module + '"}')
try:
    lua.execute(Path(test).read_text(encoding="utf-8"))
except lupa.LuaError as e:
    print("LUA ERROR:", e); sys.exit(1)
'''
VCVARS = Path(r'C:/Program Files/Microsoft Visual Studio/2022/Community/VC/Auxiliary/Build/vcvars64.bat')
# Third-party headers some tested headers use (glm, OpenXR, ImGui, JSON): the UEVR checkout beside the
# repository and its build's fetched dependencies. For a worktree elsewhere, set QA_UEVR_TREE to that checkout.
UEVR = Path(__import__('os').environ.get('QA_UEVR_TREE') or ROOT.parent / 'upstream/UEVR')
GLM = UEVR / 'dependencies/submodules/glm'
INCLUDES = [GLM, UEVR / 'out/build/x64-RelWithDebInfo/_deps/openxr-src/include',
            UEVR / 'dependencies/submodules/imgui', UEVR / 'out/build/x64-RelWithDebInfo/_deps/json-src/include',
            UEVR / 'dependencies/submodules/spdlog/include', UEVR / 'dependencies/sol2/single/single/include',
            UEVR / 'dependencies/lua/src']
# Lua itself, for tests that run scripts through sol (the UEVR build's lua.lib).
LUA_LIB = UEVR / 'out/build/x64-RelWithDebInfo/RelWithDebInfo/lua.lib'
# The hook library, for tests that hook code of their own (the UEVR build's static libraries).
DEPS = UEVR / 'out/build/x64-RelWithDebInfo/_deps'
HOOK_INCLUDES = [DEPS / 'safetyhook-src/include', DEPS / 'zydis-src/include']
HOOK_LIBS = [DEPS / 'safetyhook-build/RelWithDebInfo/safetyhook.lib', DEPS / 'zydis-build/RelWithDebInfo/Zydis.lib',
             DEPS / 'zydis-build/zycore/RelWithDebInfo/Zycore.lib']


def lua_python() -> str | None:
    """A Python with lupa: QA_LUA_PYTHON, the workspace's dev-tools/lua-venv, or this one."""
    import os
    for candidate in (os.environ.get('QA_LUA_PYTHON'), ROOT.parent / 'dev-tools/lua-venv/Scripts/python.exe', sys.executable):
        if candidate and Path(candidate).exists() and subprocess.run([str(candidate), '-c', 'import lupa.lua54'],
                                                                      capture_output=True).returncode == 0:
            return str(candidate)
    return None


def unit_tests(cpp: bool) -> list[tuple[str, list[str] | str]]:
    """(name, command) per test; a string command is a reason it cannot run here."""
    tests, lua = [], lua_python()
    for t in sorted((ROOT / 'dev').glob('test_*.lua')) + sorted((ROOT / 'mod/tests').glob('test_*.lua')):
        m = re.search(r'mod/lua/[A-Za-z0-9_]+\.lua', t.read_text(encoding='utf-8', errors='replace')[:4000])
        if not m:
            tests.append((t.name, 'no mod/lua script named in its header'))
        elif not lua:
            tests.append((t.name, 'no Python with lupa (pip install lupa, or set QA_LUA_PYTHON)'))
        else:
            tests.append((t.name, [lua, '-c', LUA_RUNNER, t.relative_to(ROOT).as_posix(), m.group(0)]))
    for t in sorted(list((ROOT / 'dev').glob('test_*.py')) + list((ROOT / 'launcher/dev').glob('test_*.py'))):
        tests.append((t.relative_to(ROOT).as_posix(), [sys.executable, str(t)]))
    # The launcher's settings tests: scripts and text files only, in a folder of their own.
    for t in sorted((ROOT / 'dev').glob('test_*.ps1')):
        if 'WuWaBuildProfiles.ps1' in t.read_text(encoding='utf-8-sig', errors='replace')[:400]:
            tests.append((t.name, ['powershell.exe', '-NoProfile', '-NonInteractive', '-ExecutionPolicy', 'Bypass', '-File', str(t), '-OutputRoot', '{work}']
                          if sys.platform == 'win32' else 'Windows only'))
    if cpp:
        for t in sorted((ROOT / 'dev').glob('test_*.cpp')):
            if t.with_suffix('.ps1').exists():
                tests.append((t.name, f'built by {t.with_suffix(".ps1").name} (needs its own libraries)'))
            elif not VCVARS.exists():
                tests.append((t.name, 'MSVC not found'))
            else:
                tests.append((t.name, 'cpp'))
    return tests


def run_one(name: str, cmd: list[str] | str, work: Path, env: dict) -> tuple[str, str, str]:
    """Runs one test: (pass / fail / skip, its name, what to print)."""
    if isinstance(cmd, str) and cmd != 'cpp':
        return 'skip', name, f'SKIP {name}: {cmd}'
    exe = work / (Path(name).stem + '.exe')
    if cmd == 'cpp':
        script = work / (Path(name).stem + '.cmd')
        glm = ''.join(f'/I"{d}" ' for d in INCLUDES if d.is_dir())
        uses_lua = 'sol/sol.hpp' in (ROOT / 'dev' / name).read_text(encoding='utf-8', errors='replace') or \
            'WuWaLuaEnum.hpp' in (ROOT / 'dev' / name).read_text(encoding='utf-8', errors='replace')
        hooks = '<safetyhook.hpp>' in (ROOT / 'dev' / name).read_text(encoding='utf-8', errors='replace')
        if hooks and not all(p.exists() for p in HOOK_LIBS):
            return 'skip', name, f'SKIP {name}: no built hook library under {DEPS}'
        if hooks:
            glm += '/O2 ' + ''.join(f'/I"{d}" ' for d in HOOK_INCLUDES)
        # System graphics libraries, for tests of renderers (unused ones cost nothing).
        lib = (f' "{LUA_LIB}"' if uses_lua and LUA_LIB.exists() else '') + ' d3d12.lib d3d11.lib dxgi.lib d3dcompiler.lib' + \
            (''.join(f' "{p}"' for p in HOOK_LIBS) + ' user32.lib' if hooks else '')
        # write_bytes: write_text would turn each \r\n into \r\r\n, and cmd would then look for a
        # program named "<exe>\r" and skip the test while the script still exited 0.
        script.write_bytes((f'@call "{VCVARS}" >nul\r\n@cl /nologo /utf-8 /std:c++latest /EHsc /MT /Od {glm}'
                            f'"{ROOT / "dev" / name}" /Fo"{work / (Path(name).stem + ".obj")}" /Fe"{exe}"{lib} >"{exe}.log" 2>&1 || exit /b 9\r\n'
                            f'@"{exe}"\r\n@exit /b %errorlevel%\r\n').encode('utf-8'))
        cmd = ['cmd', '/c', str(script)]
    cmd = [str(work / Path(name).stem) if c == '{work}' else c for c in cmd]
    try:
        r = subprocess.run(cmd, cwd=ROOT, capture_output=True, text=True, encoding='utf-8', errors='replace', env=env, timeout=600)
    except subprocess.TimeoutExpired:
        return 'fail', name, f'FAIL {name} (no answer after 10 minutes)'
    # vcvars64.bat's own "'vswhere.exe' is not recognized" lines are not test output.
    text = [l for l in (r.stdout + r.stderr).strip().splitlines()
            if 'vswhere' not in l and l.strip() != 'operable program or batch file.']
    if name.endswith('.cpp') and r.returncode == 9:
        # Exit 9 is the compile step: show the compiler's errors, not vcvars' noise.
        log = Path(f'{exe}.log').read_text(encoding='utf-8', errors='replace').splitlines() if Path(f'{exe}.log').exists() else []
        text = ['FAIL compile: ' + l.strip() for l in log if ' error ' in l or 'fatal error' in l][:6] or text
    bad = r.returncode != 0 or any(l.startswith(('FAIL', 'LUA ERROR')) for l in text) or \
        any('is not recognized as an internal or external command' in l and Path(name).stem in l for l in text)
    missing = sorted(set(re.findall(r"ModuleNotFoundError: No module named '([\w.]+)'", '\n'.join(text))))
    if bad and missing:
        return 'skip', name, f'SKIP {name}: this Python lacks {", ".join(missing)}'
    if bad:
        shown = [l for l in text if l.startswith(('FAIL', 'LUA ERROR', 'Assertion', 'Traceback', 'AssertionError'))][:6] or text[-4:]
        return 'fail', name, '\n'.join([f'FAIL {name} (exit {r.returncode})'] + ['     ' + l[:200] for l in shown])
    return 'pass', name, f'pass {name}' + (f'  ({text[-1][:90]})' if text else '')


def run_unit(cpp: bool, only: str | None, jobs: int = 4) -> int:
    import tempfile
    from concurrent.futures import ThreadPoolExecutor, as_completed
    env = dict(__import__('os').environ, PYTHONIOENCODING='utf-8')
    work = Path(tempfile.mkdtemp(prefix='wuwa-unit-'))
    tests = [(name, cmd) for name, cmd in unit_tests(cpp) if not only or only in name]
    # The launcher's tests take the launcher's own lock, so they go one after another, as one job.
    lanes = [[t] for t in tests if not t[0].endswith('.ps1')]
    launcher = [t for t in tests if t[0].endswith('.ps1')]
    if launcher:
        lanes.insert(0, launcher)
    results = []

    def lane(group):
        for name, cmd in group:
            result = run_one(name, cmd, work, env)
            results.append(result)
            print(result[2], flush=True)

    with ThreadPoolExecutor(max(1, jobs)) as pool:
        for done in as_completed([pool.submit(lane, group) for group in lanes]):
            done.result()
    count = {kind: sum(1 for r in results if r[0] == kind) for kind in ('pass', 'fail', 'skip')}
    assert len(results) == len(tests)
    print(f'\n{count["pass"]} passed, {count["fail"]} failed, {count["skip"]} skipped')
    if count['fail']:
        print('Failed: ' + ', '.join(sorted(r[1] for r in results if r[0] == 'fail')))
    else: # kept for a look when something failed
        __import__('shutil').rmtree(work, ignore_errors=True)
    return 1 if count['fail'] else 0


# ---- report ------------------------------------------------------------------------------------

def mark(rs: list) -> str:
    if any(r and r['result'] == 'fail' for r in rs):
        return '✗'
    if any(r and r['result'] == 'blocked' for r in rs):
        return '◐'
    if rs and all(r and r['result'] == 'pass' for r in rs):
        newest = max(rs, key=lambda r: r.get('date', ''))
        return f"✓ {newest.get('build', '')[-9:]} {newest.get('date', '')[5:]}"
    return '?'

def report(m: dict, results: list[dict]) -> str:
    last = latest(results)
    states = list(m['states'])
    out = ['# Acceptance matrix', '',
           'Generated from `qa/matrix.json` and `qa/results.jsonl` by `python dev/qa.py report`; do not edit by hand. '
           'Process: [QA.md](QA.md).', '',
           'Legend: ✓ passed (build, date) · ✗ failed · ◐ blocked · ? not yet checked · blank: not applicable. '
           'A cell with dimensions (game copy, runtime, input) shows the worst of them. '
           'The `log` column is the newest automatic result from `dev/qa.py session` (worst over game copy and runtime).', '']
    by_area = defaultdict(list)
    for f in m['features']:
        by_area[f['area']].append(f)
    for area, features in by_area.items():
        used = [s for s in states if any(s in f['states'] for f in features)]
        logged = any(c.startswith('invariant:') for f in features for c in f['checks'])
        head = used + (['log'] if logged else [])
        out += [f'## {area}', '', '| Feature | ' + ' | '.join(head) + ' |', '| --- |' + ' --- |' * len(head)]
        for f in features:
            row = []
            for s in used:
                if s not in f['states']:
                    row.append('')
                    continue
                row.append(mark([last.get(key(f['id'], st, d)) for st, d in cells(f) if st == s]))
            if logged:
                rs = [r for k, r in last.items() if k.startswith(f"{f['id']}|log|")]
                row.append(mark(rs) if rs else ('?' if any(c.startswith('invariant:') for c in f['checks']) else ''))
            name = f"{f['name']} (`{f['id']}`)" + (' — open' if f.get('open') else '')
            out.append(f'| {name} | ' + ' | '.join(row) + ' |')
        out.append('')
    out += ['## States', ''] + [f'- `{k}`: {v}' for k, v in m['states'].items()]
    return '\n'.join(out) + '\n'


def main(argv=None) -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = ap.add_subparsers(dest='cmd', required=True)
    sub.add_parser('check')
    p = sub.add_parser('plan'); p.add_argument('--build', required=True); p.add_argument('--since'); p.add_argument('--out')
    r = sub.add_parser('record'); r.add_argument('feature'); r.add_argument('state'); r.add_argument('result', choices=RESULT_KINDS)
    r.add_argument('--build', required=True); r.add_argument('--by', required=True); r.add_argument('--dims', default='')
    r.add_argument('--note', default=''); r.add_argument('--date', default=str(date.today()))
    s = sub.add_parser('session'); s.add_argument('log'); s.add_argument('--build'); s.add_argument('--record', action='store_true')
    s.add_argument('--baseline', help='a log from the last good session (same copy), to show what changed')
    s.add_argument('--json', action='store_true')
    sub.add_parser('report')
    u = sub.add_parser('unit'); u.add_argument('--cpp', action='store_true'); u.add_argument('--only'); u.add_argument('--jobs', type=int, default=4, help='tests at once')
    a = ap.parse_args(argv)
    if a.cmd == 'unit':
        return run_unit(a.cpp, a.only, a.jobs)
    m = load_matrix()
    if a.cmd == 'check':
        problems = validate(m)
        print('\n'.join(problems) if problems else f"qa/matrix.json: {len(m['features'])} features, "
              f"{sum(len(cells(f)) for f in m['features'])} cells, OK")
        return 1 if problems else 0
    if a.cmd == 'plan':
        text = plan(m, load_results(), a.build, changed_files(a.since) if a.since else None)
        Path(a.out).write_text(text, encoding='utf-8') if a.out else print(text)
        return 0
    if a.cmd == 'record':
        ids = {f['id']: f for f in m['features']}
        if a.feature not in ids or a.state not in ids[a.feature]['states']:
            print(f'unknown feature/state {a.feature}/{a.state}', file=sys.stderr)
            return 1
        dims = dict(kv.split('=', 1) for kv in a.dims.split(',') if kv)
        entry = dict(feature=a.feature, state=a.state, dims=dims, result=a.result, build=a.build, by=a.by,
                     date=a.date, note=a.note)
        with RESULTS.open('a', encoding='utf-8', newline='\n') as out:
            out.write(json.dumps(entry, ensure_ascii=False) + '\n')
        print('recorded', key(a.feature, a.state, dims), a.result)
        return 0
    if a.cmd == 'session':
        read = lambda f: session(Path(f).read_text(encoding='utf-8', errors='replace'), m.get('known_off', []))
        parsed = read(a.log)
        inv = invariants(parsed, read(a.baseline) if a.baseline else None)
        if a.json:
            print(json.dumps({'session': {k: (dict(v) if isinstance(v, Counter) else v) for k, v in parsed.items()},
                              'invariants': inv}, ensure_ascii=False, indent=1))
        else:
            print(session_text(parsed, inv))
        if a.record:
            if not a.build:
                print('--record needs --build', file=sys.stderr)
                return 1
            rows = session_results(m, parsed, inv, a.build, str(date.today()))
            with RESULTS.open('a', encoding='utf-8', newline='\n') as out:
                out.writelines(json.dumps(r, ensure_ascii=False) + '\n' for r in rows)
            print(f'recorded {len(rows)} automatic results')
        return 0
    if a.cmd == 'report':
        REPORT.write_text(report(m, load_results()), encoding='utf-8', newline='\n')
        print('wrote', REPORT.relative_to(ROOT))
        return 0
    return 1


if __name__ == '__main__':
    sys.exit(main())
