# SPDX-License-Identifier: BSD-2-Clause
"""Lower PAL product arrays, input storage and package wiring."""
import re
import struct

from .hardware import Array, Feedback, FixedClock, FuseMap, Mux, Package, Selector
from .model import atom, call, expect, integer, require, shape
from .syntax import Block, Expr, expanded, symbol


PIN_CLOCK, PIN_ENABLE, DEDICATED_FEEDBACK, NOT_CONNECTED = 5, 9, 11, 19


def compile_model(device):
    templates = {t.name: t for t in device.all('macrocell_template')}
    instances = device.all('macrocell')
    d = expanded(Block(device.kind, device.name, fields=device.fields,
                       children=[c for c in device.children
                                 if c.kind not in ('macrocell', 'macrocell_template')]))
    shape(d, ('architecture', 'mnemonic', 'package', 'pins', 'reference_pins',
              'fuses', 'default_fuse', 'inputs', 'outputs', 'output_polarity',
              'global_clock', 'global_enable'), ('power', 'array', 'pin_columns', 'pin_map', 'input_storage', 'input_bypass'))
    architecture = atom(d.fields['architecture'])
    require(architecture in ('pal_fixed', 'pal24', 'pal19', 'pal20rp', 'pal20rp_enhanced', 'pal20x', 'pal20xrp', 'pal16rp', 'pal22xp10'), 'unsupported fixed PAL architecture')
    programmable = architecture in ('pal20rp', 'pal20rp_enhanced', 'pal20xrp', 'pal16rp', 'pal22xp10')
    pre_register_polarity = architecture in ('pal20rp_enhanced', 'pal20xrp', 'pal16rp')
    xor_registers = architecture in ('pal20x', 'pal20xrp')
    xor_cells = architecture == 'pal22xp10'
    expect(d, dict(default_fuse=0))
    mnemonic = atom(d.fields['mnemonic'])
    require(re.fullmatch(r'[A-Za-z_][A-Za-z_0-9]{0,15}', mnemonic), 'invalid device mnemonic')
    npins = integer(d.fields['reference_pins'], 1, 255, 'reference package pins')
    mapping = d.all('pin_map')
    if mapping:
        shape(mapping[0], ('physical', 'unconnected', 'ground', 'supply'))
        require(all(isinstance(v, list) for v in mapping[0].fields.values()) and
                len(mapping[0].fields['physical']) == npins, 'incomplete reference pin map')
        package = Package(atom(d.fields['package']), d.fields['pins'],
                          **{k: tuple(v) for k, v in mapping[0].fields.items()},
                          drawing=1 if atom(d.fields['package']) == 'ALCC28' else 4)
    else:
        require(d.fields['pins'] == npins, 'package requires a pin map')
        package = Package(atom(d.fields['package']), npins, tuple(range(1, npins + 1)))
    power = d.one('power')
    shape(power, ('ground', 'supply'))
    ground, supply = [integer(power.fields[k], 1, npins, k) for k in ('ground', 'supply')]
    polarity = atom(d.fields['output_polarity'])
    require(polarity == 'selectable' if programmable else polarity in ('active_low', 'active_high'),
            'unsupported PAL output polarity')
    inputs, outputs = d.fields['inputs'], d.fields['outputs']
    require(isinstance(inputs, list) and isinstance(outputs, list) and
            all(type(p) is int for p in inputs + outputs), 'logic pins must be integer lists')
    clock = enable = None
    if d.fields['global_clock'] != symbol('none'):
        clock = FixedClock(integer(call(d.fields['global_clock'], 'pin', 1)[0], 1, npins, 'clock'))
        enable = integer(call(call(d.fields['global_enable'], 'inverted', 1)[0], 'pin', 1)[0],
                         1, npins, 'output enable')
    else:
        expect(d, dict(global_enable='none'))
    controls = [clock.source, enable] if clock else []
    storage = None
    if architecture == 'pal19':
        state = d.one('input_storage')
        shape(state, ('type', 'control', 'trigger', 'power_up'))
        storage_type = atom(state.fields['type'])
        require(storage_type in ('register', 'latch'), 'unsupported input storage')
        expect(state, dict(trigger='rising' if storage_type == 'register' else 'low',
                           power_up='unknown'))
        control = integer(call(state.fields['control'], 'pin', 1)[0], 1, npins, 'storage control')
        controls.append(control)
        storage = dict(type=storage_type, control=control, selectors={})
        require(npins == 24 and control == 14, 'PAL19 requires the DIP24 storage control')
    else:
        require(not d.all('input_storage') and not d.all('input_bypass'),
                'input storage requires the PAL19 profile')
    require(sorted(inputs + outputs + controls + [ground, supply]) == list(range(1, npins + 1)),
            'logic, control and power pins must cover the reference package exactly once')
    a = d.one('array', 'logic')
    shape(a, ('rows', 'columns', 'first_fuse', 'address_order'), ('crosspoint',))
    expect(a, dict(first_fuse=0, address_order='row_major'))
    crosspoint = a.one('crosspoint')
    shape(crosspoint, ('connected', 'disconnected'))
    expect(crosspoint, dict(connected=0, disconnected=1))
    array = Array(a.name, integer(a.fields['rows'], 1, 65535, 'array rows'),
                  integer(a.fields['columns'], 1, 255, 'array columns'), **crosspoint.fields)
    nfuses = integer(d.fields['fuses'], 1, 65535, 'fuse count')
    owners = FuseMap(nfuses)
    if storage:
        bypass = d.one('input_bypass')
        shape(bypass, ('direct', 'stored'), ('pin',))
        expect(bypass, dict(direct=1, stored=0))
        for pin in bypass.children:
            shape(pin, ('fuse',))
            require(pin.name in inputs and pin.name not in storage['selectors'],
                    'input bypass requires a unique logic input')
            selector = Selector((pin.fields['fuse'],), dict(direct=1, stored=0))
            owners.claim(selector.positions, f'pin {pin.name} input bypass')
            storage['selectors'][pin.name] = selector
        require(set(storage['selectors']) == {*range(2, 12), 23}, 'PAL19 requires eleven stored inputs')
        require((array.rows, array.columns, nfuses) == (64, 38, 2443), 'unsupported PAL19 geometry')
        require(sorted(s.positions[0] for s in storage['selectors'].values()) ==
                list(range(array.fuse_count, nfuses)), 'bypass fuses must follow the array')
    columns = d.one('pin_columns')
    shape(columns, children=('pin',))
    require(sorted(p.name for p in columns.children) == sorted(inputs),
            'input columns must cover every dedicated input')
    pin_columns = {}
    for p in columns.children:
        shape(p, ('high', 'low'))
        pin_columns[p.name] = tuple(integer(p.fields[k], 0, array.columns - 1, 'input column')
                                   for k in ('high', 'low'))
    cells = []
    for instance in instances:
        require(instance.parent in templates and not instance.children, 'unknown macrocell template')
        template = templates[instance.parent]
        shape(template, ('parameters',), ('product_terms', 'register', 'output', 'feedback', 'setting')
              if programmable else ('product_terms', 'register', 'output', 'feedback'))
        parameters = [atom(v) for v in expanded(Block('parameters', fields=template.fields)).fields['parameters']]
        require(len(set(parameters)) == len(parameters) and set(instance.fields) == set(parameters),
                'macrocell parameters do not match its template')
        env = expanded(instance).fields
        require(all(type(v) is int for v in env.values()), 'macrocell parameters must be integers')
        cell = expanded(Block(template.kind, children=template.children), env)
        output = cell.one('output')
        shape(output, ('pin', 'source', 'polarity', 'enable'))
        registered = bool(cell.all('register'))
        expected_polarity = ('active_low' if registered and pre_register_polarity else 'polarity') if programmable else 'device.output_polarity'
        expect(output, dict(polarity=expected_polarity))
        pin = integer(output.fields['pin'], 1, npins, 'output pin')
        selector = None
        if programmable:
            setting = cell.one('setting', 'polarity')
            shape(setting, ('fuses', 'active_low', 'active_high'))
            expect(setting, dict(active_low=0, active_high=1))
            require(isinstance(setting.fields['fuses'], list) and len(setting.fields['fuses']) == 1,
                    'polarity requires exactly one fuse')
            selector = Selector(tuple(setting.fields['fuses']), dict(active_low=0, active_high=1))
            owners.claim(selector.positions, f'pin {pin} polarity')
        always = output.fields['enable'] == symbol('always')
        products = cell.one('product_terms')
        shape(products, ('sum_a', 'sum_b', 'output_enable') if xor_cells else
              ('left', 'right') if xor_registers and registered else
              ('sum',) if registered or always else ('sum', 'output_enable'))
        split = 0
        if xor_registers and registered:
            left, right = [call(products.fields[k], 'rows', 3) for k in ('left', 'right')]
            right_terms = 6 if architecture == 'pal20xrp' else 2
            require(left[0] == right[0] == symbol('logic') and left[2] == 2 and
                    right[2] == right_terms and right[1] == left[1] + 2,
                    'XOR registers require adjacent XOR operands with the specified capacities')
            args = (symbol('logic'), left[1], 2 + right_terms)
            split = 2
        else:
            args = call(products.fields['sum_a' if xor_cells else 'sum'], 'rows', 3)
        require(args[0] == symbol('logic'), 'products must use the logic array')
        terms = array.product(*args[1:])
        data = terms
        if xor_cells:
            require(not registered and not always, 'PAL22XP10 requires combinational cells with product enables')
            args = call(products.fields['sum_b'], 'rows', 3)
            require(args[0] == symbol('logic'), 'XOR products must use the logic array')
            second = array.product(*args[1:])
            require(terms.count == 2 and second.count == 6 and
                    second.first_row == terms.first_row+2, 'PAL22XP10 requires adjacent two-plus-six sums')
            data = Expr('call', (symbol('xor'), terms, second))
            terms = array.product(terms.first_row, 8)
        owners.claim_range(terms.first_fuse, terms.count * array.columns, f'pin {pin} data')
        if registered:
            require(clock, 'registered cell requires global clock and enable')
            require(programmable or polarity == 'active_low', 'registered PAL output must be active-low')
            state = cell.one('register', 'state')
            shape(state, ('data', 'clock', 'edge', 'type', 'power_up'))
            expect(state, dict(clock='device.global_clock', edge='rising', type='d',
                               power_up='low' if architecture == 'pal24' or pre_register_polarity or xor_registers else 'unknown'))
            if xor_registers:
                data = state.fields['data']
                if pre_register_polarity:
                    data, select = call(data, 'xor', 2)
                    require(select == symbol('polarity'), 'PAL20XRP polarity must precede D')
                require(call(data, 'xor', 2) == (symbol('left'), symbol('right')),
                        'Register data must XOR both product sums')
            elif pre_register_polarity:
                require(call(state.fields['data'], 'xor', 2) == (symbol('sum'), symbol('polarity')),
                        'enhanced PAL polarity must precede the register')
            else:
                expect(state, dict(data='sum'))
            expect(output, dict(source='state.q', enable='device.global_enable'))
            oe = None
        elif always:
            expect(output, dict(source='sum', enable='always'))
            oe = None
        else:
            expect(output, dict(source='xor(sum_a, sum_b)' if xor_cells else 'sum', enable='output_enable'))
            args = call(products.fields['output_enable'], 'product', 2)
            require(args[0] == symbol('logic'), 'enable product must use the logic array')
            oe = array.product(args[1])
            require(oe.first_row + 1 == terms.first_row, 'enable must precede its sum')
            owners.claim_range(oe.first_fuse, array.columns, f'pin {pin} enable')
        feedback = cell.one('feedback')
        if xor_cells:
            require(feedback.fields.get('source') != symbol('none'),
                    'PAL22XP10 requires physical-pad feedback')
        if feedback.fields.get('source') == symbol('none'):
            shape(feedback, ('source',))
            require(not registered, 'registered cells require Q-bar feedback')
        else:
            shape(feedback, ('source', 'high_column', 'low_column'))
            source = feedback.fields['source']
            if registered:
                value = call(source, 'inverted', 1)[0]
                if programmable and not pre_register_polarity:
                    require(call(value, 'xor', 2) == (symbol('state.q'), symbol('polarity')),
                            'register feedback must follow its polarity selector')
                else:
                    require(value == symbol('state.q'), 'register feedback must use Q-bar')
            else:
                require(call(source, 'pin_level', 1)[0] == pin, 'combinational feedback must use its pad')
            require(pin not in pin_columns, 'duplicate input/feedback pin')
            pin_columns[pin] = tuple(integer(feedback.fields[k], 0, array.columns - 1, 'feedback column')
                                     for k in ('high_column', 'low_column'))
        lowered = dict(pin=pin, products=terms, enable=oe, registered=registered, polarity=selector, split=split)
        if xor_cells:
            lowered.update(split=2, data=data,
                output=Mux(selector, dict(active_high=data, active_low=Expr('call', (symbol('not'), data)))),
                feedback=Feedback(f'pin_level({pin})', *pin_columns[pin], pin))
        cells.append(lowered)
    require(sorted(c['pin'] for c in cells) == sorted(outputs), 'missing or duplicate output cell')
    require(sorted(v for pair in pin_columns.values() for v in pair) == list(range(array.columns)),
            'input and feedback columns overlap or are unassigned')
    require(bool(clock) == any(c['registered'] for c in cells), 'unused register controls')
    owners.complete()
    if architecture == 'pal20x':
        require(npins == 24 and (array.rows, array.columns, nfuses) == (40, 40, 1600) and
                len(cells) == 10 and sum(c['registered'] for c in cells) in (4, 8, 10),
                'unsupported PAL20X geometry')
        require(all(c['products'].count == (4 if c['registered'] else 3) and
                    (c['registered'] or c['enable'] is not None) for c in cells),
                'PAL20X requires four physical rows per output')
    cells.sort(key=lambda c: c['products'].first_row)
    if programmable:
        if architecture == 'pal16rp':
            require((npins, array.rows, array.columns, len(cells), nfuses) == (20, 64, 32, 8, 2056),
                    'unsupported PAL16RP geometry')
        else:
            short_sums = architecture == "pal20rp" and not clock and array.rows == 40
            require(npins == 24 and array.columns == (44 if xor_cells else 40) and
                    len(cells) == (10 if pre_register_polarity or xor_cells or short_sums else 8),
                    'unsupported PAL20RP geometry')
        require([c['polarity'].positions[0] for c in cells] ==
                list(range(array.fuse_count, nfuses)), 'polarity fuses must follow the array in row order')
    registered_polarity = pre_register_polarity and clock is not None
    if xor_cells:
        require((array.rows, nfuses) == (90, 3970) and
                all(c['pin'] == 23-i and c['enable'].first_row == 9*i for i,c in enumerate(cells)),
                'invalid PAL22XP10 cell allocation')
    return dict(name=device.name, architecture=architecture, mnemonic=mnemonic, variants={mnemonic: ()},
                package=package, fuses=nfuses, array=array, columns=pin_columns, cells=cells,
                inputs=inputs, outputs=outputs, clock=clock, enable=enable, ground=ground, supply=supply,
                polarity=polarity, power_up=int(architecture == 'pal24' or registered_polarity or xor_registers),
                storage=storage, pre_register_polarity=registered_polarity,
                fuse_owners=owners.owners)


def sections(model, options):
    from . import binary as dl
    from .pal_simple import plot_program
    require(not options, 'PAL profile has no library option variants')
    result = [[] for _ in range(dl.SECTION_COUNT)]
    cells, array, columns = model['cells'], model['array'], model['columns']
    package = model['package']
    physical = package.number
    registered = [c for c in cells if c['registered']]
    storage = model['storage']
    storage_extension = (dl.DQ if storage['type'] == 'register' else dl.LQ) if storage else None
    combinational = [c for c in cells if c['enable'] is not None]
    # Allocate compiler line IDs from package pins, independently of columns.
    pin_values = {}
    for pin, (high, low) in columns.items():
        # Always-driven output feedback cannot become a primary input,
        # just like register feedback. The node still describes its sum.
        cell = next((c for c in cells if c['pin'] == pin), None)
        kind = (DEDICATED_FEEDBACK if cell['enable'] is None else dl.FEEDBACK) if cell else 0
        pin_values[physical(pin)] = dict(high=high, low=low, kind=kind)
    for pin, kind in [(model['ground'], dl.GROUND), (model['supply'], dl.SUPPLY)]:
        pin_values[physical(pin)] = dict(kind=kind)
    if registered:
        pin_values[physical(model['clock'].source)] = dict(kind=PIN_CLOCK)
        pin_values[physical(model['enable'])] = dict(kind=PIN_ENABLE)
    if storage:
        pin_values[physical(storage['control'])] = dict(kind=PIN_CLOCK)
    for pins, kind in [(package.unconnected, NOT_CONNECTED), (package.ground, dl.GROUND), (package.supply, dl.SUPPLY)]:
        for pin in pins:
            pin_values[pin] = dict(kind=kind)
    lines = {}
    for line, (pin, values) in enumerate(sorted(pin_values.items()), 1):
        lines[pin] = line
        selector = next((s for p, s in storage['selectors'].items() if physical(p) == pin), None) if storage else None
        if selector:
            for extension, choice in [(0, 'direct'), (storage_extension, 'stored')]:
                result[6].append(dl.record(16, dl.PIN_FIELDS, dict(line=line, pin=pin, **values,
                    extension=extension, value=selector.encode(choice), bits=1, fuse=selector.positions[0])))
        else:
            result[6].append(dl.record(16, dl.PIN_FIELDS, dict(line=line, pin=pin, **values)))
    if model['architecture'] == 'pal22xp10':
        # Input IDs follow column order, followed by power and NC pins.
        ordered = [physical(p) for p in sorted(columns, key=columns.get)]
        ordered += [physical(model['ground']), physical(model['supply'])]
        ordered += list(package.unconnected)
        by_pin = {struct.unpack_from('<H', r, 2)[0]: r for r in result[6]}
        result[6] = []
        for line,pin in enumerate(ordered, 1):
            row = bytearray(by_pin[pin]); struct.pack_into('<H', row, 0, line)
            result[6].append(bytes(row)); lines[pin] = line
    polarity = dl.POSITIVE if model['polarity'] == 'active_high' else dl.NEGATIVE
    arrays = {}
    pal24 = model['architecture'] == 'pal24'
    xrp = model['architecture'] == 'pal20xrp'
    # PAL24L10 uses array zero; retain the resource identities so archival
    # compatibility fields transfer without renumbering or inference.
    next_array = 0 if pal24 and not registered else 1
    def product(pin, terms, kind, split=0):
        nonlocal next_array
        number = next_array
        next_array += 1
        result[7].append(dl.record(39, dl.NODE_FIELDS, dict(array=number, pin=physical(pin),
                         extension=dl.ARRAY, kind=kind, first=terms.first_fuse,
                         width=array.columns, terms=terms.count, split=split)))
        return number
    def output(c, number, extension=0, default=0):
        values = dict(array=number, pin=physical(c['pin']), extension=extension,
                      has_default=default, active=1)
        if c['polarity']:
            selector = c['polarity']
            for choice, kind in [('active_high', dl.NORMAL_OUTPUT), ('active_low', dl.INVERTED_OUTPUT)]:
                result[7].append(dl.record(39, dl.NODE_FIELDS, dict(values, kind=kind,
                    select=selector.encode(choice), first=selector.positions[0], width=1)))
        else:
            result[7].append(dl.record(39, dl.NODE_FIELDS, dict(values, kind=polarity)))
    for c in cells:
        pin, terms = c['pin'], c['products']
        if c['registered']:
            number = product(pin, terms, polarity, c['split'])
            if c['polarity'] and not xrp:
                output(c, number, dl.D)
            if not pal24:
                result[7].append(dl.record(39, dl.NODE_FIELDS, dict(array=number, pin=physical(pin), sharing=2)))
            if xrp:
                output(c, number, dl.D)
            elif not c['polarity']:
                output(c, number, dl.D, int(pal24))
            arrays[pin] = (number,)
        elif c['enable'] is None:
            number = product(pin, terms, polarity)
            output(c, number)
            arrays[pin] = (number,)
        else:
            oe = product(pin, c['enable'], dl.CONTROL)
            result[7].append(dl.record(39, dl.NODE_FIELDS, dict(array=oe, pin=physical(pin),
                             extension=dl.OE, kind=dl.CONTROL, default=2)))
            number = product(pin, terms, polarity, c.get('split', 0))
            output(c, number, default=1)
            arrays[pin] = (number, oe)
    def link(pin, line, group, extension=0, **values):
        result[10].append(dl.record(13, dl.LINK_FIELDS, dict(pin=physical(pin), line=line,
                          group=group, extension=extension, **values)))
    def register_links(first_group):
        for group, pin, extension in [(first_group, model['clock'].source, dl.CK),
                                      (first_group + 1, model['enable'], dl.OE_TERM)]:
            link(pin, lines[physical(pin)], group, extension, member=1, source_pin=1,
                 compiler_link=int(pal24))
            for c in registered:
                link(c['pin'], arrays[c['pin']][0], group, dl.D, compiler_link=int(pal24))
    if pal24 and registered:
        register_links(1)
    if xrp:
        register_links(0)
    first_group = (3 if pal24 else 2 if xrp else 1 if storage else 0) if registered else 1
    if model['architecture'] == 'pal20x' and len(registered) == 4:
        first_group = 1
    for group, c in enumerate(combinational, first_group):
        number, oe = arrays[c['pin']]
        enable_first = ((bool(registered) != pal24 and not storage and
                         model['architecture'] != 'pal20x') or
                        model['architecture'] == 'pal22xp10')
        if enable_first:
            link(c['pin'], oe, group, dl.OE, member=1, compiler_link=1)
        link(c['pin'], number, group, compiler_link=1)
        if not enable_first:
            link(c['pin'], oe, group, dl.OE, member=1, compiler_link=1)
    if registered and not pal24 and not xrp:
        register_links(len(combinational) + first_group)
    if storage:
        group = len(combinational) + (3 if registered else 1)
        link(storage['control'], lines[physical(storage['control'])], group, dl.CK,
             member=1, source_pin=1)
        for pin in sorted(storage['selectors']):
            link(pin, lines[physical(pin)], group, storage_extension, source_pin=1)
    attr = bytearray(152)
    for offset, code, value in [(0, 'H', 1), (2, 'B', physical(model['ground'])),
                               (3, 'B', physical(model['supply'])), (8, 'B', package.pins),
                               (11, 'B', package.drawing), (21, 'I', model['fuses']),
                               (25, 'H', len(registered) + (len(storage['selectors']) if storage else 0)), (27, 'B', len(registered)),
                               (29, 'H', array.rows), (37, 'H', array.rows),
                               (39, 'H', next_array), (41, 'H', len(lines) + 1),
                               (43, 'B', 1), (44, 'H', len(combinational)),
                               (47, 'B', 2 if model['pre_register_polarity'] else 0),
                               (49, 'B', model['power_up'])]:
        struct.pack_into('<' + code, attr, offset, value)
    if registered:
        for offset in (51, 53, 54, 56):
            attr[offset] = dl.D
    result[3] = [bytes(attr)]
    if model['architecture'] == 'pal22xp10':
        struct.pack_into('<H', attr, 0, 2)
        attr[11] = 4
        result[3] = [bytes(attr)]
    extensions = ([('oe', dl.OE)] if combinational else []) + ([('d', dl.D)] if registered else [])
    if storage:
        extensions = [('oe', dl.OE), ('dq' if storage['type'] == 'register' else 'lq', storage_extension)] + ([('d', dl.D)] if registered else [])
    if pal24 or xrp:
        extensions.reverse()
    result[4] = [dl.text_field(name, 20) + bytes([code]) for name, code in extensions]
    plotted = dict(model, cells=[dict(pin=physical(c['pin']), products=array.product(
        c['enable'].first_row if c['enable'] else c['products'].first_row,
        c['products'].count + (1 if c['enable'] else 0))) for c in cells])
    result[8] = plot_program(plotted)
    selectors = [(p, s, 'In #') for p, s in storage['selectors'].items()] if storage else []
    selectors += [(c['pin'], c['polarity'], 'Pol #') for c in cells if c['polarity']]
    if selectors:
        # Add each selector once, in its physical fuse-address order.
        end = result[8].pop()
        for group, (pin, selector, label) in enumerate(sorted(selectors,
                key=lambda item: item[1].positions), len(cells) + 1):
            def emit(op, a=0, b=0, c=0, d=0, text=' '):
                result[8].append(dl.text_field(text, 9) + struct.pack('<BBIIII', op, group, a, b, c, d))
            emit(14, 2, physical(pin))
            emit(3, 1, 1, 0, selector.positions[0])
            emit(17, 2, text=label)
            emit(7)
            emit(5, 0, 0, 1, 1, 'x-')
            emit(10, 1)
            emit(8, d=1)
        result[8].append(end)
    return result
