#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""The mapping of xc95fit: designs mapped to XC9500XL and XC9500 macrocells.

Every design is compiled by cupl for an XC9500XL device (the help examples
retargeted, with their pins left to the fitter, and the designs of
tests/xc95fit) or synthesized by Yosys to EDIF (tests/xc95fit/*.v, skipped
without yosys). xc95fit -map writes the mapped netlist; xc95fit compares
it with the design itself, and this test compares it once more with its
own reading of cupl's PLA: random levels at the pins and random register
states, the same values at every pin, the same next register states and
controls (a wired AND of the XC9500 as the AND of its macrocells, a
node with an output enable reading 1 while it is off). Some designs also
check the form the mapping chose: product term counts, the XOR term, T
flip-flops, the clock enable, global nets.

Usage: xc95fit_map.py <bindir>
"""
import os
import random
import re
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parent
SOURCE = ROOT.parent
DESIGNS = ROOT / 'xc95fit'
DEVICE = 'xc95144xltq100'


# ---------------------------------------------------------------- the PLA

class Pla:
    def __init__(self, text):
        self.pins, self.inputs, self.labels, self.rows = {}, [], [], []
        self.phase = None
        current = None
        for raw in text.splitlines():
            line = raw.strip()
            if line.startswith('#$'):
                words = line[2:].split()
                if words and words[0] in ('PINS', 'NODES'):
                    for w in words[2:]:
                        m = re.match(r'(.+?)([+-]?)(?::(\d+))?$', w)
                        self.pins[m.group(1)] = (words[0] == 'PINS', m.group(2) == '-')
                current = None
                continue
            if not line or line.startswith('#'):
                continue
            if line.startswith('.'):
                words = line.split()
                current = None
                if words[0] == '.ilb':
                    current = self.inputs
                    self.inputs.extend(words[1:])
                elif words[0] == '.ob':
                    current = self.labels
                    self.labels.extend(words[1:])
                elif words[0] == '.phase':
                    self.phase = words[1]
                continue
            if current is not None:
                current.extend(line.split())
                continue
            chars = line.replace(' ', '')
            self.rows.append((chars[:len(self.inputs)], chars[len(self.inputs):]))
        self.funcs = {}
        for k, label in enumerate(self.labels):
            neg = label.endswith('-')
            label = label.rstrip('-')
            if self.phase and self.phase[k] == '0':
                neg = not neg
            cubes = [[(i, c == '1') for i, c in enumerate(ins) if c in '01']
                     for ins, outs in self.rows if outs[k] in '14']
            # an operand .X<n> of the XOR form (doc/pla-xor.md): the
            # function is the XOR of the sums of its operands
            xor = re.match(r'(.+)\.X\d+$', label)
            if xor:
                label = xor.group(1)
            base, _, ext = label.rpartition('.') if '.' in label else (label, '', '')
            groups, was_neg = self.funcs.get(base, {}).get(ext.lower(), ([], False)) if xor else ([], False)
            self.funcs.setdefault(base, {})[ext.lower()] = (groups + [cubes], neg or was_neg)

    def low(self, name):
        return self.pins.get(name, (False, False))[1]

    def is_pin(self, name):
        return self.pins.get(name, (False, False))[0]


def pla_model(pla, pads, state):
    """values of the design: {name: physical value} of every node, the next
    physical register states and the controls"""
    cache = {}

    def gated(base):
        """a buried node with an output enable (XC9500): it reads 1 while
        the enable is off"""
        f = pla.funcs[base]
        return not pla.is_pin(base) and ('oe' in f or 'coe' in f)

    def seen(base):
        v = phys(base)
        if gated(base):
            v = v or not func(base, 'oe' if 'oe' in pla.funcs[base] else 'coe')
        return v

    def signal(name):
        """the design's value of an input of the rows"""
        if name.endswith('.pin'):
            return pads[name]
        if name in pla.funcs:
            return seen(name) ^ (pla.is_pin(name) and pla.low(name))
        return pads[name] ^ pla.low(name)

    def func(base, ext):
        groups, neg = pla.funcs[base][ext]
        v = False
        for cubes in groups:
            v ^= any(all(signal(pla.inputs[i]) == want for i, want in cube) for cube in cubes)
        return v ^ neg

    def kind(base):
        f = pla.funcs[base]
        for k in ('d', 't', 'l', 'j', 'k', 's', 'r'):
            if k in f:
                return k
        return ''

    def phys(base):
        """the value the node holds or drives"""
        k = kind(base)
        if k != '':
            return state[base]
        if base in cache:
            if cache[base] is None:
                raise RecursionError(base)
            return cache[base]
        cache[base] = None
        v = func(base, '') ^ (pla.is_pin(base) and pla.low(base))
        cache[base] = v
        return v

    out = {}
    for base, f in pla.funcs.items():
        low = pla.is_pin(base) and pla.low(base)
        k = kind(base)
        if k == '':
            out[base + '.value'] = seen(base)
        else:
            q = state[base] ^ low
            if k == 'd':
                d = func(base, 'd')
            elif k == 't':
                d = q ^ func(base, 't')
            elif k in ('j', 'k'):
                j = func(base, 'j') if 'j' in f else False
                kk = func(base, 'k') if 'k' in f else False
                d = (j and not q) or (not kk and q)
            elif k in ('s', 'r'):
                s = func(base, 's') if 's' in f else False
                r = func(base, 'r') if 'r' in f else False
                d = s or (q and not r)
            else:
                d = None
            if k == 'l':
                le = func(base, 'le' if 'le' in f else 'cle')
                dd = func(base, 'l')
                nxt = (le and dd) or (not le and q) or (dd and q)
                ar = func(base, 'ar') if 'ar' in f else False
                ap = func(base, 'ap') if 'ap' in f else False
                nxt = (nxt or ap) and not ar
                out[base + '.value'] = nxt ^ low
            else:
                if 'sp' in f:
                    d = d or func(base, 'sp')
                if 'sr' in f:
                    d = d and not func(base, 'sr')
                if 'cce' in f:
                    d = d if func(base, 'cce') else q
                out[base + '.next'] = d ^ low
                ar = func(base, 'ar') if 'ar' in f else False
                ap = func(base, 'ap') if 'ap' in f else False
                out[base + '.ar'], out[base + '.ap'] = (ap, ar) if low else (ar, ap)
                out[base + '.clk'] = func(base, 'c' if 'c' in f else 'cc')
        for ext in ('oe', 'coe'):
            if ext in f and not gated(base):
                out[base + '.oe'] = func(base, ext)
    return out


# ------------------------------------------------------------ the mapping

class Mapped:
    def __init__(self, text):
        self.mcs, self.globals, self.inputs, self.wands = {}, {}, [], {}
        mc = None
        for line in text.splitlines():
            if line.startswith('#') or not line.strip():
                continue
            words = line.split()
            if words[0] == 'mc':
                mc = {'name': words[1], 'reg': words[2], 'flags': words[3:], 'ctl': {}}
                self.mcs[words[1]] = mc
            elif words[0] in ('input', 'padread'):
                self.inputs.append(words[1])
            elif words[0] == 'wand':
                # a wired AND of macrocell outputs (XC9500 interconnect)
                self.wands[words[1]] = cube(line.split('=', 1)[1])
            elif words[0] == 'global':
                self.globals.setdefault(words[1], []).append((words[2], 'inv' in words[3:]))
            elif words[0] == 'sum':
                inv = len(words) > 1 and words[1] == 'inv'
                body = line.split(None, 2 if inv else 1)[2 if inv else 1] if len(words) > (2 if inv else 1) else '0'
                mc['sum'] = ([] if body.strip() == '0' else [cube(c) for c in body.split('|')], inv)
            elif words[0] == 'xor':
                mc['xor'] = cube(line.split(None, 1)[1])
            elif words[0] == 'takes':
                mc['takes'] = (words[1].lstrip('!'), words[1].startswith('!'))
            elif words[0] in ('clk', 'ce', 'ar', 'ap', 'oe'):
                kind = words[1]
                inv = words[-1] == 'inv'
                rest = words[2:-1] if inv else words[2:]
                mc['ctl'][words[0]] = (kind, cube(' '.join(rest)) if kind == 'pt' else rest[0], inv)


def cube(text):
    text = text.strip()
    if text == '1':
        return []
    return [(lit.strip().lstrip('!'), not lit.strip().startswith('!')) for lit in text.split('&')]


def holds(mc):
    """a combinational macrocell that holds its own value (a latch)"""
    return mc['reg'] == 'comb' and any(n == mc['name'] for c in mc['sum'][0] for n, _ in c)


def mapped_model(net, pads, design_state):
    cache = {}
    state = dict(design_state)
    for name, mc in net.mcs.items():
        if 'takes' in mc:
            other, inv = mc['takes']
            state[name] = design_state[other] ^ inv

    def lit_value(name):
        if name in net.mcs:
            return value(name)
        if name in net.wands:
            return cube_value(net.wands[name])
        return pads[name]

    def cube_value(c):
        return all(lit_value(n) == want for n, want in c)

    def sum_value(mc):
        cubes, inv = mc['sum']
        v = any(cube_value(c) for c in cubes) ^ inv
        if 'xor' in mc:
            v ^= cube_value(mc['xor'])
        return v

    def value(name):
        mc = net.mcs[name]
        if mc['reg'] != 'comb' or holds(mc):
            return state[name]      # what readers see: the stored value
        if name in cache:
            if cache[name] is None:
                return state[name]      # holds itself: a free value
            return cache[name]
        cache[name] = None
        v = sum_value(mc)
        if 'gated' in mc['flags']:
            v = v or not ctl(mc, 'oe')
        cache[name] = v
        return v

    def ctl(mc, k):
        if k not in mc['ctl']:
            return {'ar': False, 'ap': False}.get(k, True)
        kind, what, inv = mc['ctl'][k]
        if kind == 'pt':
            return cube_value(what) ^ inv
        if kind == 'gsr':
            g_inv = [i for n, i in net.globals['gsr'] if n == what][0]
            return pads[what] ^ g_inv
        return pads[what] ^ inv

    out = {}
    for name, mc in net.mcs.items():
        if name.endswith('$reg'):
            # the register of a buried node with an output enable
            v = sum_value(mc)
            if mc['reg'] == 't':
                v ^= state[name]
            base = name[:-4]
            out[base + '.next'] = v
            out[base + '.ar'], out[base + '.ap'] = ctl(mc, 'ar'), ctl(mc, 'ap')
            out[base + '.clk'] = ctl(mc, 'clk')
            continue
        if '$' in name:
            continue
        other, inv = mc.get('takes', (None, False))
        if mc['reg'] == 'comb':
            # a latch gives its next value, other logic its value
            out[name + '.value'] = sum_value(mc)
            if 'gated' in mc['flags']:
                out[name + '.value'] = value(name)
                continue
            if other:
                out[other + '.value'] = out[name + '.value'] ^ inv
                out[name + '.value'] = state[name]
        else:
            v = sum_value(mc)
            if mc['reg'] == 't':
                v ^= state[name]
            if 'ce' in mc['ctl']:
                v = v if ctl(mc, 'ce') else state[name]
            out[name + '.next'] = v
            out[name + '.ar'] = ctl(mc, 'ar')
            out[name + '.ap'] = ctl(mc, 'ap')
            out[name + '.clk'] = ctl(mc, 'clk')
            if other:
                # the register of another node, through the inverter or not
                out[other + '.next'] = v ^ inv
                out[other + '.ar'], out[other + '.ap'] = \
                    (out[name + '.ap'], out[name + '.ar']) if inv else (out[name + '.ar'], out[name + '.ap'])
                out[other + '.clk'] = out[name + '.clk']
                out[name + '.value'] = state[name]
                del out[name + '.next'], out[name + '.ar'], out[name + '.ap'], out[name + '.clk']
        if 'oe' in mc['ctl'] or 'pad' in mc['flags']:
            out[name + '.oe'] = ctl(mc, 'oe')
    return out


def compare(pla, net, name, steps=300):
    rng = random.Random(name)
    pads = sorted(set([n for n in pla.inputs if n not in pla.funcs] + net.inputs))
    regs = sorted(n for n, mc in net.mcs.items() if mc['reg'] != 'comb' or n in loops(pla))
    for step in range(steps):
        p = {n: rng.random() < 0.5 for n in pads}
        s = {n: rng.random() < 0.5 for n in regs}
        if net.wands and step % 2:
            # the terms that read a wired AND, and the wired AND, mostly
            # true: each register as they want it
            terms = [c for mc in net.mcs.values() for c in mc['sum'][0]
                     if any(n in net.wands for n, _ in c)]
            for c in terms + list(net.wands.values()):
                for n, want in c:
                    if n in s and rng.random() < 0.97:
                        s[n] = want
        for n, f in pla.funcs.items():
            s.setdefault(n, rng.random() < 0.5)
        for n in regs:
            if n.endswith('$reg'):
                s[n] = s[n[:-4]]
        a = pla_model(pla, p, s)
        b = mapped_model(net, p, s)
        for key, want in a.items():
            if key.endswith('.oe') and key not in b:
                b[key] = True
            base = key.rsplit('.', 1)[0]
            if key not in b and not pla.is_pin(base):
                continue        # a buried node collapsed into its users, or one nothing reads
            if key not in b:
                raise AssertionError('%s: %s missing in the mapping' % (name, key))
            if b[key] != want:
                raise AssertionError('%s: %s is %s, the design gives %s (pins %s, states %s)'
                                     % (name, key, b[key], want, p, s))


def loops(pla):
    return {n for n, f in pla.funcs.items() if 'l' in f}


# ------------------------------------------------------------------ main

def retarget(text):
    text = re.sub(r'(?im)^(\s*device\s+)[^\s;]+', r'\g<1>' + DEVICE, text, count=1)
    text = re.sub(r'(?im)^\s*property\b[^;]*;', '', text)
    text = re.sub(r'(?i)\bpin\s*(\[[^\]]*\]|\d+)\s*=', 'pin =', text)
    return text


def main():
    bindir = Path(sys.argv[1]).resolve()
    suffix = '.exe' if os.name == 'nt' else ''
    env = dict(os.environ, LIBCUPL=str(bindir.parent / 'share/fusecraft/fusecraft.dl'))
    results = {}

    def tool(name):
        return str(bindir / (name + suffix))

    def run(args, cwd, expected=0):
        p = subprocess.run(args, cwd=cwd, env=env, capture_output=True, text=True, timeout=600)
        out = p.stdout + p.stderr
        assert expected is None or p.returncode == expected, (args, p.returncode, out[-3000:])
        return out

    with tempfile.TemporaryDirectory(prefix='xc95fit-map ') as temp:
        root = Path(temp)
        bad = root / 'bad.pla'
        for data, message in [
            (b'', 'the .i, .o, .ilb and .ob lines do not agree'),
            (b'\r\n#$ PINS 1 :12\r\n', "bad declaration ':12'"),
            (b'#' + b' ' * 512 + b'\n#$ NODES 1 -', "bad declaration '-'"),
        ]:
            bad.write_bytes(data)
            out = run([tool('xc95fit'), '-map', bad.name], root, expected=2)
            assert message in out, out

        sources = [(p, retarget(p.read_text(encoding='latin-1')))
                   for p in sorted((SOURCE / 'doc/help/examples').glob('*.pld'))]
        sources += [(p, p.read_text(encoding='latin-1')) for p in sorted(DESIGNS.glob('*.pld'))]
        for path, text in sources:
            name = path.stem
            work = root / name
            work.mkdir()
            for inc in path.parent.glob('*.inc'):
                shutil.copy(inc, work)
            (work / (name + '.pld')).write_text(text, encoding='latin-1')
            out = run([tool('cupl'), '-jx', name + '.pld'], work, expected=None)
            pla_file = next(work.glob('*.pla'), None)
            if pla_file is None:
                print(f'{name}: not compiled for {DEVICE}')
                continue
            mapped = run([tool('xc95fit'), '-map', pla_file.name], work, expected=None)
            refused = re.search(r'xc95fit: [^\n]*: ([^\n]*(?:without a clock|not supported by the '
                                r'XC9500XL|do not fit its kind of logic|OE on a buried node)[^\n]*)', mapped)
            if refused:
                # a design the device cannot hold (the clock pin of a
                # 22V10, an input register): refused, not mapped
                print(f'{name}: refused: {refused.group(1)}')
                continue
            assert re.search(r'\.jed written|the design does not fit', out), out[-2000:]
            assert '# unused' in mapped and ', unchecked 0' in mapped, mapped[-500:]
            pla = Pla(pla_file.read_text(encoding='latin-1'))
            net = Mapped(mapped)
            compare(pla, net, name)
            stats = re.search(r'# macrocells (\d+), registers \d+, product terms (\d+)', mapped)
            results[name] = (net, mapped)
            print(f'{name}: {stats.group(1)} macrocells, {stats.group(2)} product terms', flush=True)
            if name == 'xc95fit_extract':
                # the same with the shared logic extracted
                mapped = run([tool('xc95fit'), '-map', pla_file.name, '-optimize', 'density', '-extract'], work)
                assert ', unchecked 0' in mapped, mapped[-500:]
                net = Mapped(mapped)
                compare(pla, net, name + ' -extract')
                results[name + '-extract'] = (net, mapped)
        expect(results)
        edif(root, tool, run, results)
    print('xc95fit_map: %d designs' % len(results))


def mc_of(results, design, name):
    return results[design][0].mcs[name]


def expect(results):
    """the forms some designs must get"""
    if 'xc95fit_parity' in results:
        net, text = results['xc95fit_parity']
        # a 14-input parity flattened by cupl into 8192 terms: XOR nodes
        assert len(net.mcs) <= 6, text
    if 'xc95fit_forms' in results:
        net, text = results['xc95fit_forms']
        assert net.mcs['cnt0']['reg'] == 't' and net.mcs['cnt3']['reg'] == 't', text
        assert len(net.mcs['cnt3']['sum'][0]) == 1, text
        assert 'xor' in net.mcs['x5'] and len(net.mcs['x5']['sum'][0]) <= 8, text
        assert len(net.mcs['all5']['sum'][0]) == 1 and net.mcs['all5']['sum'][1], text
        # the clock enable: its product term, or folded into the data
        # when that takes no more terms
        en0 = net.mcs['en0']
        assert len(en0['sum'][0]) + ('ce' in en0['ctl']) <= 2, text
        assert net.globals['gck'][0][0] == 'clk', text


    if 'xc95fit_cover' in results:
        net, text = results['xc95fit_cover']
        # the smallest cover of a function of nine inputs
        rnd = net.mcs['rnd']
        assert len(rnd['sum'][0]) + ('xor' in rnd) <= 20, text
        # one term XORed with another
        xo = net.mcs['xo']
        assert 'xor' in xo and len(xo['sum'][0]) == 1, text


    if 'xc95fit_extract-extract' in results:
        net, text = results['xc95fit_extract-extract']
        # the outputs read a node with the shared sums: a few terms each
        for y in ('y0', 'y1', 'y2', 'y3'):
            nodes = {n for c in net.mcs[y]['sum'][0] for n, _ in c} - {'e0', 'e1', 'e2', 'e3', 'f0', 'f1', 'f2', 'f3'}
            assert nodes and set(nodes) <= set(net.mcs), text
            assert len(net.mcs[y]['sum'][0]) <= 3, text
        stats = re.search(r'# macrocells (\d+), registers \d+, product terms (\d+)', text)
        assert int(stats.group(2)) < 50, text
    if 'xc95fit_resub' in results:
        net, text = results['xc95fit_resub']
        # the parity of seven reads the node of the parity of eight
        sel = net.mcs['sel']
        nodes = {n for c in sel['sum'][0] for n, _ in c} & set(net.mcs)
        assert nodes and len(sel['sum'][0]) + ('xor' in sel) <= 12, text


def edif(root, tool, run, results):
    yosys = shutil.which('yosys')
    designs = sorted(DESIGNS.glob('*.v'))
    if not yosys or not designs:
        print('EDIF: skipped (no yosys)')
        return
    for v in designs:
        work = root / ('edif_' + v.stem)
        work.mkdir()
        shutil.copy(v, work)
        top = v.stem
        subprocess.run([yosys, '-Q', '-T', '-p',
                        f'read_verilog {v.name}; tribuf; synth -top {top} -flatten -noabc; '
                        'dffunmap; abc -g simple; clean; write_edif -pvector bra design.edf'],
                       cwd=work, check=True, capture_output=True)
        mapped = run([tool('xc95fit'), '-map', 'design.edf', '-p', DEVICE], work)
        assert ', unchecked 0' in mapped, mapped[-500:]
        stats = re.search(r'# macrocells (\d+), registers \d+, product terms (\d+)', mapped)
        print(f'{v.stem} (EDIF): {stats.group(1)} macrocells, {stats.group(2)} product terms', flush=True)
        net = Mapped(mapped)
        results['edif_' + v.stem] = (net, mapped)
        if v.stem == 'xc95fit_edif':
            # the parity keeps its XOR gates: XOR terms, a few macrocells
            assert 'xor' in net.mcs['par'], mapped
            assert sum(1 for mc in net.mcs.values() if mc['reg'] == 'comb' and 'xor' in mc) <= 5, mapped


if __name__ == '__main__':
    main()
