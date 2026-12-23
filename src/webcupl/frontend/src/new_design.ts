// SPDX-License-Identifier: BSD-2-Clause
// The specs of File > New Project and New Simulation: what FuseCraft Web hands
// `cupl --new-design` and `cupl --new-simulation` (src/cupl/new_design.c),
// the generators the desktop IDE runs too.

export type DesignLanguage = 'cupl' | 'verilog' | 'vhdl' | 'abel' | 'palasm';
export const designLanguages: { id: DesignLanguage; name: string; suffix: string }[] = [
  { id: 'cupl', name: 'CUPL', suffix: 'pld' },
  { id: 'verilog', name: 'Verilog', suffix: 'v' },
  { id: 'vhdl', name: 'VHDL', suffix: 'vhd' },
  { id: 'abel', name: 'ABEL-HDL', suffix: 'abl' },
  { id: 'palasm', name: 'PALASM', suffix: 'pds' },
];
export const languageOf = (id: DesignLanguage) => designLanguages.find((l) => l.id === id)!;
export const isRtlLanguage = (id: DesignLanguage) => id === 'verilog' || id === 'vhdl';

export const headerFields = [
  'name',
  'partno',
  'date',
  'revision',
  'designer',
  'company',
  'assembly',
  'location',
] as const;
export type HeaderField = (typeof headerFields)[number];
export type DesignHeader = Record<HeaderField, string>;
export const headerLabels: Record<HeaderField, string> = {
  name: 'Name',
  partno: 'Partno',
  date: 'Date',
  revision: 'Revision',
  designer: 'Designer',
  company: 'Company',
  assembly: 'Assembly',
  location: 'Location',
};

// The dialog's date: today as MM/DD/YYYY.
export function today(now = new Date()): string {
  const two = (n: number) => String(n).padStart(2, '0');
  return `${two(now.getMonth() + 1)}/${two(now.getDate())}/${now.getFullYear()}`;
}

// The New Project dialog's values for empty fields.
export function headerDefaults(designer = '', now = new Date()): DesignHeader {
  return {
    name: 'NewDesign',
    partno: '00',
    date: today(now),
    revision: '01',
    designer: designer || 'Engineer',
    company: 'FuseCraft',
    assembly: 'None',
    location: 'None',
  };
}
export const defaultDevice = 'g16v8a';

export type PinKind = 'input' | 'output' | 'pinnode';
export const pinKinds: PinKind[] = ['input', 'output', 'pinnode'];
export const pinKindLabels: Record<PinKind, string> = {
  input: 'Input',
  output: 'Output',
  pinnode: 'Pinnode',
};
const namePrefixes: Record<PinKind, string> = { input: 'in', output: 'out', pinnode: 'node' };
export interface PinRow {
  kind: PinKind;
  number: string;
  name: string;
  activeLow: boolean;
  comment: string;
  // A number the user typed stays; the generator numbers the other inputs
  // and outputs from the device's free pins.
  edited: boolean;
}
export type PinCounts = Record<PinKind, number>;
export const defaultCounts: PinCounts = { input: 2, output: 1, pinnode: 0 };

// The rows for new counts: rows keep their place in their group, new ones
// are named in0, out0, node0 and so on.
export function syncPinRows(rows: PinRow[], counts: PinCounts): PinRow[] {
  return pinKinds.flatMap((kind) => {
    const previous = rows.filter((row) => row.kind === kind);
    return Array.from(
      { length: Math.max(0, Math.min(64, Math.floor(counts[kind]) || 0)) },
      (_, i) =>
        previous[i] ?? {
          kind,
          number: '',
          name: namePrefixes[kind] + i,
          activeLow: false,
          comment: '',
          edited: false,
        },
    );
  });
}

// A spec value stays on its line.
const line = (value: string) => value.replace(/[\r\n]+/g, ' ').trim();

export class SpecError extends Error {}

// The spec of the dialog. Pins whose number the user did not type are sent
// as "*", which the generator numbers as the dialog does.
export function designSpec(options: {
  header: DesignHeader;
  device: string;
  language: DesignLanguage;
  rows: PinRow[];
  file?: string;
}): string {
  const out: string[] = [];
  for (const field of headerFields) out.push(`${field}=${line(options.header[field])}`);
  out.push(`device=${line(options.device)}`);
  out.push(`language=${options.language}`);
  if (options.file !== undefined) out.push(`file=${line(options.file)}`);
  for (const row of options.rows) {
    const number = line(row.number);
    const name = line(row.name);
    if (number.includes(';') || name.includes(';'))
      throw new SpecError(`Remove the ";" from the pin ${name || number}.`);
    const automatic = !row.edited && row.kind !== 'pinnode';
    out.push(
      `${row.kind}=${automatic ? '*' : number};${name};${row.activeLow ? 1 : 0};${line(row.comment)}`,
    );
  }
  return out.join('\n') + '\n';
}

// The numbers --print spec gave the pins, in the order of the rows.
export function specPinNumbers(spec: string): string[] {
  return spec
    .split('\n')
    .filter((text) => /^(input|output|pinnode)=/.test(text))
    .map((text) =>
      text
        .slice(text.indexOf('=') + 1)
        .split(';')[0]
        .trim(),
    );
}

// The pins the generator numbered, put into the rows. Rows the user
// numbered keep their number.
export function numberRows(rows: PinRow[], numbers: string[]): PinRow[] {
  if (numbers.length !== rows.length) return rows;
  let changed = false;
  const next = rows.map((row, i) => {
    if (row.edited || row.kind === 'pinnode' || row.number === numbers[i]) return row;
    changed = true;
    return { ...row, number: numbers[i] };
  });
  return changed ? next : rows;
}

// The project settings (.rtl.json) of a new Verilog or VHDL design, as the
// IDE writes them.
export function rtlProject(source: string, top: string, device: string): string {
  const primary = source.split('/').pop()!;
  const stem = primary.replace(/\.[^.]*$/, '');
  const vhdl = /\.(vhd|vhdl)$/i.test(source);
  const project = {
    top,
    device,
    sources: [primary],
    pinFile: stem + '.pins',
    ...(vhdl
      ? {
          architecture: '',
          vhdlStandard: '08',
          workLibrary: 'work',
          generics: {},
          librarySources: [],
        }
      : { includeDirectories: [], defines: {} }),
  };
  return JSON.stringify(project, null, 2) + '\n';
}

// The checks the IDE makes before it writes the settings.
export function rtlProblem(source: string, top: string, device: string): string {
  const vhdl = /\.(vhd|vhdl)$/i.test(source);
  if (!(vhdl ? /^[A-Za-z][A-Za-z0-9]*(?:_[A-Za-z0-9]+)*$/ : /^[A-Za-z_][A-Za-z0-9_$]*$/).test(top))
    return vhdl
      ? 'Enter the name of the top-level VHDL entity.'
      : 'Enter the name of the top-level Verilog module.';
  if (!/^[A-Za-z0-9_]+$/.test(device)) return 'Choose a device from the device library.';
  return '';
}

// ---------------------------------------------------------------------------
// New Simulation: the signal= lines of `cupl --new-simulation --print spec`.

export type SignalRole = 'input' | 'clock' | 'output';
export const signalRoles: { id: SignalRole; label: string }[] = [
  { id: 'input', label: 'Input (0/1)' },
  { id: 'clock', label: 'Clock Input (C)' },
  { id: 'output', label: 'Output (* / L / H)' },
];
export interface SimulationSignal {
  include: boolean;
  name: string;
  pin: string;
  activeLow: boolean;
  role: SignalRole;
}
export interface SimulationSpec {
  header: string[]; // the key=value lines of the header, as printed
  signals: SimulationSignal[];
}

function unescape(text: string): string {
  return text.replace(/\\(.)/g, (_, c: string) => (c === 'n' ? '\n' : c === 'r' ? '\r' : c));
}
const escape = (text: string) =>
  text.replace(/[\\;\n\r]/g, (c) => (c === '\n' ? '\\n' : c === '\r' ? '\\r' : '\\' + c));
function splitEscaped(text: string): string[] {
  const fields: string[] = [];
  let current = '';
  for (let i = 0; i < text.length; i++) {
    if (text[i] === '\\' && i + 1 < text.length) {
      current += text.slice(i, i + 2);
      i++;
    } else if (text[i] === ';') {
      fields.push(current);
      current = '';
    } else current += text[i];
  }
  fields.push(current);
  return fields.map(unescape);
}

export function parseSimulationSpec(spec: string): SimulationSpec {
  const header: string[] = [];
  const signals: SimulationSignal[] = [];
  for (const text of spec.split('\n')) {
    const key = text.slice(0, text.indexOf('='));
    if (key === 'signal') {
      const [pin = '', name = '', low = '0', role = 'input', include = '1'] = splitEscaped(
        text.slice(text.indexOf('=') + 1),
      );
      signals.push({
        pin,
        name,
        activeLow: low === '1',
        role: role === 'clock' || role === 'output' ? role : 'input',
        include: include !== '0',
      });
    } else if (key && key !== 'vectors' && key !== 'file') header.push(text);
  }
  return { header, signals };
}

export function simulationSpec(spec: SimulationSpec, vectors: number): string {
  return (
    [
      ...spec.header,
      `vectors=${vectors}`,
      ...spec.signals.map(
        (s) =>
          `signal=${escape(s.pin)};${escape(s.name)};${s.activeLow ? 1 : 0};${s.role};${s.include ? 1 : 0}`,
      ),
    ].join('\n') + '\n'
  );
}

// The wizard's guess at a clock input from its name: clk, clock, or a name
// with "ck" on pin 1.
export function looksLikeClock(name: string, pin: string): boolean {
  const lower = name.toLowerCase();
  return lower === 'clk' || lower === 'clock' || (pin === '1' && lower.includes('ck'));
}

// The CUPL text the wizard reads for a design: RTL synthesis and ABEL-HDL
// translation write stem.synth, PALASM translation stem.cupl.
export function simulationInput(source: string): {
  path: string;
  missing: string;
} {
  const stem = source.replace(/\.[^./]*$/, '');
  if (/\.(v|sv|vhd|vhdl)$/i.test(source))
    return {
      path: stem + '.synth',
      missing: 'Compile the RTL design first to create its simulation signal names.',
    };
  if (/\.abl$/i.test(source))
    return {
      path: stem + '.synth',
      missing: 'Compile the ABEL-HDL design first to create its simulation signal names.',
    };
  if (/\.pds$/i.test(source))
    return {
      path: stem + '.cupl',
      missing: 'Compile the PALASM design first to create its simulation signal names.',
    };
  return { path: source, missing: '' };
}
