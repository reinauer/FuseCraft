#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Check default hardware selection, archival metadata and native behavior."""
import copy
import json
import os
from pathlib import Path
import struct
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / 'tools'))
import devcompile
from devlang import binary, catalog
from devlang.pal_shared import MNEMONICS as SHARED_PAL
from devlang.ra10 import MNEMONICS as RA10
from devlang import model, syntax
from devlang.syntax import Error
from defects import fuses
from devatv5000 import check_atv5000_records, complete_atv5000_records
from devxc95_pins import RESTORED as XC95_RESTORED, restore as restore_xc95
from devpal20l10_ground import check_pal20l10_ground_records
from csim_rsp8_connections import check_rsp8_records
from devpal20xrp4_connections import check_xrp4_connections, PAL20XRP4
from csim_pal20rp_startup import check_pal20rp_records, PAL20RP_REPAIRED
from csim_pal20xrp_startup import check_pal20xrp_records, PAL20XRP_REPAIRED
from csim_pal20g10_connections import check_g10_clock_records, G10_PACKAGES
from csim_pal19_connections import check_pal19_records, PAL19_LCC
from csim_pal20x_startup import check_pal20x_startup, PAL20X as PAL20X_STARTUP
from csim_ra8_preload import check_ra8_records
from csim_ra10_startup import check_ra10_startup, PAL_RA10
from csim_pal20rp_feedback import check_pal20rp_feedback_records, PAL20RP_FEEDBACK
from csim_pal20rp8_input import check_pal20rp8_input_records
from pal32vx10lcc_feedback import check_pal32vx10lcc_feedback
from devpal24_power import check_pal24_power_records, PAL24_POWER
from gal20vp8_pins import check_vp8_pins, VP8_PLCC
from devmlcc_ground import check_mlcc_ground_records, MLCC_GROUND
from plc_v8_feedback import check_plc_records, PLC_REPAIRED
from gal16z8_simple_feedback import check_gal16z8_feedback, NAMES as GAL16Z8_SIMPLE

from gal16z8_simple_input import check_gal16z8_simple_input_records
from ecl_g8_output_modes import check_ecl_g8_mode_records
from gal16z8_startup import check_gal16z8_startup_records, GAL16Z8_STARTUP
from devv8 import NAMES, descriptions
from devvp8 import descriptions as vp8_descriptions
from devpal_fixed import NAMES as FIXED_PAL
from devpal19 import NAMES as PAL19
from devpal20rp import NAMES as PAL20RP
from csim_pal20x import NAMES as PAL20X
from csim_pal20xrp import NAMES as PAL20XRP
from devpal16rp import NAMES as PAL16RP
from devpal20p8 import NAMES as PAL20P8
from devecl16p import NAMES as ECL16P


FAMILIES = {
    'prom': {'ra5p8', 'ra5p16', 'ra6p16', 'ra8p4', 'ra8p8', 'ra9p4', 'ra9p8', 'ra10p4', 'ra10p8',
             'ra11p4', 'ra11p8', 'ra12p4', 'ra12p8', 'ra13p8', '27c64dip', '27c128dip',
             '27c256dip', '27c64plcc', '27c128plcc', '27c256plcc'},
    'ra8': {'p16ra8'},
    'pal32vx10': {'p32vx10', 'p32vx10lcc'},
    'pls151': {'f151'},
    'pls155': {'f155'},
    'pls157': {'f157'},
    'pls159': {'f159'},
    'pal_complementary': {'p16c1', 'p20c1', 'p20c1lcc', 'p20c1mlcc'},
    'pal18pu': {'p18p8', 'p18u8'},
    'pal18n8': {'p18n8'},
    "pal_large_p": {f"p{n}p{22-n}{pkg}" for n in (12, 14, 16, 18, 20) for pkg in ("", "lcc")},
    'pal22vp10': {'p22vp10', 'p22vp10lcc'},
    'pal_ecl_complementary': {'p1016c4'},
    'pla': {'f100', 'f153'},
    'pal22xp10': {'p22xp10', 'p22xp10lcc'},
    'pal_ecl_expanded': {'p1016pe8'},
    'pla24': {'f161', 'f173', 'f173lcc'},
    'pal_ecl_register': {'p1016rd8', 'p1016rd4', 'p1016ld8', 'p1016rd8lcc', 'p1016rd4lcc', 'p1016ld8lcc', 'p1016ld4lcc',
                         'plsi1016ld4'},
    'pal_ecl_multiple_clock': {'p1016rm4'},
    'pal_ecl_multiple_gate': {'p1016lm4'},
    'pls_gates': {'f103', 'f162', 'f163'},
    'pal18v8': {'p18v8'},
    'pal26v12': {'p26v12'},
    'gal26cv12': {'g26cv12'},
    'atv5000': {'v5000'},
    'gal24': {'g24v10', 'g24v10ms', 'g24v10ma', 'g24v10s'},
    'plc_v8': {f'f{size}v8{mode}' for size in (16, 20) for mode in ('', 'd', 's')},
    'plc18': {'f18v8z', 'f18v8zd', 'f18v8zs'},
    'peel': {'p18cv8', 'p20cg10', 'p20cg10lcc', 'p22cv10z', 'p22cv10lcc'},
    'pal_shared': set(SHARED_PAL),
    'ra10': set(RA10),
    'gal20x': {f'g20xv10{mode}{pkg}' for mode in ('', 'i', 'f') for pkg in ('', 'lcc')},
    **NAMES,
    'gal16z8': {f'g16z8{mode}{suffix}' for mode in ('', 'ms', 'ma', 's') for suffix in ('', 'lcc')},
    'pal_ecl': {'p1020p8', 'p1020p8lcc'},
    'pal_ecl_g8': {'p1020g8', 'p1020g8lcc'},
    'pal_ecl_sum': set(ECL16P),
    'pal22p10': {'p22p10a', 'p22p10alcc'},
    'pal22rx8': {'p22rx8', 'p22rx8lcc'},
    **{f'gal{size}vp8': {f'g{size}vp8{mode}{pkg}' for mode in ('', 'ms', 'ma', 's')
                       for pkg in (('', 'lcc') if size == 20 else ('',))}
       for size in (16, 20)},
    "pal_fixed": FIXED_PAL,
    "pal_polarity": {"p10p8", "p12p6", "p14p4", "p16p2"},
    "pal19": PAL19,
    "pal23s8": {"p23s8"},
    "pal20rp": PAL20RP,
    "pal20x": PAL20X,
    "pal20xrp": PAL20XRP,
    "pal16rp": PAL16RP,
    "pal20p8": PAL20P8,
    "pal20p10": {"p20p10"},
    'pal_g': {'p18g8', 'p20g10', 'p20g10lcc', 'p20g10slcc', 'p20g10mlcc'},
    'pal_simple': {'p10l8', 'p10h8', 'p12l6', 'p12h6', 'p14l4', 'p14h4', 'p16l2', 'p16h2'},
    'palce16v8hd': {n + s for n in ('g16v8h', 'g16v8hms', 'g16v8hma', 'g16v8hs')
                   for s in ('', 'lcc')},
    'atf750c': {'v750', 'v750lcc', 'v750b', 'v750blcc',
                'v750c', 'v750cext', 'v750cppk', 'v750cextppk',
                'v750clcc', 'v750cextlcc', 'v750cppklcc', 'v750cextppklcc'},
    'gal22v10': {'g22v10', 'g22v10lcc', 'g22v10i', 'p22v10', 'p22v10lcc', 'g22v10cp', 'g22v10cplcc'},
    'atf2500': {'v2500', 'v2500lcc', 'v2500b', 'v2500blcc',
                'v2500c', 'v2500cppk', 'v2500clcc', 'v2500cppklcc'},
}


MEGAPAL = {'p32r16', 'p32r16lcc', 'p64r32', 'p64r32pga'}
REVIEWED_GRAPHS = {'p1016et6', 'p1016et6lcc', 'pc508', 'p7c335'} | MEGAPAL
REVIEWED_FITTERS = {'f1502plcc44', 'f1504plcc44'}
# Node lines past 255, one per macrocell, are additions to these archival
# records (devfitters audits them).
EXTENDED_FITTERS = {'xc95108pq160', 'xc95144pq160', 'xc95180pq160', 'xc95180hq208',
                    'xc95216pq160', 'xc95216hq208', 'xc95288hq208',
                    'f1508pqfp160', 'f1508isppqfp160'}


def archival_graph(name, image):
    """Undo the reviewed corrections of a native graph or fitter image."""
    if name in XC95_RESTORED:
        # Package pin roles and internal nodes (devxc95_pins audits them).
        image = restore_xc95(name, image)
        if name not in EXTENDED_FITTERS:
            return image
    if name in EXTENDED_FITTERS:
        records = catalog.records(image)
        pins = [struct.unpack_from('<H', row, 2)[0] for row in records[6]]
        first = pins.index(256)
        assert pins[first - 1] == 255 and pins[first:] == list(range(256, pins[-1] + 1)), name
        del records[6][first:]
        return binary.image(records)
    if name in REVIEWED_FITTERS:
        # The pin-4 clock views and the buried register nodes, 45..108 for
        # the ATF1504 and 45..76 for the ATF1502, are additions to the
        # archival records (devfitters audits each one).
        records = catalog.records(image)
        pins = [struct.unpack_from('<H', row, 2)[0] for row in records[6]]
        last = 109 if name == 'f1504plcc44' else 77
        assert (len(pins) == 134 + last and pins[9:11] == [4, 4] and
                pins[179:] == list(range(45, last))), name
        del records[6][179:], records[6][9:11]
        return binary.image(records)
    if name not in REVIEWED_GRAPHS:
        return image
    if name == 'p7c335':
        # The .iockmux view of pin 16 is an addition to the archival
        # records (devp7c335 audits it).
        records = catalog.records(image)
        views = [n for n, row in enumerate(records[7])
                 if (*struct.unpack_from('<HH', row), row[4]) == (43, 16, 67)]
        assert len(views) == 1 and len(records[7]) == 259, name
        del records[7][views[0]]
        return binary.image(records)
    if name == 'pc508':
        # The 85C508 guarantees no power-up state (devnative_logic).
        records = catalog.records(image)
        assert records[3][0][49] == 0, name
        records[3][0][49] = 1
        return binary.image(records)
    if name in MEGAPAL:
        # MegaPAL registers power up low (devnative_logic).
        records = catalog.records(image)
        assert records[3][0][49] == 1, name
        records[3][0][49] = 0
        return binary.image(records)
    # TIEPAL10H16ET6: the latch functions swap their selector values and
    # the active-high one inverts its feedback (csim_ecl_et6 audits it).
    records = catalog.records(image)
    for row in records[7]:
        if row[4] == 28 and row[5] in (binary.INVERTED_OUTPUT, binary.NORMAL_OUTPUT):
            high = int(row[5] == binary.NORMAL_OUTPUT)
            assert struct.unpack_from('<H', row, 7)[0] == high and row[6] == high, name
            struct.pack_into('<H', row, 7, 1 - high)
            row[6] = 0
    return binary.image(records)


def identity(row):
    array, pin, function = struct.unpack_from('<HHB', row)
    return array, 0 if function == 14 else pin, function


def check_metadata(actual, model, original, name=None):
    if catalog.records(model)[3][0][21:25] == struct.pack('<I', 163164):
        original = complete_atv5000_records(original)
    a, b, old = map(catalog.records, (actual, model, original))
    # Compare every hardware byte; only the five compatibility fields may
    # differ from the standalone model, and each must equal its catalog value.
    for offset in (4, 5, 7, 20):
        assert a[3][0][offset] == old[3][0][offset]
        a[3][0][offset] = b[3][0][offset]
    widths = {}
    for row in old[7]:
        key = identity(row)
        if old[3][0][2:4] == bytes([14, 28]) and b[3][0][2:4] == bytes([21, 7]):
            array, pin, function = key
            key = array, (pin + 6) % 28 + 1 if pin else 0, function
        if name == 'p20cg10lcc' and key[1]:
            # The archival nodes carry DIP numbers (devp20cg10lcc).
            assert old[3][0][8] == 24 and b[3][0][8] == 28 and key[1] <= 24
            key = key[0], key[1] + 1 + (key[1] - 1) // 6, key[2]
        if name == 'p20l2mlcc' and key == (2, 21, 0):
            key = (2, 22, 0)
        if name == 'p12l10lcc' and key == (9, 16, 0):
            key = (9, 18, 0)
        widths.setdefault(key, []).append((row[5], row[26]))
    for before, after in catalog.shared_pal_guard_identities(old, b):
        if after not in widths:
            widths[after] = widths[before]
    for row, modeled in zip(a[7], b[7]):
        key = identity(row)
        if name == 'p16rp8' and key == (8, 12, 0) and key not in widths:
            assert catalog.pal16rp8_guard_identity(old, b)
            key = (8, 13, 0)
        if name in ('p1020g8', 'p1020g8lcc') and key[2] in (0, 28):
            candidates = [(kind, width) for kind, width in widths[(key[0], key[1], 28)]
                          if kind == (6 if key[2] == 0 else 7)]
            assert len(candidates) == 1
        else:
            candidates = widths[key]
        values = {width for _, width in candidates}
        if len(values) > 1:
            values = {width for polarity, width in candidates if polarity == row[5]}
        assert values == {row[26]}
        row[26] = modeled[26]
    assert a == b, 'default assembly changed modeled hardware'


def main():
    bindir = Path(sys.argv[1]).resolve() if len(sys.argv) > 1 else None
    old_data = devcompile.compile_directory(ROOT / 'devices', hardware=False)
    data = devcompile.compile_directory(ROOT / 'devices')
    old, actual = catalog.entries(old_data), catalog.entries(data)
    expected = {entry['name']: entry for entry in old}
    assert len(actual) == len(old) == 787
    assert [(e['name'], e['flags']) for e in actual] == [(e['name'], e['flags']) for e in old]
    manifest = json.loads((ROOT / 'devices/manifest.json').read_text())
    generated = {}
    graph_names, fitter_names = set(), set()
    registered = {}
    for category, count in (('hardware', 453), ('fitters', 334)):
        names = set()
        for definition in manifest[category]:
            path = ROOT / 'devices' / definition['file']
            text = path.read_text()
            if category == 'hardware':
                family_models = model.models(syntax.parse(text, str(path)))
                entries = catalog.entries(binary.library(family_models))
                graph_names.update(name for description in family_models
                                   if description['architecture'] == 'native_graph'
                                   for name in description['variants'])
            else:
                entries = catalog.entries(devcompile.compile_text(text, str(path)))
                fitter_names.update(e['name'] for e in entries)
            declared = definition['devices']
            assert len(declared) == len(set(declared))
            assert {e['name'] for e in entries} == set(declared), path
            for entry in entries:
                name = entry['name']
                assert name not in generated, ('duplicate family provider', name)
                generated[name] = entry['image']
                names.add(name)
        assert len(names) == count, (category, len(names))
        registered[category] = names
    assert set(generated) == set(expected)
    assert len(graph_names) == 96 and graph_names <= registered['hardware']
    assert fitter_names == registered['fitters']
    exact_names = graph_names | fitter_names
    for name in exact_names:
        assert archival_graph(name, generated[name]) == expected[name]['image'], \
            ('standalone image changed', name)
    for entry in actual:
        if entry['name'] in exact_names:
            assert entry['image'] == generated[entry['name']], ('default image changed', entry['name'])
    shared_models = {h['mnemonic']: h for h in model.models(syntax.parse(
        (ROOT / 'devices/families/pal_shared.dev').read_text()))}
    v8_models = descriptions()
    v8_models.update(vp8_descriptions())
    v8_models.update({h['mnemonic']: h for h in model.models(syntax.parse(
        (ROOT / 'devices/families/gal16z8.dev').read_text()))})
    v8_models.update({h['mnemonic']: h for h in model.models(syntax.parse(
        (ROOT / 'devices/families/palce16v8hd.dev').read_text()))})
    v8_models.update({h['mnemonic']: h for h in model.models(syntax.parse(
        (ROOT / 'devices/families/plc_v8.dev').read_text()))})
    v8_models.update({h['mnemonic']: h for h in model.models(syntax.parse(
        (ROOT / 'devices/families/plc18.dev').read_text()))})
    fixed_models = {h["mnemonic"]: h for h in model.models(syntax.parse(
        (ROOT / "devices/families/pal_fixed.dev").read_text()))}
    peel_models = {h['mnemonic']: h for h in model.models(syntax.parse(
        (ROOT / 'devices/families/peel.dev').read_text()))}
    fixed_models.update({h['mnemonic']: h for h in model.models(syntax.parse(
        (ROOT / 'devices/families/pal19.dev').read_text()))})
    fixed_models.update({h['mnemonic']: h for h in model.models(syntax.parse(
        (ROOT / 'devices/families/pal20rp.dev').read_text()))})
    fixed_models.update({h['mnemonic']: h for h in model.models(syntax.parse(
        (ROOT / 'devices/families/pal20x.dev').read_text()))})
    fixed_models.update({h['mnemonic']: h for h in model.models(syntax.parse(
        (ROOT / 'devices/families/pal20xrp.dev').read_text()))})
    fixed_models.update({h['mnemonic']: h for h in model.models(syntax.parse(
        (ROOT / 'devices/families/pal16rp.dev').read_text()))})
    for family in ('pal20p8', 'pal20p10'):
        fixed_models.update({h['mnemonic']: h for h in model.models(syntax.parse(
            (ROOT / f'devices/families/{family}.dev').read_text()))})
    fixed_models.update({h['mnemonic']: h for h in model.models(syntax.parse(
        (ROOT / 'devices/families/pal22xp10.dev').read_text()))})
    g_models = {h['mnemonic']: h for h in model.models(syntax.parse(
        (ROOT / 'devices/families/pal_g.dev').read_text()))}
    v8_models.update({h['mnemonic']: h for h in model.models(syntax.parse(
        (ROOT / 'devices/families/gal24.dev').read_text()))})
    models = {}
    for family, names in FAMILIES.items():
        path = ROOT / 'devices/families' / (family + '.dev')
        emitted = catalog.entries(devcompile.compile_text(path.read_text(), str(path)))
        assert {e['name'] for e in emitted} == names
        models.update({e['name']: e['image'] for e in emitted})
    assert len(models) == 357
    assert set(models) == registered['hardware'] - graph_names
    assert all(image == generated[name] for name, image in models.items())
    for entry in actual:
        name = entry['name']
        if name in models:
            check_metadata(entry['image'], models[name], expected[name]['image'], name)
        elif name in ('p1020g8', 'p1020g8lcc'):
            check_ecl_g8_mode_records(entry['image'], expected[name]['image'], name)
        elif name == 'g16z8slcc':
            check_gal16z8_simple_input_records(entry['image'], expected[name]['image'], feedback=True)
        elif name in GAL16Z8_STARTUP:
            check_gal16z8_startup_records(entry['image'], expected[name]['image'], name)
        elif name == 'v5000':
            check_atv5000_records(entry['image'], expected[name]['image'])
        elif name in PAL20XRP4:
            check_xrp4_connections(entry['image'], expected[name]['image'], name)
        elif name in ('p20rsp8', 'p20rsp8lcc'):
            check_rsp8_records(entry['image'], expected[name]['image'], name)
        elif name == 'p32vx10lcc':
            check_pal32vx10lcc_feedback(entry['image'], expected[name]['image'], name)
        elif name in PAL20RP_FEEDBACK:
            check_pal20rp_feedback_records(entry['image'], expected[name]['image'], name)
        elif name == 'p20rp8alcc':
            check_pal20rp8_input_records(entry['image'], expected[name]['image'], name)
        elif name in G10_PACKAGES:
            check_g10_clock_records(entry['image'], expected[name]['image'], name)
        elif name in PAL19_LCC:
            check_pal19_records(entry['image'], expected[name]['image'], name)
        elif name in PAL20X_STARTUP:
            check_pal20x_startup(entry['image'], expected[name]['image'], name)
        elif name in MLCC_GROUND:
            check_mlcc_ground_records(entry['image'], expected[name]['image'], name)
        elif name in VP8_PLCC:
            check_vp8_pins(entry['image'], expected[name]['image'], name)
        elif name == 'p16ra8':
            check_ra8_records(entry['image'], expected[name]['image'], name)
        elif name in PAL_RA10:
            check_ra10_startup(entry['image'], expected[name]['image'], name)
        elif name in PAL20XRP_REPAIRED:
            check_pal20xrp_records(entry['image'], expected[name]['image'], name)
        elif name in PAL20RP_REPAIRED:
            check_pal20rp_records(entry['image'], expected[name]['image'], name)
        elif name in PAL24_POWER:
            check_pal24_power_records(entry['image'], expected[name]['image'])
        elif name in GAL16Z8_SIMPLE:
            check_gal16z8_feedback(entry['image'], expected[name]['image'], name)
        elif name in PLC_REPAIRED:
            check_plc_records(entry['image'], expected[name]['image'], name)
        elif name in REVIEWED_GRAPHS | REVIEWED_FITTERS | EXTENDED_FITTERS | set(XC95_RESTORED):
            assert entry['image'] != expected[name]['image'], name
            assert archival_graph(name, entry['image']) == expected[name]['image'], name
        else:
            assert entry['image'] == expected[name]['image'], name
    chosen = ['v750c', 'v2500clcc', 'g22v10i', 'g16v8ma', 'p16l8']
    selected = catalog.entries(devcompile.compile_directory(ROOT / 'devices', chosen))
    assert [(e['name'], e['image']) for e in selected] == [
        (e['name'], e['image']) for e in actual if e['name'] in chosen]

    # Nonzero sentinels and reordered records must be copied by identity,
    # never inferred from a hardware width or attached by row position.
    source = catalog.records(expected['v750c']['image'])
    for i, offset in enumerate((4, 5, 7, 20)):
        source[3][0][offset] = 201 + i
    values = {key: (i * 7 + 13) % 256 for i, key in enumerate(sorted({identity(r) for r in source[7]}))}
    for row in source[7]:
        row[26] = values[identity(row)]
    source[7].reverse()
    sentinels = binary.image(source)
    patched = catalog.preserve_compatibility(models['v750c'], sentinels)
    check_metadata(patched, models['v750c'], sentinels)

    vp8_source = catalog.records(expected['g20vp8mslcc']['image'])
    for row in vp8_source[7]:
        array, pin, function = identity(row)
        row[26] = (array * 3 + pin + function) % 256
    vp8_source[7].reverse()
    vp8_sentinels = binary.image(vp8_source)
    patched = catalog.preserve_compatibility(models['g20vp8mslcc'], vp8_sentinels)
    check_metadata(patched, models['g20vp8mslcc'], vp8_sentinels)

    # Automatic GAL20XV10 rows share a resource but have distinct legacy
    # widths for fixed-negative and programmable-output polarity classes.
    xor_source = catalog.records(expected['g20xv10']['image'])
    for row in xor_source[7]:
        array, pin, function = identity(row)
        row[26] = (array + pin + function + 17*row[5]) % 256
    xor_source[7].reverse()
    xor_sentinels = binary.image(xor_source)
    patched = catalog.preserve_compatibility(models['g20xv10'], xor_sentinels)
    check_metadata(patched, models['g20xv10'], xor_sentinels)

    def rejected(action):
        try:
            action()
        except (Error, OSError):
            return
        raise AssertionError('accepted invalid hardware replacement')

    # One reviewed endpoint correction retains its exact original byte.
    alias_source = catalog.records(expected['p20l2mlcc']['image'])
    alias_row = next(r for r in alias_source[7] if identity(r) == (2, 21, 0))
    alias_row[26] = 173
    alias_image = binary.image(alias_source)
    alias_target = catalog.preserve_compatibility(models['p20l2mlcc'], alias_image, 'p20l2mlcc')
    check_metadata(alias_target, models['p20l2mlcc'], alias_image, 'p20l2mlcc')
    rejected(lambda: catalog.preserve_compatibility(models['p20l2mlcc'], alias_image))

    lcc_source = catalog.records(expected['p12l10lcc']['image'])
    lcc_sum = next(r for r in lcc_source[7] if identity(r) == (9, 16, 0))
    lcc_sum[26] = 193
    lcc_source[7].reverse()
    lcc_image = binary.image(lcc_source)
    lcc_target = catalog.preserve_compatibility(models['p12l10lcc'], lcc_image, 'p12l10lcc')
    check_metadata(lcc_target, models['p12l10lcc'], lcc_image, 'p12l10lcc')
    rejected(lambda: catalog.preserve_compatibility(models['p12l10lcc'], lcc_image))
    rejected(lambda: catalog.preserve_compatibility(models['p12l10lcc'], lcc_image, 'p12l10mlcc'))
    for section, offset in ((3, 2), (3, 21), (6, 7), (7, 10)):
        changed = copy.deepcopy(lcc_source)
        row = (changed[3][0] if section == 3 else
               next(r for r in changed[6] if struct.unpack_from('<H', r, 2)[0] == 16) if section == 6 else
               next(r for r in changed[7] if identity(r) == (9, 0, 14)))
        row[offset] ^= 1
        rejected(lambda: catalog.preserve_compatibility(models['p12l10lcc'], binary.image(changed), 'p12l10lcc'))
    duplicate = copy.deepcopy(lcc_source)
    duplicate[7].append(bytearray(next(r for r in duplicate[7] if identity(r) == (9, 16, 0))))
    rejected(lambda: catalog.preserve_compatibility(models['p12l10lcc'], binary.image(duplicate), 'p12l10lcc'))

    unknown_kind = catalog.records(models['g20xv10'])
    target = next(r for r in unknown_kind[7] if r[4] == 0 and r[5] == 6)
    target[5] = 255
    rejected(lambda: catalog.preserve_compatibility(binary.image(unknown_kind), xor_sentinels))
    missing_kind = copy.deepcopy(xor_source)
    missing_kind[7] = [r for r in missing_kind[7] if r[4] != 0 or r[5] != 6]
    rejected(lambda: catalog.preserve_compatibility(models['g20xv10'], binary.image(missing_kind)))
    conflicting_kind = copy.deepcopy(xor_source)
    duplicate = bytearray(next(r for r in conflicting_kind[7] if r[4] == 0 and r[5] == 6))
    duplicate[26] ^= 1
    conflicting_kind[7].append(duplicate)
    rejected(lambda: catalog.preserve_compatibility(models['g20xv10'], binary.image(conflicting_kind)))

    conflict = copy.deepcopy(source)
    duplicate = bytearray(conflict[7][0])
    duplicate[26] ^= 1
    conflict[7].append(duplicate)
    rejected(lambda: catalog.preserve_compatibility(models['v750c'], binary.image(conflict)))
    missing = catalog.records(models['v750c'])
    struct.pack_into('<H', missing[7][0], 0, 65535)
    rejected(lambda: catalog.preserve_compatibility(binary.image(missing), sentinels))

    with tempfile.TemporaryDirectory(prefix='devdefault-') as temp:
        root = Path(temp)
        archive = root / 'archive'
        archive.mkdir()
        for name in ('v750c', 'p16l8'):
            origin = ROOT / 'devices' / ('Atmel' if name == 'v750c' else 'cupl') / (name + '.dev')
            (archive / origin.name).write_bytes(origin.read_bytes())
        (archive / 'manifest.json').write_text(json.dumps(dict(format='fusecraft-device-catalog-1', entries=[
            dict(name='v750c', file='v750c.dev', flags=3),
            dict(name='v750c', file='v750c.dev', flags=1),
            dict(name='p16l8', file='p16l8.dev', flags=1)])))
        source_path = root / 'family.dev'
        text = (ROOT / 'devices/families/atf750c.dev').read_text()
        source_path.write_text(text)
        manifest = dict(format='fusecraft-device-catalog-set-2', catalogs=['archive'],
                        hardware=[dict(file='family.dev', devices=['v750c'])])
        manifest_path = root / 'manifest.json'
        manifest_path.write_text(json.dumps(manifest))
        before = catalog.entries(devcompile.compile_directory(root))
        assert [e['name'] for e in before] == ['v750c', 'p16l8']
        assert before[0]['flags'] == 3
        # A valid source edit must reach the default library, while the
        # archival output must stay unchanged.
        modified = text.replace('pin 2  { high = 75 low = 74 }', 'pin 2  { high = 67 low = 66 }')
        modified = modified.replace('pin 3  { high = 67 low = 66 }', 'pin 3  { high = 75 low = 74 }')
        assert modified != text
        source_path.write_text(modified)
        after = catalog.entries(devcompile.compile_directory(root))
        assert before[0]['image'] != after[0]['image']
        assert before[1] == after[1]
        archival = devcompile.compile_directory(root, hardware=False)
        assert catalog.entries(archival)[0]['image'] == expected['v750c']['image']
        # Existing version-1 manifests may carry informational metadata.
        manifest_path.write_text(json.dumps(dict(format='fusecraft-device-catalog-set-1',
            catalogs=['archive'], description='archival catalog')))
        assert devcompile.compile_directory(root) == archival
        source_path.write_text(text)
        malformed = [dict(manifest, format='fusecraft-device-catalog-set-1'),
                     {k: v for k, v in manifest.items() if k != 'hardware'}]
        for definitions in ([], None, {}, [None], [dict(file='family.dev', devices=[])],
                            [dict(file='family.dev', devices=[1])],
                            [dict(file='family.dev', devices=['v750c', 'v750c'])],
                            manifest['hardware'] * 2,
                            [dict(file='family.dev', devices=['absent'])],
                            [dict(file='family.dev', devices=['p16l8'])],
                            [dict(file='../outside.dev', devices=['v750c'])],
                            [dict(file=str(source_path), devices=['v750c'])],
                            [dict(file='archive/v750c.dev', devices=['v750c'])]):
            malformed.append(dict(manifest, hardware=definitions))
        for bad in malformed:
            manifest_path.write_text(json.dumps(bad))
            rejected(lambda: devcompile.compile_directory(root))
        manifest_path.write_text(json.dumps(manifest))
        source_path.unlink()
        output = root / 'catalog.dl'
        result = subprocess.run([sys.executable, str(ROOT / 'tools/devcompile.py'), str(root),
                                 '--catalog-only', '-o', str(output)], capture_output=True, text=True)
        assert result.returncode == 0, result.stderr
        assert output.read_bytes() == archival
        result = subprocess.run([sys.executable, str(ROOT / 'tools/devcompile.py'), str(root),
                                 '-o', str(root / 'missing.dl')], capture_output=True, text=True)
        assert result.returncode == 1 and 'Traceback' not in result.stderr
        assert not (root / 'missing.dl').exists()

        if bindir is not None:
            share = root / 'share'
            share.mkdir()
            installed = bindir.parent / 'share/fusecraft/fusecraft.dl'
            assert installed.read_bytes() == data, 'build did not use the default manifest'
            (share / 'fusecraft.dl').write_bytes(data)
            explicit = root / 'models.dl'
            explicit.write_bytes(catalog.pack_library([dict(name=n, image=b) for n, b in models.items()]))
            env = dict(os.environ, FUSECRAFT_SHARE=str(share))
            env.pop('LIBCUPL', None)
            env.pop('FITTERDIR', None)

            def run(tool, args, cwd):
                exe = bindir / (tool + ('.exe' if os.name == 'nt' else ''))
                p = subprocess.run([str(exe), *map(str, args)], cwd=cwd, env=env,
                                   capture_output=True, text=True, timeout=20)
                assert p.returncode == 0, (tool, args, p.stdout, p.stderr)

            for entry in actual:
                device = entry['name']
                loaded = root / (device + '.image')
                run('devlib_read_test', [installed, device, loaded], root)
                assert loaded.read_bytes() == entry['image'], device
                if device not in models:
                    continue  # Dedicated graph and fitter suites check their behavior.
                if device in FAMILIES['prom']:
                    continue  # devprom checks HEX words and ABS on all library paths.
                pins = catalog.records(entry['image'])[3][0][8]
                is_2500 = device.startswith('v2500')
                clock, data_pin, output_pin = ((1, 2, 5 if pins == 44 else 4) if is_2500 else
                                               (2, 3, 27) if pins == 28 else (1, 2, 23))
                body = (f'Name test; Device {device}; pin {clock}=clk; pin {data_pin}=a; '
                        f'pin {output_pin}=q; q.d=a;\n' + ('q.ck=clk;\n' if device.startswith('v') else ''))
                vectors = 'ORDER:clk,a,q;\nVECTORS:\nC0L\nC1H\n00H\nC0L\n'
                if device in ('p18p8', 'p18u8', 'p18n8'):
                    body = f'Name test;Device {device};pin 2=a;pin 19=q;q=a;'
                    vectors = 'ORDER:a,q;\nVECTORS:\n0L\n1H\n0L\n'
                if device == 'p1016c4':
                    body = 'Name test;Device p1016c4;pin 1=a;pin 24=q;q=a;'
                    vectors = 'ORDER:a,q;\nVECTORS:\n0L\n1H\n0L\n'
                if device == 'p1016pe8':
                    body = 'Name test;Device p1016pe8;pin 1=a;pin 25=q;q=a;'
                    vectors = 'ORDER:a,q;\nVECTORS:\n0L\n1H\n0L\n'
                if device in FAMILIES['pal_ecl_register']:
                    mapping = ([0, 2, 3, 4, 5, 6, 7, 9, 10, 11, 12, 13, 14,
                                16, 17, 18, 19, 20, 21, 23, 24, 25, 26, 27, 28]
                               if device.endswith('lcc') else list(range(25)))
                    extension = 'l' if 'ld' in device else 'd'
                    body = (f'Name test;Device {device};pin {mapping[1]}=reset;'
                            f'pin {mapping[16]}=clk;pin {mapping[13]}=disable;'
                            f'pin {mapping[2]}=a;pin {mapping[20]}=q;q.{extension}=a;')
                    vectors = ('ORDER:reset,clk,disable,a,q;\nVECTORS:\n' +
                               ('1000L\n0001H\n0100H\n0110L\n0100H\n1001L\n'
                                if extension == 'l' else
                                '1000L\n0C01H\n0011L\n0001H\n1001L\n'))
                if device == 'p1016lm4':
                    body = ('Name test;Device p1016lm4;pin 1=reset;pin 9=lg;'
                            'pin 16=rg;pin 13=cg;pin 2=a;pin 5=q;q.l=a;')
                    vectors = 'ORDER:reset,lg,rg,cg,a,q;\nVECTORS:\n10000L\n00001H\n01000H\n00010H\n00000L\n10001L\n'
                if device == 'p1016rm4':
                    body = ('Name test;Device p1016rm4;pin 1=reset;pin 9=lc;'
                            'pin 16=rc;pin 13=cc;pin 2=a;pin 5=q;q.d=a;')
                    vectors = 'ORDER:reset,lc,rc,cc,a,q;\nVECTORS:\n10000L\n000C1H\n0C000L\n00C01L\n10000L\n'
                if device == 'f151':
                    body = 'Name test;Device f151;pin 1=a;pin 2=en;pin 7=q;q=a;q.oe=en;'
                    vectors = 'ORDER:a,en,q;\nVECTORS:\n00Z\n10Z\n01L\n11H\n'
                if device == 'p18v8':
                    body = 'Name test;Device p18v8;pin 1=clk;pin 2=a;pin 19=q;q.d=a;'
                if device == 'p26v12':
                    body = 'Name test;Device p26v12;pin 1=clk;pin 2=a;pin 27=q;q.d=a;q.ckmux=clk;'
                if device == 'g26cv12':
                    body = 'Name test;Device g26cv12;pin 1=clk;pin 2=a;pin 27=q;q.d=a;'
                if device == 'v5000':
                    body = 'Name test;Device v5000;pin 2=clk;pin 1=a;pin 4=q;q.d=a;'
                if device in FAMILIES['pal22p10']:
                    from csim_fixed_pal import DIP24_TO_LCC
                    p = lambda pin: DIP24_TO_LCC[pin] if device.endswith('lcc') else pin
                    body = f'Name test; Device {device}; pin {p(2)}=a; pin {p(23)}=q; q=a;'
                    vectors = 'ORDER:a,q;\nVECTORS:\n0L\n1H\n0L\n'
                if device in FAMILIES['pal22rx8']:
                    from csim_fixed_pal import DIP24_TO_LCC
                    p = lambda pin: DIP24_TO_LCC[pin] if device.endswith('lcc') else pin
                    body = f'Name test; Device {device}; pin {p(1)}=clk; pin {p(2)}=a; pin {p(22)}=q; q.d=a;'
                if device in FAMILIES['pal_simple'] | FAMILIES['pal_polarity']:
                    output_pin = dict(p10=19, p12=18, p14=17, p16=16)[device[:3]]
                    body = f'Name test; Device {device}; pin 2=a; pin {output_pin}=q; q=a;'
                    vectors = 'ORDER:a,q;\nVECTORS:\n0L\n1H\n0L\n'
                if device in FAMILIES['pal_complementary']:
                    from csim_pal_complementary import geometry
                    columns, positive, negative, _ = geometry(device)
                    body = (f'Name test; Device {device}; pin {columns[0]}=a; '
                            f'pin {positive}=q; pin {negative}=!n; q=a; n=a;')
                    vectors = 'ORDER:a,q,n;\nVECTORS:\n0LL\n1HH\n0LL\n'
                if device in FAMILIES['pal_large_p']:
                    from devpal_large_p import geometry
                    inputs, cells = geometry(device)
                    body = f'Name test;Device {device};pin {inputs[0]}=a;pin {cells[0][0]}=q;q=a;'
                    vectors = 'ORDER:a,q;\nVECTORS:\n0L\n1H\n0L\n'
                if device in FAMILIES['pla']:
                    data_pin, output_pin = (9, 18) if device == 'f100' else (1, 19)
                    body = f'Name test;Device {device};pin {data_pin}=a;pin {output_pin}=q;q=a;'
                    vectors = 'ORDER:a,q;\nVECTORS:\n0L\n1H\n0L\n'
                if device in FAMILIES['pla24']:
                    data_pin, output_pin = (7, 16) if device == 'f161' else (1, 27 if device.endswith('lcc') else 23)
                    body = f'Name test;Device {device};pin {data_pin}=a;pin {output_pin}=q;q=a;'
                    vectors = 'ORDER:a,q;\nVECTORS:\n0L\n1H\n0L\n'
                if device in FAMILIES['pls_gates']:
                    data_pin, output_pin = {'f103':(8,18),'f162':(8,14),'f163':(6,16)}[device]
                    body = f'Name test; Device {device}; pin {data_pin}=a; pin {output_pin}=q; q=a;'
                    vectors = 'ORDER:a,q;\nVECTORS:\n0L\n1H\n0L\n'
                if device in FAMILIES['pal_ecl'] | FAMILIES['pal_ecl_g8']:
                    data_pin, output_pin = (3, 5) if pins == 28 else (2, 4)
                    body = f'Name test; Device {device}; pin {data_pin}=a; pin {output_pin}=q; q=a;'
                    vectors = 'ORDER:a,q;\nVECTORS:\n0L\n1H\n0L\n'
                if device in ECL16P:
                    lcc = device.endswith('lcc')
                    body = f'Name test; Device {device}; pin {2 if lcc else 1}=a; pin {24 if lcc else 20}=q; q=a;'
                    vectors = 'ORDER:a,q;\nVECTORS:\n0L\n1H\n0L\n'
                if device in FIXED_PAL | PAL19 | PAL20RP | PAL20X | PAL20XRP | PAL16RP | PAL20P8 | {'p20p10'} | FAMILIES['pal22xp10']:
                    h = fixed_models[device]
                    physical = h['package'].number
                    registered = [c for c in h['cells'] if c['registered']]
                    cell = (registered or h['cells'])[0]
                    body = f'Name test; Device {device}; pin {physical(h["inputs"][0])}=a; pin {physical(cell["pin"])}=q; '
                    if registered:
                        body += f'pin {physical(h["clock"].source)}=clk; pin {physical(h["enable"])}=oe; q.d=a;'
                        vectors = 'ORDER:clk,a,oe,q;\nVECTORS:\nC00L\nC10H\n000H\nC00L\n'
                    else:
                        body += 'q=a;'
                        vectors = 'ORDER:a,q;\nVECTORS:\n0L\n1H\n0L\n'
                if device in shared_models:
                    h = shared_models[device]
                    p = h['package'].number
                    c = next(iter(h['cells'].values()))
                    body = f'Name test; Device {device}; pin {p(2)}=a; pin {p(c["pin"])}=q; '
                    if c['registered']:
                        body += f'pin {p(h["clock"])}=clk; pin {p(h["enable"])}=disable; q.d=a;'
                        vectors = 'ORDER:clk,a,disable,q;\nVECTORS:\nC00L\nC10H\n000H\nC00L\n'
                    else:
                        body += 'q=a;'
                        vectors = 'ORDER:a,q;\nVECTORS:\n0L\n1H\n0L\n'
                if device in g_models:
                    h = g_models[device]
                    p = h['package'].number
                    body = (f'Name test; Device {device}; pin {p(1)}=clk; pin {p(2)}=a; '
                            f'pin {p(h["enable_pin"])}=disable; pin {p(h["cells"][0]["pin"])}=q; q.d=a;')
                    vectors = 'ORDER:clk,a,disable,q;\nVECTORS:\nC00L\nC10H\n000H\nC00L\n'
                if device in FAMILIES['ra8']:
                    body = ('Name test; Device p16ra8; pin 2=a; pin 3=clk; '
                            'pin 11=disable; pin 19=q; q.d=a; q.ck=clk;')
                    vectors = 'ORDER:clk,a,disable,q;\nVECTORS:\nC00L\nC10H\n000H\nC00L\n'
                if device in FAMILIES['ra10']:
                    from csim_ra10_bypass import PACKAGES
                    p = lambda number: PACKAGES[device][number]
                    body = (f'Name test; Device {device}; pin {p(2)}=a; pin {p(3)}=clk; '
                            f'pin {p(13)}=disable; pin {p(23)}=q; q.d=a; q.ck=clk;')
                    vectors = 'ORDER:clk,a,disable,q;\nVECTORS:\nC00L\nC10H\n000H\nC00L\n'
                if device in v8_models:
                    h = v8_models[device]
                    p = h['package'].number
                    input_pin = 3 if h['architecture'] == 'gal16z8' else 2
                    body = f'Name test; Device {device}; pin {p(input_pin)}=a; pin {p(h["cells"][0]["pin"])}=q; '
                    if h['mode'] in ('automatic', 'registered'):
                        body += f'pin {p(1)}=clk; pin {p(h["enable_pin"])}=disable; q.d=a;'
                        vectors = 'ORDER:clk,a,disable,q;\nVECTORS:\nC00L\nC10H\n000H\nC00L\n'
                    else:
                        body += 'q=a;'
                        vectors = 'ORDER:a,q;\nVECTORS:\n0L\n1H\n0L\n'
                        if 'vp8' in device and h['mode'] == 'simple':
                            for c in h['cells'][3:5]:
                                center = p(c['pin'])
                                body += f'pin {center}=c{center}; c{center}=a;'
                if device in peel_models:
                    h = peel_models[device]
                    p = h['package'].number
                    body = (f'Name test; Device {device}; pin {p(1)}=clk; pin {p(2)}=a; '
                            f'pin {p(h["cells"][0]["pin"])}=q; q.d=a;')
                if device in ('f155', 'f157', 'f159'):
                    pin = {'f155': 14, 'f157': 13, 'f159': 12}[device]
                    body = f'Name test;Device {device};pin 1=clk;pin 2=a;pin 11=disable;pin {pin}=q;q.d=a;'
                    vectors = 'ORDER:clk,a,disable,q;\nVECTORS:\nC00L\nC10H\n000H\nC00L\n'
                maps = []
                for label, options in [('default', []), ('explicit', ['-u', explicit])]:
                    work = root / f'{device}-{label}'
                    work.mkdir()
                    (work / 'test.pld').write_text(body)
                    run('cupl', ['-jaxm1', *options, 'test.pld'], work)
                    maps.append(fuses(work / 'test.jed'))
                    (work / 'test.si').write_text(vectors)
                    for flags in ('-l', '-fl'):
                        if flags == '-fl' and device.startswith('g16v8h'):
                            continue  # The 2226-fuse JEDEC decoder is not implemented.
                        run('csim', [flags, *options, 'test'], work)
                assert maps[0] == maps[1], device
                if device.startswith('v750c'):
                    # Register aliases read raw Q before output polarity.
                    # Option bits and package changes cannot invert that path.
                    for kind in ('d', 't'):
                        work = root / f'{device}-negative-alias-{kind}'
                        work.mkdir()
                        (work / 'test.pld').write_text(
                            f'Name test; Device {device}; pin {clock}=clk; '
                            f'pin {data_pin}=a; pin {data_pin + 1}=b; '
                            f'pin {output_pin}=!r; pin {output_pin - 1}=y; '
                            f'pinnode {output_pin + 21}=q; r.{kind}=b; r.ck=clk; y=q&a;')
                        run('cupl', ['-jaxm1', 'test.pld'], work)
                        bits = fuses(work / 'test.jed')
                        assert bits[1170:1172] == [0, 1], device
                        state, lines = 0, []
                        for ck, a, b in [('0', 1, 0), ('C', 1, 0), ('C', 1, 1),
                                         ('0', 1, 0), ('C', 0, 1), ('C', 1, 1)]:
                            if ck == 'C':
                                state = b if kind == 'd' else state ^ b
                            levels = (1 - state, state & a, state)
                            lines.append(ck + str(a) + str(b) + ''.join('LH'[v] for v in levels))
                        (work / 'test.si').write_text('ORDER:clk,a,b,!r,y,q;\nVECTORS:\n' +
                                                      '\n'.join(lines) + '\n')
                        run('csim', ['-fl', 'test'], work)
    print(f'PASS: 453 hardware and 334 fitter entries cover the complete catalog; '
          f'{len(graph_names)} graph and {len(fitter_names)} fitter images preserve every byte '
          'apart from reviewed corrections; '
          f'{len(models)} geometry/behavior fixtures, metadata and selection checks')


if __name__ == '__main__':
    main()
