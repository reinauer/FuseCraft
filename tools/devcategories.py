#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Write fusecraft.cat, the device groups of the FuseCraft device browser.

usage: devcategories.py LIBRARY.dl -o fusecraft.cat [--strict]

The groups are worked out from the device names of the library with the
rules below, so a device added to the library lands in its group without
a change here as long as its name follows the family's convention. A
device that no rule places goes to "Other" with a warning; --strict makes
that an error (the devcategories test runs it that way).

The output has the format of WinCUPL's category files, which the GUI also
reads: "Group: name, name | lcc-name, lcc-name;". Lines starting with '#'
are comments. The names after '|' are the LCC/PLCC entries; as in the
WinCUPL file these are the entries whose name ends in "lcc", the
chip-carrier pinouts of parts that also have a DIP entry. A device whose
name gives its only package (f1504tqfp100, xc9536pc44) stays in the
first list.
"""

import argparse
import os
import re
import sys

# Groups in the order the device browser lists them.
GROUPS = [
    'Atmel',
    'GAL',
    'PAL',
    'ICT PEEL',
    'Cypress',
    'Altera',
    'Xilinx',
    'AMD/Lattice MACH',
    'Lattice ispLSI/GDS',
    'Philips/Signetics',
    'Texas Instruments',
    'Intel',
    'National MAPL',
    'QuickLogic',
    'Exel',
    'PLX Technology',
    'EPROM/PROM',
    'Virtual',
    'Other',
]

# (group, pattern): the first rule whose pattern matches the whole name
# decides. Exceptions to a family's naming come before the family rule.
RULES = [
    # Compiler-only targets without a physical device.
    ('Virtual', r'virtual|atfvirtual'),

    # ATV750, ATV2500, ATV5000 and the ATF1500 and ATF1502/1504/1508 CPLDs.
    ('Atmel', r'v750\w*|v2500\w*|v5000'),
    ('Atmel', r'f1500\w*|f150[248]\w*'),

    # ICT PEEL18CV8, PEEL20CG10 and PEEL22CV10Z (families/peel.dev) and the
    # PEEL arrays PA7024, PA7128 and PA7140, which the ict7024, ict7128 and
    # ict7140 fitters take (fitters/other.dev).
    ('ICT PEEL', r'p18cv8|p20cg10(lcc)?|p22cv10(z|lcc)'),
    ('ICT PEEL', r'f7024(lcc)?|f7128|f7140(lcc)?'),

    # Cypress CY7C33x and CY7B33x PLDs (families/native_pal_p7.dev) and the
    # parts of the Cypress fitters cy37xfit and cupl2cyp (fitters/cypress.dev):
    # the FLASH370 CY7C371 to CY7C375 and the c258, c259 and c33x entries.
    ('Cypress', r'p7[bc]33\d'),
    ('Cypress', r'c25[89]|c33\d|c37\d(t)?'),

    # PLSI1016LD4 is a DIP24 ECL latch PAL of the PAL1016 family
    # (families/pal_ecl_register.dev), not an ispLSI 1016.
    ('PAL', r'plsi1016ld4'),

    # Lattice and AMD GALs, including the PALCE16V8HD (g16v8h*), the
    # ispGAL16Z8 and the GAL6001/6002 FPLAs.
    ('GAL', r'g16v8\w*|g16vp8\w*|g16z8\w*|g20v8\w*|g20vp8\w*|g20ra10\w*'),
    ('GAL', r'g20xv10\w*|g22v10\w*|g18v10|g24v10\w*|g26cv12|g600[12](lcc)?'),

    # QuickLogic pASIC QL8x12, reached through PLA2QDIF (fitters/other.dev).
    ('QuickLogic', r'p8x12a?'),

    # Bipolar and CMOS PALs, including the ECL PAL10H20, PAL1016 and PAL10020
    # parts, the MegaPALs (p32r16, p64r32) and the PAL22V10.
    ('PAL', r'p\d\w*'),

    # Altera classic EPLDs EP300 to EP1800, MAX 5000 and MAX 7000.
    ('Altera', r'ep(300|312|320|324|600|900|1200|1800)(lcc)?'),
    ('Altera', r'epm7\w*|max5032'),

    # Xilinx XC7200/XC7300 EPLDs, XC9500 and XC9500XL CPLDs, and the
    # XC2000, XC3000 and XC4000 FPGAs reached through pla2xnf (ga2000 to
    # ga4000, fitters/other.dev).
    ('Xilinx', r'xc7[23]\w*|xc95\w*|ga[234]000'),

    # AMD (later Vantis and Lattice) MACH 1xx to 4xx and Lattice ispMACH 4000
    # (lc4*, and the automotive la4*).
    ('AMD/Lattice MACH', r'mach[1-4]\d\d|l[ac]4\d+[a-z]*-\w+'),

    # Lattice ispLSI 1000, 2000 and 3000 (fitters/lsi*.dev), and the 28-pin
    # (isp)GDS22 generic digital switch, an 11-by-11 switch matrix (Lattice
    # 1994 Data Book).
    ('Lattice ispLSI/GDS', r'(isp|p)l(si)?\d{4}c?_\w+|plsi|isplsi|gds22'),

    # Signetics and Philips PLS FPLAs, FPGAs and FPLSs, the PLC16V8,
    # PLC18V8Z, PLC20V8 and PLC42VA12, PLUS405, PLC415, PLHS473, PLHS501,
    # PLHS502, PHD48N22 and the PML2552 and PML2852 (pmlfit).
    ('Philips/Signetics', r'f10[035]|f15[13579]|f16[1-378](lcc)?|f17[39](lcc)?'),
    ('Philips/Signetics', r'f16v8[ds]?|f18v8z[ds]?|f20v8[ds]?|f42va12(lcc)?'),
    ('Philips/Signetics', r'f405|f415|f473(lcc)?|f50[12]|f48n22|f2552|f2852'),

    # Texas Instruments TIBPLS506 field-programmable logic sequencer and
    # TIBPSG507 programmable sequence generator (24-pin DIP, the lcc
    # entries their 28-pin chip carriers) and the 24-pin TIFPLA839
    # (SN74PL839) FPLA: TI 1983 Field-Programmable Logic Data Book and
    # 1990 TI Programmable Logic Data Book.
    ('Texas Instruments', r'f50[67](lcc)?|f839'),

    # Intel 85C224, 85C508 and 85C960 EPLDs and the FLEXlogic iFX740 and
    # iFX780 (flexfit; N is Intel's PLCC prefix, KU its PQFP one).
    ('Intel', r'pc(224|508|960)(lcc)?|(n|ku)fx7[48]0_\d+'),

    # National MAPL128 and MAPL144, compiled through National's mapl2jed.
    ('National MAPL', r'mapl1(28|44)'),

    # Exel XL78C800, a CMOS PLA-type EEPLD ("ERASIC").
    ('Exel', r'xl78c800'),

    # PLX Technology 448, a 24-pin high-drive PLD for bus interfaces
    # (448-25/-35/-45).
    ('PLX Technology', r'plx448'),

    # 27C64 to 27C256 EPROMs and the generic PROM targets.
    ('EPROM/PROM', r'27c\d+(dip|plcc)|ra\d+p\d+'),

    # Parts whose maker or family the library's data do not establish.
    ('Other', r'm16v8a[scr]?|pld9000|f253|f273|f30k12|f30s16|f529|f9800'),
]

COMPILED = [(group, re.compile(pattern)) for group, pattern in RULES]


def classify(name):
    """Return the group of a device name, or None if no rule places it."""
    for group, pattern in COMPILED:
        if pattern.fullmatch(name):
            return group
    return None


def is_lcc(name):
    return name.endswith('lcc')


def read_names(path):
    """Device names of a CUPL .dl library, in directory order."""
    with open(path, 'rb') as f:
        data = f.read()
    header, entries, entry_size = 199, 1000, 26
    if len(data) < header + entries * entry_size or data[:2] != b'\x31\xd4':
        raise ValueError(f'{path}: not a CUPL device library')
    names = []
    for slot in range(entries):
        entry = data[header + slot * entry_size:header + (slot + 1) * entry_size]
        if not entry[0x11] & 1:
            continue
        name = entry[:0x11].split(b'\0')[0].decode('latin-1').strip().lower()
        if name and name not in names:
            names.append(name)
    return names


def natural_key(name):
    return [int(part) if part.isdigit() else part for part in re.split(r'(\d+)', name)]


def group_names(names):
    """Map group -> (standard names, LCC names) and list the unplaced names."""
    groups = {group: ([], []) for group in GROUPS}
    unplaced = []
    for name in names:
        group = classify(name)
        if group is None:
            unplaced.append(name)
            group = 'Other'
        groups[group][1 if is_lcc(name) else 0].append(name)
    for standard, lcc in groups.values():
        standard.sort(key=natural_key)
        lcc.sort(key=natural_key)
    return groups, unplaced


def render(groups):
    lines = [
        '# FuseCraft device categories, generated from fusecraft.dl by',
        '# tools/devcategories.py. Edit the rules there, not this file.',
        '# Each group names its devices, then after the bar its LCC entries.',
    ]
    for group in GROUPS:
        standard, lcc = groups[group]
        if not standard and not lcc:
            continue
        lines.append('')
        lines.append(f'{group}:')
        lines.extend(f'{name},' for name in standard)
        if standard:
            lines[-1] = lines[-1].rstrip(',')
        if lcc:
            lines.append('|')
            lines.extend(f'{name},' for name in lcc)
            lines[-1] = lines[-1].rstrip(',')
        lines[-1] += ';'
    return '\n'.join(lines) + '\n'


def main():
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument('library', help='device library (.dl) to group')
    parser.add_argument('-o', '--output', required=True, help='category file to write')
    parser.add_argument('--strict', action='store_true',
                        help='fail if a device matches no rule')
    args = parser.parse_args()

    groups, unplaced = group_names(read_names(args.library))
    if unplaced:
        print(f'devcategories: no group for {", ".join(unplaced)}; listed under Other',
              file=sys.stderr)
        if args.strict:
            return 1
    temporary = args.output + '.tmp'
    with open(temporary, 'w', encoding='ascii', newline='\n') as f:
        f.write(render(groups))
    os.replace(temporary, args.output)
    return 0


if __name__ == '__main__':
    sys.exit(main())
