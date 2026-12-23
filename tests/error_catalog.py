#!/usr/bin/env python3
"""The GUI error catalog (src/gui/fusecraft/error_catalog.txt) has one entry
for every message number the FuseCraft tools print, with the summary taken
verbatim from the message tables in the sources, and nothing else.

    python3 tests/error_catalog.py [--compare CuplErr.txt]

--compare names a WinCUPL message file that a developer has locally; the
test then also fails if any run of 8 or more words of a catalog
explanation occurs in it, to keep the catalog's wording FuseCraft's own.
"""
import argparse
from pathlib import Path
import re
import sys

ROOT = Path(__file__).resolve().parent.parent
CATALOG = ROOT / 'src' / 'gui' / 'fusecraft' / 'error_catalog.txt'

# module suffix, source file, name of the message table (index = code)
TABLES = [
    ('cx', 'src/cupl/preprocess.c', 'k_error_text'),
    ('ca', 'src/cupl/parse.c', 'k_error_text'),
    ('cb', 'src/cupl/expand.c', 'k_error_text'),
    ('cm', 'src/cupl/minimize.c', 'k_error_text'),
    ('cc', 'src/cupl/fusemap.c', 'k_error_text'),
    ('sa', 'src/sim/sim.c', 'k_error_text'),
    ('sk', 'src/sim/driver.c', 'g_err_msgs'),
    ('bp', 'src/tools/backpin.c', 'k_error_msgs'),
    ('ba', 'src/tools/cbld.c', 'k_err_msgs'),
]

# Codes of 1000 and more print message 0 ("program error"); the GUI looks
# them up as 10xx<module>.  The sources each of these tools is built from.
INTERNAL = {
    'cx': ['src/cupl/preprocess.c'],
    'ca': ['src/cupl/parse*.[ch]'],
    'cb': ['src/cupl/expand*.[ch]'],
    'cm': ['src/cupl/minimize*.[ch]'],
    'cc': ['src/cupl/fusemap.c', 'src/cupl/jedec.c', 'src/cupl/pla.c', 'src/cupl/prom.c',
           'src/cupl/doc.c', 'src/cupl/abs.c', 'src/cupl/netlist.c', 'src/cupl/atv5000.c'],
    'sa': ['src/sim/*.c'],
    'ba': ['src/tools/cbld.c'],
}

HEADER = re.compile(r'^((?:\d{4}|10xx)[a-zA-Z]{2})\s+(.*)$')
STRING = re.compile(r'"((?:[^"\\\n]|\\.)*)"')
SEVERITIES = ('Fatal.', 'Warning.', 'Error.')


def strip_comments(text):
    """C source without comments; string literals are kept as they are."""
    out = []
    i = 0
    n = len(text)
    while i < n:
        c = text[i]
        if c == '"' or c == "'":
            j = i + 1
            while j < n and text[j] != c:
                j += 2 if text[j] == '\\' else 1
            out.append(text[i:j + 1])
            i = j + 1
        elif text.startswith('/*', i):
            j = text.find('*/', i + 2)
            assert j >= 0, 'unterminated comment'
            out.append(' ')
            i = j + 2
        elif text.startswith('//', i):
            j = text.find('\n', i)
            i = n if j < 0 else j
        else:
            out.append(c)
            i += 1
    return ''.join(out)


def unescape(s):
    simple = {'n': '\n', 't': '\t', '"': '"', '\\': '\\', "'": "'", '?': '?'}
    return re.sub(r'\\(.)', lambda m: simple.get(m.group(1), m.group(0)), s)


def literal_sequence(expr):
    """The value of adjacent string literals (concatenated), or None."""
    expr = expr.strip()
    if not expr or expr == 'NULL':
        return None
    parts = []
    pos = 0
    for m in STRING.finditer(expr):
        assert not expr[pos:m.start()].strip(), f'not a string literal: {expr!r}'
        parts.append(unescape(m.group(1)))
        pos = m.end()
    assert parts and not expr[pos:].strip(), f'not a string literal: {expr!r}'
    return ''.join(parts)


def split_top_level(body):
    """Split an initializer list at the commas outside string literals."""
    items, cur, i = [], [], 0
    while i < len(body):
        c = body[i]
        if c == '"':
            m = STRING.match(body, i)
            assert m, f'bad literal near {body[i:i + 40]!r}'
            cur.append(m.group(0))
            i = m.end()
        elif c == ',':
            items.append(''.join(cur))
            cur = []
            i += 1
        else:
            cur.append(c)
            i += 1
    items.append(''.join(cur))
    return items


def read_table(path, name):
    src = strip_comments((ROOT / path).read_text(encoding='latin-1'))
    m = re.search(r'\b' + re.escape(name) + r'\s*\[[^\]]*\]\s*=\s*\{', src)
    assert m, f'{name} not found in {path}'
    end = src.index('};', m.end())
    texts = []
    for item in split_top_level(src[m.end():end]):
        value = literal_sequence(item)
        if value is None:
            # only a trailing comma or the terminating NULL
            assert not item.strip() or item.strip() == 'NULL', item
            continue
        texts.append(value)
    return texts, src


def enum_values(src):
    return {k: int(v) for k, v in re.findall(r'\b(ERR_[A-Z0-9_]+)\s*=\s*(\d+)', src)}


def expected_entries():
    """(code, module) -> (summary, alternative texts)"""
    expected = {}
    optional = set()
    for mod, path, name in TABLES:
        texts, src = read_table(path, name)
        assert texts, (path, name)
        for code, text in enumerate(texts):
            expected[(f'{code:04d}', mod)] = (text.rstrip(), [])
        optional.add(('0000', mod))     # code 0 only where it is reported

    # sa: codes beyond the table come from error_text() in sim.c; code 19
    # prints "user expected (...) for ..." in place of its blank text; the
    # virtual-device simulator has its own texts for 33 and 34.
    sim_src = strip_comments((ROOT / 'src/sim/sim.c').read_text(encoding='latin-1'))
    sim_enum = enum_values(strip_comments((ROOT / 'src/sim/sim.h').read_text(encoding='latin-1')))
    cases = re.findall(r'case\s+(ERR_[A-Z0-9_]+)\s*:\s*return\s+((?:"(?:[^"\\]|\\.)*"\s*)+);', sim_src)
    assert len(cases) >= 5, cases
    for enum_name, lit in cases:
        expected[(f'{sim_enum[enum_name]:04d}', 'sa')] = (literal_sequence(lit).rstrip(), [])
    assert expected[('0019', 'sa')][0] == '', 'sa code 19 is no longer blank'
    assert '"user expected (%s) for %s\\n"' in sim_src
    expected[('0019', 'sa')] = ('user expected (%s) for %s', [])
    m = re.search(r'k_error_text_34_vsima\s*=\s*((?:"(?:[^"\\]|\\.)*"\s*)+);', sim_src)
    assert m and sim_enum['ERR_REGISTER_TYPE'] == 34
    expected[('0034', 'sa')] = (literal_sequence(m.group(1)).rstrip(), [])

    # ck: the fitter errors of the cupl driver, one or more texts per code
    drv = strip_comments((ROOT / 'src/cupl/driver.c').read_text(encoding='latin-1'))
    ck = {}
    for code, lit in re.findall(r'cuplk_fitter_error\(\s*(\d+)\s*,\s*((?:"(?:[^"\\]|\\.)*"\s*)+),', drv):
        ck.setdefault(f'{int(code):04d}', []).append(literal_sequence(lit).rstrip())
    assert ck, 'no cuplk_fitter_error calls found'
    for code, texts in ck.items():
        expected[(code, 'ck')] = (None, texts)

    # 10xx: one entry per tool that prints internal error numbers
    internal_call = re.compile(r'(?:error\w*\(\s*(?:10\d\d|0x3e[89a-f]|0x3f[0-9a-f]|0x4[0-9a-f]{2})\b'
                               r'|\bERR_\w+\s*=\s*10\d\d\b)')
    for mod, globs in INTERNAL.items():
        files = [p for g in globs for p in ROOT.glob(g)]
        assert files, globs
        assert any(internal_call.search(strip_comments(p.read_text(encoding='latin-1'))) for p in files), \
            f'{mod}: no internal error numbers found any more'
        program = read_table(*next((p, n) for m_, p, n in TABLES if m_ == mod))[0][0]
        expected[('10xx', mod)] = (program.rstrip(), [])
    return expected, optional


def read_catalog():
    entries = []
    current = None
    for raw in CATALOG.read_text(encoding='latin-1').replace('\r\n', '\n').split('\n'):
        line = raw.strip()
        m = HEADER.match(line)
        if m:
            current = [m.group(1).lower(), m.group(2).strip(), []]
            entries.append(current)
        elif current is not None:
            current[2].append(line)
    return [(c, s, '\n'.join(b).strip()) for c, s, b in entries]


def words(text):
    return re.findall(r"[a-z0-9]+(?:'[a-z0-9]+)*", text.lower())


def compare(entries, path, n=8):
    other = words(Path(path).read_text(encoding='latin-1'))
    grams = {tuple(other[i:i + n]) for i in range(len(other) - n + 1)}
    hits = []
    for code, _, body in entries:
        w = words(body)
        found = [' '.join(w[i:i + n]) for i in range(len(w) - n + 1) if tuple(w[i:i + n]) in grams]
        if found:
            hits.append((code, found[0]))
    for code, text in hits:
        print(f'{code}: shares "{text}" with {path}')
    assert not hits, f'{len(hits)} catalog entries share 8 or more words with {path}'


def main():
    ap = argparse.ArgumentParser(description=__doc__.split('\n\n')[0])
    ap.add_argument('--compare', metavar='FILE', help='WinCUPL CuplErr.txt to check the wording against')
    args = ap.parse_args()

    expected, optional = expected_entries()
    entries = read_catalog()
    assert entries, f'no entries in {CATALOG}'
    seen = {}
    for code, summary, body in entries:
        key = (code[:4], code[4:])
        assert key not in seen, f'{code}: more than one entry'
        seen[key] = summary
        assert key in expected, f'{code}: the sources have no such message'
        want, alternatives = expected[key]
        if want is None:
            assert summary in alternatives, f'{code}: summary {summary!r} is none of {alternatives}'
            flat = ' '.join(body.split())
            for other in alternatives:
                if other != summary:
                    assert other.rstrip(':').strip() in flat, f'{code}: body does not mention {other!r}'
        else:
            assert summary == want, f'{code}: summary {summary!r}, sources say {want!r}'
        assert body.startswith(SEVERITIES), f'{code}: body must start with Fatal., Warning. or Error.'
        assert 'Hint:' in body, f'{code}: body has no Hint:'
        assert all(ord(ch) < 128 for ch in body + summary), f'{code}: not plain ASCII'
    missing = sorted(set(expected) - set(seen) - optional)
    assert not missing, 'no catalog entry for: ' + ', '.join(c + m for c, m in missing)

    if args.compare:
        compare(entries, args.compare)

    per_module = {}
    for code, _, _ in entries:
        per_module[code[4:]] = per_module.get(code[4:], 0) + 1
    counts = ', '.join(f'{m} {n}' for m, n in sorted(per_module.items()))
    extra = f'; no 8-word run shared with {args.compare}' if args.compare else ''
    print(f'PASS: {len(entries)} catalog entries match the message tables ({counts}){extra}')


if __name__ == '__main__':
    main()
