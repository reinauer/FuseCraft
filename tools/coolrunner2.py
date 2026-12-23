# SPDX-License-Identifier: BSD-2-Clause
"""Compile Project Combine's 0BSD CoolRunner-II database for FuseCraft."""
from pathlib import Path
import re
import sys


def index(label):
    if label == 'IPAD0':
        return 512
    m = re.fullmatch(r'(?:IOB_|MC_)?C0B(\d+)MC(\d+)', label)
    return 16*int(m[1]) + int(m[2])


def records(text, kind):
    return re.findall(r'// (xc2c[\w-]+)[^\n]*\n' + kind + r' \w+ \{(.*?)\n\}', text, re.S)


def models(text):
    for name, body in records(text, 'chip'):
        cells = int(name[4:].rstrip('a'))
        width = int(re.search(r'imux_width (\d+);', body)[1])
        special = dict(re.findall(r'io_special (\w+) = (\w+);', body))
        global_pads = [index(special[k]) for k in
                       ('GCLK0', 'GCLK1', 'GCLK2', 'GSR', 'GOE0', 'GOE1', 'GOE2', 'GOE3')]
        banks = [0]*(cells+1)
        for label, bank in re.findall(r'io (\w+) = bank BANK(\d+)', body):
            banks[min(index(label), cells)] = int(bank)+1
        sizes = [27 if cells <= 64 else 29 if b else 16 for b in banks[:cells]]
        tail = re.search(r'jedtile GLOBAL_BITS \{(.*?)\}', body, re.S)[1].count(',')
        qf = cells//16*(width*40+5376) + sum(sizes) + tail
        rows = [{} for _ in range(40)]
        for line in body.split('bstile IMUX_BITS {')[1].splitlines():
            row = re.search(r'IM\[(\d+)\]\.MUX:', line)
            if row:
                choices = rows[int(row[1])]
            option = re.fullmatch(r'\s*([01]+): (\w+)', line)
            if option:
                pattern, label = option.groups()
                if label == 'VCC':
                    assert pattern == '1'*width
                    continue
                src = min(cells, index(label))
                assert len(pattern) == width and pattern not in choices
                assert src < cells if label.startswith('MC_') else banks[src]
                choices[pattern] = (-1-src if label.startswith('MC_') else 1+src)
        assert rows[0] and all(row.keys() == rows[0].keys() for row in rows)
        yield name, (width, qf, global_pads, banks, sizes, rows)


def packages(text):
    for name, body in records(text, 'bond'):
        chip, code = name.split('-')
        code = code.lstrip('q')
        count = int(re.search(r'\d+$', code)[0])
        cells = int(chip[4:].rstrip('a'))
        pins = re.findall(r'pin (\w+) = (\w+);', body)
        numeric = all(re.fullmatch('P[0-9]+', p) for p, _ in pins)
        mapping = {}
        for ordinal, (pin, value) in enumerate(pins, 1):
            if value.startswith(('IOB_', 'IPAD')):
                mc = min(index(value), cells)
                assert mc not in mapping
                num = int(pin[1:]) if numeric else ordinal
                assert 1 <= num <= count
                mapping[mc] = (num, '' if numeric else pin)
        yield chip, code, count, mapping


def numbers(values):
    return '{' + ','.join(map(str, values)) + '}'


def generate(text):
    yield '/* Derived from Project Combine, copyright Project Combine contributors, 0BSD. */'
    for name, (width, qf, special, banks, sizes, rows) in models(text):
        keys = sorted(rows[0])
        yield f'static const char *const {name}_patterns[] = {{'
        for key in keys:
            yield f'    "{key[::-1]}",'
        yield '};'
        yield f'static const int16_t {name}_sources[] = {{'
        for row in rows:
            yield '    ' + ','.join(str(row[k]) for k in keys) + ','
        yield '};'
        yield f'static const uint8_t {name}_banks[] = {numbers(banks)};'
        yield f'static const die_t {name} = {{"{name}",{len(sizes)},{width},{qf},{len(keys)},'
        yield f'    {numbers(special)},{name}_banks,{name}_patterns,{name}_sources}};'
    entries = []
    for chip, code, count, mapping in packages(text):
        name = chip+code
        cells = int(chip[4:].rstrip('a'))
        yield f'static const bond_t {name}_pins[] = {{'
        for c in range(cells+1):
            p, label = mapping.get(c, (0, ''))
            yield f'    {{{p},"{label}"}},'
        yield '};'
        entries.append(f'    {{&{chip},"{code}",{count},{name}_pins}},')
    yield 'static const package_t packages[] = {'
    yield from entries
    yield '};'


if __name__ == '__main__':
    data = Path(sys.argv[1]).read_text(encoding='utf-8')
    Path(sys.argv[2]).write_text('\n'.join(generate(data))+'\n')
