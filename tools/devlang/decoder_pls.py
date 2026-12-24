# SPDX-License-Identifier: BSD-2-Clause
"""Lower validated sequencer expressions to immutable decoder graphs."""
from .hardware import FixedClock, Mux, Products, Register, require
from .pls155 import Logic, RoutedSum, logic
from .syntax import Expr

PIN, PAD = 1024, 2048


class Graph:
    def __init__(self, model):
        self.model = model
        self.nodes, self.references, self.interned = [], [], {}
        self.registers = {id(c['register']): model['package'].number(c['pin']) for c in model['cells']
                          if 'register' in c}

    def node(self, operation, refs=(), first=0, width=0, value=0):
        require(0 <= first < 1 << 32 and 0 <= width < 1 << 16,
                'sequencer expression coordinates exceed their bounds')
        require(value in (0, 1), 'sequencer expression encoding must be binary')
        limit = 35 if operation == 'DEVPLS_AND' else 34
        require(len(refs) <= limit, 'sequencer expression has too many operands')
        key = operation, tuple(refs), first, width, value
        if key not in self.interned:
            require(len(self.nodes) < PIN - 1 and len(self.references) + len(refs) < 65536,
                    'sequencer decoder graph exceeds its bounds')
            self.interned[key] = len(self.nodes) + 1
            self.nodes.append((first, width, len(refs), len(self.references), operation, value))
            self.references.extend(refs)
        return self.interned[key]

    def expression(self, value):
        if isinstance(value, (int, bool)):
            require(value in (0, 1), 'sequencer constant must be binary')
            return self.node('DEVPLS_CONSTANT', value=int(value))
        if isinstance(value, Register):
            require(id(value) in self.registers, 'unknown sequencer register')
            return PIN + self.registers[id(value)]
        if isinstance(value, Products):
            require(value.first_fuse + value.count * value.array.columns <= self.model['fuses'],
                    'sequencer products exceed the fuse map')
            require(0 <= self.model['complement_column'] < value.array.columns and
                    all(0 <= c < value.array.columns for pair in self.model['columns'].values() for c in pair),
                    'sequencer product column is outside its array')
            refs = tuple(self.node('DEVPLS_PRODUCT', first=value.array.first_fuse +
                                   row * value.array.columns, width=value.array.columns,
                                   value=value.array.connected)
                         for row in range(value.first_row, value.first_row + value.count))
            return refs[0] if len(refs) == 1 else self.node('DEVPLS_OR', refs)
        if isinstance(value, RoutedSum):
            require(0 <= value.column < value.array.columns, 'invalid routed sum column')
            refs = tuple(self.expression(value.array.product(row)) for row in range(value.array.rows))
            return self.node('DEVPLS_ROUTED_SUM', refs,
                             first=value.array.first_fuse + value.column,
                             width=value.array.columns, value=value.array.connected)
        if isinstance(value, Logic):
            refs = tuple(self.expression(v) for v in value.inputs)
            if value.operation == 'not':
                require(len(refs) == 1, 'inversion requires one operand')
                return -refs[0]
            require(value.operation in ('and', 'or') and refs,
                    'unsupported sequencer logic operation')
            return self.node('DEVPLS_' + value.operation.upper(), refs)
        if isinstance(value, Mux):
            s = value.selector
            require(s.positions[-1] < self.model['fuses'], 'sequencer selector exceeds the fuse map')
            require(len(s.positions) <= 4 and s.positions == tuple(
                    range(s.positions[0], s.positions[0] + len(s.positions))),
                    'sequencer decoder requires adjacent selector bits')
            refs = [0] * (1 << len(s.positions))
            for choice, encoding in s.choices.items():
                refs[encoding] = self.expression(value.sources[choice])
            return self.node('DEVPLS_MUX', refs, first=s.positions[0], width=len(s.positions))
        if isinstance(value, Expr) and value.op == 'call':
            name, *args = value.args
            if name.args == ('inverted',) and len(args) == 1:
                return -self.expression(args[0])
            if name.args in (('pin_level',), ('pin',)) and len(args) == 1:
                pin = self.model['package'].number(args[0])
                physical = name.args == ('pin_level',) and pin in self.registers.values()
                return (PAD if physical else PIN) + pin
        require(False, 'unsupported sequencer decoder expression')


def describe(model):
    graph = Graph(model)
    endpoints = []
    kinds = ['DEVPLS_INPUT_PIN'] * (model['package'].pins + 1)
    kinds[model['power']['ground']] = 'DEVPLS_GROUND'
    kinds[model['power']['supply']] = 'DEVPLS_SUPPLY'
    clock = model['clock'].source
    require(isinstance(clock, Expr) and clock.op == 'call' and
            clock.args[0].args == ('pin',), 'sequencer requires a physical clock')
    clock_pin = model['package'].number(clock.args[1])
    kinds[clock_pin] = 'DEVPLS_CLOCK_PIN'
    for cell in model['cells']:
        pin = model['package'].number(cell['pin'])
        if 'register' not in cell:
            kinds[pin] = 'DEVPLS_OUTPUT_PIN'
            endpoints.append((graph.expression(cell['output']), pin, 'DEVPLS_OUTPUT', 0, 0, 0))
        else:
            kinds[pin] = 'DEVPLS_REGISTER_PIN'
            reg, bank = cell['register'], model['banks'][cell['bank']]
            require(reg.kind == 'jk' and isinstance(reg.clock, FixedClock) and
                    reg.clock == model['clock'] and cell['simulation_startup'] == 'low',
                    'unsupported sequencer register contract')
            output = cell['output']
            negative = isinstance(output, Logic) and output.operation == 'not' and output.inputs == (reg,)
            require(output is reg or negative, 'sequencer register output must use raw Q')
            require(cell['feedback'].source is reg, 'sequencer feedback must use raw Q')
            data = logic('or', logic('and', reg.data['j'], logic('not', reg)),
                         logic('and', logic('not', reg.data['k']), reg))
            endpoints.append((graph.expression(data), pin, 'DEVPLS_REGISTER', int(negative), int(negative), clock_pin))
            reset = reg.asynchronous_reset
            if bank['simultaneous'] == 'preset':
                reset = logic('and', reset, logic('not', reg.asynchronous_preset))
            else:
                require(bank['simultaneous'] == 'reset', 'invalid asynchronous control priority')
            endpoints.append((graph.expression(reset), pin, 'DEVPLS_RESET', 0, 0, 0))
            endpoints.append((graph.expression(reg.asynchronous_preset), pin, 'DEVPLS_PRESET', 0, 0, 0))
        endpoints.append((graph.expression(cell['enable']), pin, 'DEVPLS_ENABLE', 0, 0, 0))
    complement = graph.expression(model['complement'])
    # Dedicated enable inputs are represented by pin references in the
    # retained enable expressions, independently of their physical number.
    for ref in graph.references:
        number = abs(ref) - PIN
        if 0 < number <= model['package'].pins and kinds[number] == 'DEVPLS_INPUT_PIN':
            kinds[number] = 'DEVPLS_ENABLE_PIN'
    require(len(graph.nodes) + len(endpoints) <= 192,
            'sequencer decoder exceeds its gate capacity')
    columns = [(model['package'].number(pin), *pair) for pin, pair in model['columns'].items()]
    return graph, endpoints, columns, kinds[1:], complement


def initializer(value):
    if isinstance(value, (tuple, list)):
        return '{' + ', '.join(initializer(v) for v in value) + '}'
    return str(value)


def generate(models):
    from . import binary
    from .decoder import binding
    selected = [m for m in models if m['variants'] and m['architecture'] in ('pls155', 'pls157', 'pls159')]
    out = ['#include "devdecode_pls.h"', '']
    devices = []
    for index, model in enumerate(selected):
        graph, endpoints, columns, kinds, complement = describe(model)
        for typ, name, rows in [('devdecode_pls_expr_t', 'expr', graph.nodes),
                                ('int16_t', 'refs', graph.references),
                                ('devdecode_pls_endpoint_t', 'ends', endpoints),
                                ('devdecode_pls_column_t', 'cols', columns),
                                ('uint8_t', 'pins', kinds)]:
            out.append(f'static const {typ} pls_{name}_{index}[] = {{')
            out.extend('    ' + initializer(row) + ',' for row in rows)
            out.append('};')
        for name, options in model['variants'].items():
            signature = binding(binary.sections(model, options), profile='common')
            devices.append(f'    {{"{name}", UINT64_C({signature}), {model["fuses"]}, '
                           f'{len(graph.nodes)}, {len(graph.references)}, {len(endpoints)}, '
                           f'{model["package"].pins}, {len(columns)}, {model["complement_column"]}, {complement}, '
                           f'pls_expr_{index}, pls_refs_{index}, pls_ends_{index}, pls_cols_{index}, pls_pins_{index}}},')
    out.append('const devdecode_pls_t fusecraft_pls_decoders[] = {')
    out.extend(devices or ['    {0},'])
    out.extend(['};', f'const size_t fusecraft_pls_decoder_count = {len(devices)};', ''])
    return '\n'.join(out).encode('ascii')
