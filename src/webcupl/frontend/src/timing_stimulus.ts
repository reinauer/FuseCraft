// SPDX-License-Identifier: BSD-2-Clause
import { parseDesign } from './artifacts.ts';
import { parseVectorDocument } from './vector_document.ts';
export interface TimingPort {
  name: string;
  direction: 'input' | 'output' | 'inout';
}
export interface TimingNetlist {
  module: string;
  ports: TimingPort[];
  preload: { key: number; name: string }[];
  registers: { instance: string; name: string }[];
}
const nameOf = (name: string) => name.trim().replace(/^\\/, '');
const identifier = (name: string) => '\\' + name + ' ';
const validName = (name: string) =>
  name.length > 0 && name.length <= 1024 && /^[!-\x7e]+$/.test(name) && !name.includes('\\');
export function parseTimingNetlist(text: string): TimingNetlist {
  if (text.length > 16 * 1024 * 1024) throw new Error('Timing netlist exceeds 16 MiB');
  const source = text
    .replace(/\/\*[\s\S]*?\*\/|\/\/[^\r\n]*/g, ' ')
    .replace(/^[ \t]*task\b[\s\S]*?\bendtask\b|^[ \t]*function\b[\s\S]*?\bendfunction\b/gm, ' ');
  const id = '(\\\\[^\\s]+|[A-Za-z_][A-Za-z0-9_$]*)';
  const modules = [
    ...source.matchAll(new RegExp('\\bmodule\\s+' + id + '\\s*\\((.*?)\\)\\s*;', 'gs')),
  ];
  if (modules.length !== 1)
    throw new Error(
      'A fitted timing netlist must contain exactly one module with a scalar interface',
    );
  const module = nameOf(modules[0][1]);
  if (!validName(module)) throw new Error('Invalid fitted module name');
  const declarations = new Map<string, TimingPort['direction']>();
  for (const match of source.matchAll(
    new RegExp('\\b(input|output|inout)\\s+' + id + '\\s*;', 'g'),
  )) {
    const name = nameOf(match[2]);
    if (!validName(name) || declarations.has(name))
      throw new Error('Invalid or duplicate fitted port ' + name);
    declarations.set(name, match[1] as TimingPort['direction']);
  }
  const names = modules[0][2].split(',').map(nameOf);
  if (!names.length || names.length > 1024)
    throw new Error('The fitted interface must contain between 1 and 1024 ports');
  const seen = new Set<string>();
  const ports = names.map((name) => {
    const direction = declarations.get(name);
    if (!validName(name) || !direction || seen.has(name.toLowerCase()))
      throw new Error('Missing scalar declaration or ambiguous fitted port ' + name);
    seen.add(name.toLowerCase());
    return { name, direction };
  });
  if (ports.length !== declarations.size)
    throw new Error('The fitted port declarations differ from the module interface');
  const preload: TimingNetlist['preload'] = [];
  const mappedNames = new Set<string>();
  for (const match of text.matchAll(/^\s*\/\/ FUSECRAFT_PRELOAD (\d+) (.+?)\s*$/gm)) {
    const key = Number(match[1]),
      name = nameOf(match[2]);
    if (
      !Number.isSafeInteger(key) ||
      key < 1 ||
      key > 2147483647 ||
      !validName(name) ||
      mappedNames.has(name.toLowerCase())
    )
      throw new Error('Invalid or duplicate preload mapping');
    mappedNames.add(name.toLowerCase());
    preload.push({ key, name });
  }
  const registers: TimingNetlist['registers'] = [];
  for (const match of text.matchAll(/^\s*\/\/ FUSECRAFT_REGISTER (\S+) (.+?)\s*$/gm)) {
    const name = nameOf(match[2]);
    if (!/^(?:MC\d+|FB\d+_\d+|[A-Z]\d+)\$(?:reg|latch)$/.test(match[1]) || !validName(name))
      throw new Error('Invalid register mapping');
    registers.push({ instance: match[1], name });
  }
  return { module, ports, preload, registers };
}
/**
 * The ispMACH 4000 netlists of machfitr have no preload metadata.  This adds
 * it, with the fusecraft$preload tasks, for each register or latch whose output
 * drives a numbered pin directly: a preload sets its state, as the other
 * fitters' cells do.  Other netlists, and netlists that already have it, are
 * returned unchanged.  (src/gui/common/timing_stimulus.cpp does the same.)
 */
export function addLc4kPreload(netlist: string): string {
  if (netlist.includes('FUSECRAFT_PRELOAD') || netlist.includes('fusecraft$preload')) return netlist;
  // A parameter list may hold one level of parentheses, as in .INIT(1'b0).
  const parameters = String.raw`\s*(#\s*\((?:[^()]|\([^()]*\))*\))?\s*`;
  const plain = '[A-Za-z_][A-Za-z0-9_$]*';
  const cells = new Map<string, { clocked: boolean; checked: boolean }>();
  for (const match of netlist.matchAll(
    new RegExp(String.raw`^[ \t]*lc4k_(dff|tff|latch)` + parameters + `(${plain})\\s*\\(`, 'gm'),
  ))
    if (!cells.has(match[3]))
      cells.set(match[3], {
        clocked: match[1] !== 'latch',
        checked: /\.TIMING_CHECKS\(\s*1\s*\)/.test(match[2] ?? ''),
      });
  const pins = new Map<number, { instance: string; port: string }>();
  for (const match of netlist.matchAll(
    new RegExp(
      String.raw`^[ \t]*lc4k_obuf` +
        parameters +
        String.raw`P([0-9]+)\$obuf\s*\(\s*\.i\(\s*(` +
        plain +
        String.raw`)\s*\)\s*,\s*\.oe\([^()]*\)\s*,\s*\.pad\(\s*(\\\S+|` +
        plain +
        String.raw`)\s*\)\s*\)\s*;`,
      'gm',
    ),
  )) {
    const pin = Number(match[2]),
      data = match[3];
    if (!data.endsWith('_o') || !cells.has(data.slice(0, -2)) || !(pin > 0)) continue;
    pins.set(pin, { instance: data.slice(0, -2), port: nameOf(match[4]) });
  }
  const end = netlist.lastIndexOf('endmodule');
  if (!pins.size || end < 0) return netlist;
  // While preload vectors last, the state of every register and latch is
  // forced to a value of its own: clocks, gates and the pins the test bench
  // releases change nothing, and no timing check sees the changes.
  const hold = 'fusecraft$hold$';
  const sorted = [...pins].sort(([a], [b]) => a - b);
  const storage = [...cells];
  const checked = storage.filter(([, cell]) => cell.checked).map(([instance]) => instance);
  const lines = [
    '    // Added by FuseCraft for preload (P) test vectors: the registers and',
    '    // latches that drive pins, whose state a preload sets.',
    ...sorted.flatMap(([pin, { instance, port }]) => [
      `    // FUSECRAFT_PRELOAD ${pin} ${port}`,
      `    // FUSECRAFT_REGISTER ${instance} ${port}`,
    ]),
    ...storage.map(([instance]) => `    reg ${hold}${instance};`),
    '    task fusecraft$preload_begin; begin',
    ...storage.map(
      ([instance]) =>
        `        ${hold}${instance} = ${instance}.s; force ${instance}.s = ${hold}${instance};`,
    ),
    '`ifdef FUSECRAFT_TIMING_CHECKS',
    ...checked.map((instance) => `        force ${instance}.checked.timing_checks.quiet = 1'b0;`),
    '`endif',
    '    end endtask',
    '    task fusecraft$preload; input integer pin; input value; begin',
    '        case (pin)',
    ...sorted.map(([pin, { instance }]) => `        ${pin}: ${hold}${instance} = value;`),
    '        default: $display("FUSECRAFT_PRELOAD_ERROR invalid pin %0d", pin);',
    '        endcase',
    '    end endtask',
    '    task fusecraft$preload_end; begin',
    // A register keeps the forced state; the clock level at the end of the
    // preload is not an edge.
    ...storage.map(([instance, cell]) =>
      cell.clocked
        ? `        release ${instance}.s; ${instance}.c0 = ${instance}.clk;`
        : `        release ${instance}.s;`,
    ),
    '`ifdef FUSECRAFT_TIMING_CHECKS',
    ...checked.map((instance) => `        release ${instance}.checked.timing_checks.quiet;`),
    '`endif',
    '    end endtask',
  ];
  return netlist.slice(0, end) + lines.join('\n') + '\n' + netlist.slice(end);
}
export function makeTimingStimulus(
  vectors: string,
  source: string,
  netlist: TimingNetlist,
  periodPs = 100000,
  dumpFile = 'design.timing.vcd',
): { verilog: string; durationPs: bigint; notes: string[] } {
  if (!Number.isSafeInteger(periodPs) || periodPs < 4 || periodPs > 1000000000000 || periodPs % 4)
    throw new Error('The vector period must be a multiple of 4 ps, from 4 ps to 1 second');
  if (!dumpFile || /[\\/"\r\n\x00-\x1f]/.test(dumpFile))
    throw new Error('The waveform output needs a plain file name');
  const document = parseVectorDocument(vectors, source);
  if (!document.steps || document.steps > 100000)
    throw new Error('Timing simulation requires between 1 and 100000 test vectors');
  if (document.steps * document.columns.length > 4000000)
    throw new Error('Timing stimulus exceeds four million pin states');
  // Physical ORDER names remain stable across synthesis and must resolve to
  // the emitted netlist's port symbols only inside this private stimulus.
  const physical = new Map(
    parseDesign(source, '', {}).assignments.map((pin) => ['p' + pin.number, pin.name]),
  );
  document.columns.forEach((column) => {
    const negative = column.name.startsWith('!');
    const alias = physical.get(column.name.replace(/^!/, '').toLowerCase());
    if (alias) column.name = (negative ? '!' : '') + alias;
  });
  const columns = new Map<string, { index: number; inverted: boolean }>();
  document.columns.forEach((column, index) => {
    const key = column.name.replace(/^!/, '').toLowerCase();
    if (columns.has(key)) throw new Error('Signal occurs more than once in ORDER: ' + key);
    columns.set(key, {
      index,
      inverted: column.name.startsWith('!') !== column.group.startsWith('!'),
    });
  });
  for (const port of netlist.ports) {
    if (port.direction === 'input' && !columns.has(port.name.toLowerCase()))
      throw new Error('Input is missing from ORDER: ' + port.name);
  }
  const names = new Set(netlist.ports.map((port) => port.name.toLowerCase()));
  let prefix = '__fusecraft_';
  while (netlist.ports.some((port) => port.name.startsWith(prefix))) prefix = '_' + prefix;
  if (document.steps * netlist.ports.length * (prefix.length + 80) * 3 > 64 * 1024 * 1024)
    throw new Error('Generated timing stimulus would exceed 64 MiB');
  const instance = prefix + 'dut';
  const lines = ['`timescale 1ps/1ps', 'module fusecraft_tb;'];
  for (const [index, port] of netlist.ports.entries()) {
    lines.push(`    wire ${identifier(port.name)};`);
    if (port.direction !== 'output')
      lines.push(
        `    reg ${prefix}drive_${index} = 1'bz;`,
        `    assign ${identifier(port.name)}= ${prefix}drive_${index};`,
      );
  }
  lines.push(
    `    ${identifier(netlist.module)}${instance} (${netlist.ports.map((port) => identifier(port.name)).join(', ')});`,
    '    initial begin',
    `        $dumpfile("${dumpFile}");`,
    `        $dumpvars(0, ${instance});`,
  );
  const quarter = periodPs / 4;
  const mapped = new Map(netlist.preload.map((item) => [item.name.toLowerCase(), item.key]));
  const inputNames = new Set(
    netlist.ports
      .filter((port) => port.direction === 'input')
      .map((port) => port.name.toLowerCase()),
  );
  let preloading = false;
  for (const row of document.rows) {
    const states = row.cells.map((cell) => cell.states).join('');
    const preload = states.includes('P');
    if (preload) {
      if (!mapped.size)
        throw new Error(
          `Vector ${row.step} requests preload, but this fitted netlist has no register preload mappings`,
        );
      if (!preloading) lines.push(`        ${instance}.fusecraft$preload_begin();`);
      preloading = true;
      const loads = new Map<number, string>();
      document.columns.forEach((column, index) => {
        const key = column.name.replace(/^!/, '').toLowerCase();
        const state = states[index];
        if (!/[01X]/.test(state)) return;
        const mappedKey = mapped.get(key);
        if (mappedKey === undefined) {
          if (!inputNames.has(key))
            throw new Error(
              `Vector ${row.step} cannot preload ${column.name}: no bonded register mapping is recorded`,
            );
          return;
        }
        if (loads.has(mappedKey) && loads.get(mappedKey) !== state)
          throw new Error(
            `Vector ${row.step} gives conflicting preload values for aliases of pin ${mappedKey}`,
          );
        loads.set(mappedKey, state);
      });
      if (row.repeat > 1) lines.push(`        repeat (${row.repeat}) begin`);
      lines.push(`        // Preload vector ${row.step}`);
      for (const [key, state] of loads)
        lines.push(`        ${instance}.fusecraft$preload(${key}, 1'b${state.toLowerCase()});`);
      for (const [index, port] of netlist.ports.entries()) {
        if (port.direction === 'output') continue;
        const key = port.name.toLowerCase(),
          column = columns.get(key);
        const state = column ? states[column.index] : '';
        if (mapped.has(key)) lines.push(`        ${prefix}drive_${index} = 1'bz;`);
        else if (/[01X]/.test(state))
          lines.push(`        ${prefix}drive_${index} = 1'b${state.toLowerCase()};`);
        else if (state !== 'C' && state !== 'K')
          lines.push(`        ${prefix}drive_${index} = 1'bz;`);
      }
      lines.push(`        #${periodPs};`);
      if (row.repeat > 1) lines.push('        end');
      continue;
    }
    if (preloading) {
      lines.push(`        ${instance}.fusecraft$preload_end();`);
      preloading = false;
    }
    document.columns.forEach((column, index) => {
      if (/[01CK]/.test(states[index]) && !names.has(column.name.replace(/^!/, '').toLowerCase()))
        throw new Error(
          `Vector ${row.step} drives ${column.name}, which is not an external port in the fitted netlist`,
        );
    });
    if (row.repeat > 1) lines.push(`        repeat (${row.repeat}) begin`);
    lines.push(`        // Vector ${row.step}`);
    for (let phase = 0; phase < 3; phase++) {
      if (phase) lines.push(`        #${phase === 1 ? quarter : quarter * 2};`);
      for (const [index, port] of netlist.ports.entries()) {
        const column = columns.get(port.name.toLowerCase());
        const state = column ? states[column.index] : 'X';
        if (port.direction === 'output') {
          if (/[01CK]/.test(state))
            throw new Error(
              `Vector ${row.step} drives output-only port ${port.name}. Use L/H for expected output levels.`,
            );
          continue;
        }
        const clock = state === 'C' || state === 'K';
        if (phase && !clock) continue;
        let value = 'z';
        if (clock) value = (state === 'C') === (phase === 1) ? '1' : '0';
        else if (state === '0' || state === '1') value = state;
        else if (port.direction === 'input') {
          if (state === 'X') value = 'x';
          else if (state !== 'Z')
            throw new Error(
              `Vector ${row.step} has output expectation ${state} on input-only port ${port.name}`,
            );
        }
        if (column?.inverted && (value === '0' || value === '1')) value = value === '0' ? '1' : '0';
        lines.push(`        ${prefix}drive_${index} = 1'b${value};`);
      }
    }
    lines.push(`        #${quarter};`);
    if (row.repeat > 1) lines.push('        end');
    if (lines.length > 2000000)
      throw new Error('Generated timing stimulus exceeds two million statements');
  }
  lines.push(
    '        $display("FUSECRAFT_TIMING_COMPLETE");',
    '        $finish;',
    '    end\nendmodule\n',
  );
  const verilog = lines.join('\n');
  if (verilog.length > 64 * 1024 * 1024)
    throw new Error('Generated timing stimulus exceeds 64 MiB');
  return {
    verilog,
    durationPs: BigInt(document.steps) * BigInt(periodPs),
    notes: [
      'SDF propagation delays and modeled data, toggle and clock-enable setup/hold checks are simulated.',
      'C/K pulses switch at one quarter and three quarters of the vector period. Output expectations are observed, not driven or checked. P vectors load mapped registers as raw Q without polarity inversion.',
    ],
  };
}
/* The PROPERTY lattice options that cupl passes to machfitr and that shape the fit. */
const lc4kOptions = [
  'tPD',
  'tpd_target',
  'tco_target',
  'tsu_target',
  'fmax_target',
  'timing_driven',
];
/** Recover the fresh fitter invocation, preserving its package and strategies.
 * An ispMACH 4000 report names no command; machfitr fits its PLA again. */
export function timingFitterCommand(
  report: string,
  pla?: { path: string; text: string },
): { tool: string; args: string[] } {
  if (/^Design .+ fitted to l[ac]4[0-9]+[a-z]*-[a-z0-9]+/i.test(report)) {
    if (!pla || !/\.pla$/i.test(pla.path) || /[\x00-\x1f]/.test(pla.path) || !pla.text)
      throw new Error('The machfitr input of the ispMACH 4000 fit is missing');
    const options = new Map<string, string>();
    for (const line of pla.text.split(/\r?\n/)) {
      const match = /^#\$ PROPERTY\s+lattice\s+([^\s=]+)\s*=\s*(.*?)[;\s]*$/i.exec(line);
      const name =
        match && lc4kOptions.find((option) => option.toLowerCase() === match[1].toLowerCase());
      if (match && name && match[2]) options.set(name, match[2]);
    }
    return {
      tool: 'machfitr',
      args: [
        pla.path.startsWith('-') ? './' + pla.path : pla.path,
        ...[...options].flatMap(([name, value]) => ['-str', name, value]),
        '-str',
        'Verilog_sim',
        'sdf',
        '-str',
        'timing_report',
        'ON',
      ],
    };
  }
  if (/^xc95fit fit report\s*$/m.test(report)) {
    const design = report.match(/^Design:\s+(.+?)\s*$/m)?.[1];
    const device = report.match(/^Device:\s+(\S+)\s*$/m)?.[1];
    if (
      !design ||
      !/\.(tt2|pla)$/i.test(design) ||
      /[\x00-\x1f]/.test(design) ||
      !device ||
      !/^xc95[0-9]+(?:xl)?[a-z0-9_-]*$/i.test(device)
    )
      throw new Error('The xc95fit report has no supported design and package');
    return {
      tool: 'xc95fit',
      args: [
        design.startsWith('-') ? './' + design : design,
        '-p',
        device,
        '-str',
        'Verilog_sim',
        'sdf',
        '-str',
        'timing_report',
        'ON',
      ],
    };
  }
  const command = report.split(/\r?\n/).find((line) => /^fit150[248]\s/i.test(line));
  if (!command)
    throw new Error(
      'Timing simulation requires an ATF150x, XC9500XL, XC9500 or ispMACH 4000 fitted netlist and SDF report',
    );
  const words: string[] = [];
  let word = '',
    quote = '',
    present = false;
  for (const char of command.trim()) {
    if (quote) {
      if (char === quote) quote = '';
      else word += char;
      present = true;
    } else if (char === '"' || char === "'") {
      quote = char;
      present = true;
    } else if (/\s/.test(char)) {
      if (present) {
        words.push(word);
        word = '';
        present = false;
      }
    } else {
      word += char;
      present = true;
    }
  }
  if (quote) throw new Error('Unterminated quoted argument in fitted report');
  if (present) words.push(word);
  return {
    tool: words[0].toLowerCase(),
    args: [...words.slice(1), '-str', 'timing_netlist', 'ON', '-str', 'timing_report', 'ON'],
  };
}
