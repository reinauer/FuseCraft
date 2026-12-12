// SPDX-License-Identifier: BSD-2-Clause
export interface VcdEvent {
  time: bigint;
  value: string;
}
export interface VcdTrace {
  width: number;
  real: boolean;
  events: VcdEvent[];
}
export interface VcdSignal {
  name: string;
  reference: string;
  range: string;
  trace: VcdTrace;
}
export interface VcdDocument {
  path: string;
  signals: VcdSignal[];
  end: bigint;
  events: number;
  multiplier: bigint;
  unit: string;
  notes: string[];
}
export const maxVcdBytes = 64 * 1024 * 1024;
const maxTime = (1n << 64n) - 1n;
/** Preserve integer ticks; converting absolute timestamps to Number loses edges. */
export function parseVcd(path: string, text: string): VcdDocument {
  if (text.length > maxVcdBytes) throw new Error('VCD file exceeds 64 MiB');
  const document: VcdDocument = {
    path,
    signals: [],
    end: 0n,
    events: 0,
    multiplier: 1n,
    unit: 'ticks',
    notes: [],
  };
  const tokens = /\S+/g;
  const next = () => tokens.exec(text)?.[0];
  const required = () => {
    const token = next();
    if (!token) throw new Error('Unexpected end of VCD file');
    return token;
  };
  const body = () => {
    const fields: string[] = [];
    for (let token = required(); token !== '$end'; token = required()) {
      if (fields.length >= 10000) throw new Error('VCD declaration is too long');
      fields.push(token);
    }
    return fields;
  };
  const scope: string[] = [];
  const traces = new Map<string, VcdTrace>();
  let definitions = true,
    hasDefinitions = false,
    time = 0n,
    timeSeen = false;
  let count = 0;
  const add = (identifier: string, value: string, real: boolean) => {
    const trace = traces.get(identifier);
    if (!trace) throw new Error(`VCD value has no declaration: ${identifier}`);
    if (trace.real !== real) throw new Error('VCD value type disagrees with its declaration');
    if (real) {
      if (
        !/^[+-]?(?:\d+(?:\.\d*)?|\.\d+)(?:[eE][+-]?\d+)?$/.test(value) ||
        !Number.isFinite(Number(value))
      )
        throw new Error('Invalid real VCD value');
    } else {
      value = value.toLowerCase();
      if (!/^[01xz]+$/.test(value) || value.length > trace.width)
        throw new Error('Invalid VCD bit vector');
      value = value.padStart(trace.width, value[0] === 'x' || value[0] === 'z' ? value[0] : '0');
    }
    if (++count > 2000000) throw new Error('VCD file exceeds two million value changes');
    const previous = trace.events.at(-1);
    if (previous?.time === time) previous.value = value;
    else if (previous?.value !== value) trace.events.push({ time, value });
  };
  for (let token = next(); token !== undefined; token = next()) {
    if (token === '$comment' || token === '$date' || token === '$version') {
      body();
      continue;
    }
    if (definitions) {
      if (token === '$scope') {
        const fields = body();
        if (fields.length !== 2 || scope.length >= 128) throw new Error('Invalid VCD scope');
        scope.push(fields[1]);
      } else if (token === '$upscope') {
        if (body().length || !scope.length) throw new Error('Unbalanced VCD scope');
        scope.pop();
      } else if (token === '$timescale') {
        const scale = body()
          .join('')
          .match(/^(1|10|100)(s|ms|us|ns|ps|fs)$/);
        if (!scale || document.unit !== 'ticks')
          throw new Error('Invalid or duplicate VCD timescale');
        document.multiplier = BigInt(scale[1]);
        document.unit = scale[2];
      } else if (token === '$var') {
        const fields = body();
        const real = fields[0] === 'real' || fields[0] === 'realtime';
        if (
          fields.length < 4 ||
          fields.length > 5 ||
          !/^(event|integer|parameter|real|realtime|reg|supply0|supply1|time|tri|triand|trior|trireg|tri0|tri1|wand|wire|wor)$/.test(
            fields[0],
          )
        )
          throw new Error('Unsupported VCD variable declaration');
        if (!/^\d+$/.test(fields[1])) throw new Error('Invalid VCD variable width');
        const width = Number(fields[1]);
        if (!Number.isSafeInteger(width) || width < 1 || width > 4096)
          throw new Error('VCD width must be between 1 and 4096 bits');
        const range = fields[4] || '';
        if (range && !/^\[-?\d+(?::-?\d+)?\]$/.test(range))
          throw new Error('Invalid VCD variable range');
        let trace = traces.get(fields[2]);
        if (trace && (trace.width !== width || trace.real !== real))
          throw new Error('Inconsistent VCD alias declaration');
        if (!trace) {
          trace = { width, real, events: [] };
          traces.set(fields[2], trace);
        }
        if (document.signals.length >= 10000) throw new Error('VCD file exceeds 10000 signals');
        document.signals.push({
          name: [...scope, fields[3]].join('.'),
          reference: fields[3],
          range,
          trace,
        });
      } else if (token === '$enddefinitions') {
        if (body().length || scope.length) throw new Error('Invalid VCD end of definitions');
        definitions = false;
        hasDefinitions = true;
      } else throw new Error(`Unexpected VCD declaration: ${token}`);
      continue;
    }
    if (token.startsWith('#')) {
      if (!/^#\d+$/.test(token)) throw new Error('Invalid VCD timestamp');
      const value = BigInt(token.slice(1));
      if (value > maxTime || (timeSeen && value < time))
        throw new Error('VCD timestamps must increase within the 64-bit range');
      time = value;
      timeSeen = true;
      document.end = value;
    } else if (['$dumpvars', '$dumpall', '$dumpon', '$dumpoff', '$end'].includes(token)) {
      continue;
    } else if (/^[01xXzZ]/.test(token)) add(token.slice(1), token[0], false);
    else if (/^[bB]/.test(token)) add(required(), token.slice(1), false);
    else if (/^[rR]/.test(token)) add(required(), token.slice(1), true);
    else throw new Error(`Unsupported VCD value change: ${token}`);
  }
  if (!hasDefinitions || !document.signals.length)
    throw new Error('VCD file has no signal definitions');
  if (document.unit === 'ticks')
    document.notes.push('No timescale was recorded; the axis uses integer ticks.');
  if (!count) document.notes.push('No value changes were recorded.');
  document.events = count;
  return document;
}
export function valueAt(trace: VcdTrace, time: bigint): string {
  let low = 0,
    high = trace.events.length;
  while (low < high) {
    const middle = Math.floor((low + high) / 2);
    if (trace.events[middle].time <= time) low = middle + 1;
    else high = middle;
  }
  return low ? trace.events[low - 1].value : 'x'.repeat(trace.real ? 1 : trace.width);
}
export function displayValue(
  trace: VcdTrace,
  value: string,
  radix: 'hex' | 'binary' | 'decimal',
): string {
  if (trace.real || trace.width === 1 || radix === 'binary') return value;
  if (/[xz]/.test(value))
    return value.length > 16 && /^(x+|z+)$/.test(value) ? value[0].toUpperCase() : value;
  const number = BigInt('0b' + value);
  return radix === 'decimal' ? number.toString() : '0x' + number.toString(16).toUpperCase();
}
export function formatTime(
  document: Pick<VcdDocument, 'multiplier' | 'unit'>,
  ticks: bigint,
): string {
  return `${ticks * document.multiplier} ${document.unit}`;
}
export function timeToPixel(time: bigint, start: bigint, span: bigint, width: number): number {
  if (span < 1n || !Number.isFinite(width) || width <= 0) return 0;
  return Number(((time - start) * BigInt(Math.round(width * 1000))) / span) / 1000;
}
export function pixelToTime(x: number, start: bigint, span: bigint, width: number): bigint {
  if (width <= 0) return start;
  return (
    start +
    (BigInt(Math.round(Math.max(0, Math.min(width, x)) * 1000)) * span) /
      BigInt(Math.max(1, Math.round(width * 1000)))
  );
}
