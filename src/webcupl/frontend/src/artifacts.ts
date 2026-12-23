// SPDX-License-Identifier: BSD-2-Clause
import type { Design, Diagnostic, Signal, WaveData } from './workspace';

export interface DeviceMetadata {
  pins: number;
  fuses: number;
  terms: number;
  package: string;
}
export type DeviceCatalog = Record<string, DeviceMetadata>;

interface Pin {
  name: string;
  number: number;
  activeLow: boolean;
  output: boolean;
}
interface Metadata {
  pins: Map<string, Pin>;
  fields: Map<string, string[]>;
}

const lines = (text: string) => text.replace(/\r\n|\n\r|\r/g, '\n').split('\n');
const withoutComments = (text: string) =>
  text.replace(/\/\*[\s\S]*?(?:\*\/|$)/g, (comment) => comment.replace(/[^\r\n]/g, ' '));
const escapePattern = (text: string) => text.replace(/[.*+?^${}()|[\]\\]/g, '\\$&');
const cleanName = (name: string) => name.replace(/^!\s*/, '').trim();

function expandRange(token: string): string[] | undefined {
  const match = /^(!?)(.*?)(\d+)\s*\.\.\s*!?(.*?)(\d+)$/.exec(token.trim());
  if (!match) return;
  const [, negative, prefix, first, otherPrefix, last] = match;
  if (otherPrefix && prefix.toLowerCase() !== otherPrefix.toLowerCase()) return;
  const start = Number(first);
  const end = Number(last);
  if (!Number.isSafeInteger(start) || !Number.isSafeInteger(end) || Math.abs(start - end) > 512)
    throw new Error(`Unsupported signal range: ${token}`);
  const width = first.length === last.length && first.startsWith('0') ? first.length : 0;
  return Array.from({ length: Math.abs(end - start) + 1 }, (_, offset) => {
    const number = start + offset * (start <= end ? 1 : -1);
    return negative + prefix + String(number).padStart(width, '0');
  });
}

function expandList(text: string): string[] {
  const body = text.trim().replace(/^\[([\s\S]*)\]$/, '$1');
  return body.split(',').flatMap((part) => {
    const token = part.trim();
    return token ? (expandRange(token) ?? [token]) : [];
  });
}

function pin(metadata: Metadata, name: string): Pin {
  const key = cleanName(name).toLowerCase();
  let value = metadata.pins.get(key);
  if (!value) {
    value = { name: cleanName(name), number: 0, activeLow: false, output: false };
    metadata.pins.set(key, value);
  }
  return value;
}

function sourceMetadata(source: string, metadata: Metadata) {
  for (const statement of withoutComments(source).split(';')) {
    const field = /^\s*FIELD\s+([A-Za-z_][\w]*)\s*=\s*([\s\S]+)$/i.exec(statement);
    if (field) {
      if (!metadata.fields.has(field[1].toLowerCase()))
        metadata.fields.set(field[1].toLowerCase(), expandList(field[2]));
      continue;
    }
    const declaration = /^\s*PIN(?:NODE)?\s*([^=]*)=([\s\S]+)$/i.exec(statement);
    if (!declaration) continue;
    const numbers = expandList(declaration[1]);
    const groupNegative = /^\s*!\s*\[/.test(declaration[2]);
    const names = expandList(groupNegative ? declaration[2].replace('!', '') : declaration[2]);
    names.forEach((name, index) => {
      // Macros and equations are resolved by the compiler's .sim output.
      if (!/^!?[A-Za-z_$][\w$]*$/.test(name)) return;
      const value = pin(metadata, name);
      if (!value.number && /^\d+$/.test(numbers[index] ?? ''))
        value.number = Number(numbers[index]);
      if (groupNegative || name.startsWith('!')) value.activeLow = true;
    });
  }
}

function simMetadata(sim: string, metadata: Metadata) {
  let section = '';
  let equation = '';
  let body: string[] = [];
  const flushEquation = () => {
    for (const lhs of equation.split(/\s+/).filter(Boolean)) {
      const [name, extension] = lhs.split('.');
      if (extension?.toLowerCase() !== 'oe' || body.join('\n').trim() !== '0')
        pin(metadata, name).output = true;
    }
    equation = '';
    body = [];
  };
  for (const raw of lines(sim)) {
    const line = raw.trim();
    if (/^%(SIGNAL|FIELD|EQUATION|END)$/i.test(line)) {
      flushEquation();
      section = line.toUpperCase();
      continue;
    }
    if (section === '%SIGNAL') {
      const match = /^PIN(?:NODE)?\s+(\d+)\s*=\s*(!?)([\w.$]+)\s*$/i.exec(line);
      if (match) {
        const value = pin(metadata, match[3]);
        value.name = match[3];
        value.number = Number(match[1]);
        value.activeLow = Boolean(match[2]);
      } else if (line) throw new Error(`Invalid signal metadata: ${line}`);
    } else if (section === '%FIELD') {
      const match = /^FIELD\s+(\w+)\s*=\s*(.+?)\s*;?$/i.exec(line);
      if (match && !metadata.fields.has(match[1].toLowerCase()))
        metadata.fields.set(match[1].toLowerCase(), expandList(match[2]));
      else if (line && !match) throw new Error(`Invalid field metadata: ${line}`);
    } else if (section === '%EQUATION') {
      const arrow = line.indexOf('=>');
      if (arrow >= 0) {
        flushEquation();
        equation = line.slice(0, arrow).trim();
        body.push(line.slice(arrow + 2).trim());
      } else if (line && equation) body.push(line);
    }
  }
  flushEquation();
}

function metadataFor(source: string, sim: string): Metadata {
  const metadata: Metadata = { pins: new Map(), fields: new Map() };
  sourceMetadata(source, metadata);
  simMetadata(sim, metadata);
  return metadata;
}

export function parseDesign(source: string, sim = '', catalog: DeviceCatalog = {}): Design {
  const device = /\bDevice\s+(\w+)\s*;/i.exec(withoutComments(source))?.[1] ?? '';
  const data = Object.hasOwn(catalog, device.toLowerCase())
    ? catalog[device.toLowerCase()]
    : undefined;
  const metadata = metadataFor(source, sim);
  return {
    device,
    known: Boolean(data),
    package: data?.package ?? '',
    pins: data?.pins ?? 0,
    fuses: data?.fuses ?? 0,
    terms: data?.terms ?? 0,
    assignments: [...metadata.pins.entries()]
      .sort(([a], [b]) => (a < b ? -1 : a > b ? 1 : 0))
      .map(([, value]) => value)
      .filter((value) => value.number > 0),
  };
}

function busValue(states: string): string {
  if (/^Z+$/.test(states)) return 'High-Z';
  if (/^[XN]+$/.test(states)) return 'X';
  if (/^\*+$/.test(states)) return '*';
  if (!/^[01LH]+$/.test(states)) return states;
  const bits = states.replace(/L/g, '0').replace(/H/g, '1');
  return BigInt(`0b${bits}`)
    .toString(16)
    .toUpperCase()
    .padStart(Math.ceil(states.length / 4), '0');
}

export function parseWaveform(
  path: string,
  waveform: string,
  companions: { source?: string; sim?: string } = {},
): WaveData {
  const metadata: Metadata = { pins: new Map(), fields: new Map() };
  const headers: string[] = [];
  const vectors: string[] = [];
  const errors: WaveData['errors'] = [];
  for (const raw of lines(waveform.replace(/\x1a/g, ' '))) {
    const line = raw.trim();
    const header = /^#H(?:\s(.*))?$/i.exec(raw);
    if (header) headers.push(header[1] ?? '');
    else if (/^#F\s/i.test(line)) {
      const match = /^#F\s+(\w+)\s*=\s*(.*?)\s*;?$/i.exec(line);
      if (!match) throw new Error(`Invalid waveform field: ${line}`);
      metadata.fields.set(match[1].toLowerCase(), expandList(match[2]));
    } else if (/^#V\s/i.test(line)) {
      const match = /^#V\s+\d+\s+([01CKPLHZX*N]+)$/i.exec(line);
      if (!match) throw new Error(`Invalid waveform vector: ${line}`);
      vectors.push(match[1].toUpperCase());
    } else if (/^#E\s/i.test(line)) {
      const match = /^#E\s+\d+\s+([01CKPLHZX*N])\s+(\S+)$/i.exec(line);
      // Other #E lines are csim's notes on a header line or a test value
      // (#E 0025 after a header field the design names otherwise), not
      // mismatches; the desktop waveform editor skips them too.
      if (!match) continue;
      if (!vectors.length) throw new Error(`Invalid waveform error: ${line}`);
      errors.push({ vector: vectors.length - 1, expected: match[1].toUpperCase(), pin: match[2] });
    }
  }
  const header = withoutComments(headers.join('\n'));
  for (const field of header.matchAll(/\bFIELD\s+(\w+)\s*=\s*([^;]+);/gi))
    metadata.fields.set(field[1].toLowerCase(), expandList(field[2]));
  sourceMetadata(companions.source ?? '', metadata);
  simMetadata(companions.sim ?? '', metadata);
  const order = /\bORDER\s*:([^;]*);/i.exec(header)?.[1];
  if (!order) throw new Error('Missing #H ORDER: definition in .wo file');
  const ordered = order
    .split(',')
    .map((token) => token.trim())
    .filter((token) => token && !/^%\d+$/.test(token));
  const definitions = ordered.map((token) => {
    const name = cleanName(token);
    const range = expandRange(name);
    const field = metadata.fields.get(name.toLowerCase());
    const members = range ?? (field && field.length > 1 ? field.map(cleanName) : [name]);
    if (members.some((member) => !/^[A-Za-z_$][\w.$]*$/.test(member)))
      throw new Error(`Unsupported waveform signal: ${token}`);
    return {
      name: (token.startsWith('!') ? '!' : '') + name,
      members,
      bus: Boolean(range || members.length > 1),
    };
  });
  const pins = definitions.flatMap((signal) =>
    signal.members.map((member) => member.toLowerCase()),
  );
  if (!pins.length) throw new Error('The waveform ORDER: definition has no signals');
  vectors.forEach((vector, index) => {
    if (vector.length !== pins.length)
      throw new Error(
        `Waveform vector ${index + 1} has ${vector.length} states; expected ${pins.length}`,
      );
  });
  // ORDER can repeat a pin. Match the native viewer's last-column lookup.
  const indices = new Map(pins.map((name, index) => [name, index]));
  const signals: Signal[] = definitions.map(({ name, members, bus }) => {
    const columns = members.map((member) => indices.get(member.toLowerCase())!);
    return {
      name,
      bus,
      width: members.length,
      output: members.some(
        (member, index) =>
          metadata.pins.get(member.toLowerCase())?.output ||
          vectors.some((vector) => /[LHZ*]/.test(vector[columns[index]])),
      ),
      values: vectors.map((vector) => {
        const states = columns.map((column) => vector[column]).join('');
        return bus ? busValue(states) : states;
      }),
    };
  });
  return { path, signals, count: vectors.length, errors };
}

function vectorLine(source: string, number: number): number {
  let inVectors = false;
  let seen = 0;
  const sourceLines = lines(withoutComments(source));
  for (let index = 0; index < sourceLines.length; index++) {
    let line = sourceLines[index];
    if (!inVectors) {
      const match = /\bVECTORS\s*:/i.exec(line);
      if (!match) continue;
      inVectors = true;
      line = line.slice(match.index + match[0].length);
    }
    line = line.trim();
    if (line && line !== ';' && !line.startsWith('$') && ++seen === number) return index + 1;
  }
  return 0;
}

function inferredLine(source: string, code: string, message: string): number {
  const sourceLines = lines(withoutComments(source));
  const pinNumber = /pin\/node\s+"?(\d+)"?/i.exec(message)?.[1];
  if (pinNumber) {
    const expression = new RegExp(`^\\s*(?:pin|pinnode|node)\\b[^;]*\\b${pinNumber}\\b`, 'i');
    const index = sourceLines.findIndex((line) => expression.test(line));
    if (index >= 0) return index + 1;
  }
  const symbol = /:\s*"?([A-Za-z_$][\w$]*)"?\s*$/.exec(message)?.[1];
  if (symbol) {
    const expression = new RegExp(`\\b${escapePattern(symbol)}\\b`, 'i');
    const index = sourceLines.findIndex((line) => expression.test(line));
    if (index >= 0) return index + 1;
  }
  if (/(?:ca|ck)$/.test(code) && /device/i.test(message)) {
    const index = sourceLines.findIndex((line) => /^\s*device\b/i.test(line));
    if (index >= 0) return index + 1;
  }
  return 0;
}

export function parseDiagnostics(output: string, file: string, source: string): Diagnostic[] {
  const diagnostics: Diagnostic[] = [];
  const builtin: Record<string, string> = {
    '0001bp': 'Fatal',
    '0006bp': 'Fatal',
    '0010bp': 'Warning',
    '0016bp': 'Fatal',
    '0028cb': 'Warning',
    '0029cb': 'Warning',
  };
  let sourceLine = 0;
  let column = 0;
  let prefixWidth = 0;
  let vector = 0;
  for (const line of lines(output)) {
    const vectorEcho = /^(\d{4}):\s+(.*)$/.exec(line);
    if (vectorEcho) {
      vector = Number(vectorEcho[1]);
      sourceLine = 0;
      column = 0;
      continue;
    }
    const sourceEcho = /^\s*(\d+):(.*)$/.exec(line);
    if (sourceEcho) {
      sourceLine = Number(sourceEcho[1]);
      prefixWidth = line.indexOf(':') + 1;
      column = 0;
      vector = 0;
      continue;
    }
    const caret = /^(\s*)\^/.exec(line);
    if (caret) {
      column = Math.max(1, caret[1].length + 1 - prefixWidth);
      continue;
    }
    const diagnostic = /^\s*\[((?:\d{4}|10xx)[A-Za-z]{1,2})\]\s*(.*)$/.exec(line);
    if (!diagnostic) continue;
    const code = diagnostic[1].toLowerCase();
    let message = diagnostic[2].trim();
    const inline = /\bline\s*\(\s*(\d+)\s*\),?\s*/i.exec(message);
    let lineNumber = inline ? Number(inline[1]) : sourceLine;
    if (inline) message = message.replace(inline[0], '').trim();
    if (!lineNumber && vector && /\.si$/i.test(file)) lineNumber = vectorLine(source, vector);
    else if (!lineNumber && !vector) lineNumber = inferredLine(source, code, message);
    const severity =
      /^(?:Warning|Please note)/i.test(message) || code.endsWith('w')
        ? 'Warning'
        : (builtin[code] ?? (code.endsWith('f') ? 'Fatal' : 'Error'));
    diagnostics.push({
      file,
      code,
      severity,
      message,
      line: lineNumber,
      column: inline || !sourceLine ? 0 : column,
      vector,
    });
  }
  return diagnostics;
}
