// SPDX-License-Identifier: BSD-2-Clause
/** Read fitter reports without assigning time units to structural pass counts. */
export interface TimingValue {
  value: number | null;
  text: string;
}
export interface TimingPath {
  id: string;
  kind: string;
  from: string;
  to: string;
  pin: string;
  minimum: TimingValue;
  delay: TimingValue;
  unit: 'ns' | 'passes' | 'levels';
  signals: string[];
}
export interface TimingRegister {
  id: string;
  name: string;
  location: string;
  clock: string;
  data: string;
  kind: string;
  setup: TimingValue;
  hold: TimingValue;
  ceSetup: TimingValue;
  ceHold: TimingValue;
}
export interface TimingClock {
  id: string;
  name: string;
  kind: string;
  path: TimingValue;
  period: TimingValue;
  frequency: TimingValue;
  from: string;
  to: string;
}
export interface TimingReport {
  path: string;
  format: 'atf150x' | 'xc9500xl' | 'mach' | 'unknown';
  device: string;
  grade: string;
  unit: 'ns' | 'passes' | 'levels';
  conditions: string[];
  notes: string[];
  paths: TimingPath[];
  registers: TimingRegister[];
  clocks: TimingClock[];
}
export function timingValue(text: string): TimingValue {
  if (!/^-?\d+(?:\.\d+)?[+~]*$/.test(text)) return { value: null, text: '—' };
  const value = Number(text.replace(/[+~]/g, ''));
  return Number.isFinite(value) ? { value, text } : { value: null, text: '—' };
}
const missing = () => timingValue('-');
const names = (...values: string[]) => [...new Set(values.filter((s) => s && s !== '-'))];
export function signalMatches(name: string, selected: string[]): boolean {
  const normalize = (text: string) => text.replace(/^!/, '').toLowerCase();
  const value = normalize(name);
  return selected.some((item) => {
    const match = normalize(item);
    return value === match || value.endsWith('.' + match);
  });
}
export function parseTimingReport(path: string, text: string): TimingReport {
  const report: TimingReport = {
    path,
    format: 'unknown',
    device: '',
    grade: '',
    unit: 'ns',
    conditions: [],
    notes: [],
    paths: [],
    registers: [],
    clocks: [],
  };
  const lines = text.replace(/\r\n?/g, '\n').replace(/\x1a/g, '').split('\n');
  const start = lines.findIndex((line) => line.trim() === '** Path Delays **');
  if (start >= 0) {
    report.format = 'atf150x';
    let section = '';
    let note = '';
    // machfitr's ispMACH 4000 reports have a Path column after Slew.
    let pathColumn = false;
    const flush = () => {
      if (note) report.notes.push(note);
      note = '';
    };
    for (const raw of lines.slice(start + 1)) {
      const line = raw.trim();
      if (/^Creating |^\*\*[^*]/.test(line)) break;
      if (!line) {
        flush();
        section = '';
        continue;
      }
      const model = line.match(/^Timing model\s*:\s*(.+?), speed grade (-\d+)(.*)$/);
      if (model) {
        report.device = model[1];
        if (/^XC95[0-9]+XL/i.test(model[1])) report.format = 'xc9500xl';
        report.grade = model[2];
        if (model[3].trim()) report.notes.push('Grade selection: ' + model[3].trim());
        continue;
      }
      const unavailable = line.match(/^Timing data for (.+?) is not available/);
      if (unavailable) {
        report.device = unavailable[1];
        report.notes.push(line);
        continue;
      }
      if (/^(Technology\s*:|Output buffer:|Input buffer\s*:)/.test(line)) {
        report.conditions.push(line);
        continue;
      }
      if (/^(Outputs|Registers|Clock frequency|Derived clocks)$/.test(line)) {
        flush();
        section = line;
        continue;
      }
      const fields = line.split(/\s+/);
      if (section === 'Outputs') {
        if (fields[0] === 'Pin') {
          pathColumn = fields[4] === 'Path';
          continue;
        }
        if (pathColumn) fields.splice(4, 1);
        if (fields.length < 13 || !/^(?:\d+|[A-Z]+\d+)$/.test(fields[0])) {
          report.notes.push('Unrecognized output timing row: ' + line);
          continue;
        }
        const [pin, output] = fields;
        for (const [kind, value, source] of [
          ['tPD', fields[4], fields[5]],
          ['tCO', fields[6], fields[7]],
          ['tAO', fields[8], fields[9]],
          ['tOE', fields[10], fields[13] || '-'],
          ['tOD', fields[11], fields[13] || '-'],
        ]) {
          if (value === '-' && source === '-') continue;
          report.paths.push({
            id: `path-${report.paths.length}`,
            kind,
            from: source,
            to: output,
            pin,
            minimum: missing(),
            delay: timingValue(value),
            unit: 'ns',
            signals: names(source, output),
          });
        }
        continue;
      }
      if (section === 'Registers') {
        if (fields[0] === 'MC') continue;
        if (![8, 10].includes(fields.length) || !/^(?:\d+|FB\d+_\d+|[A-Z]+\d+)$/.test(fields[0])) {
          report.notes.push('Unrecognized register timing row: ' + line);
          continue;
        }
        report.registers.push({
          id: `register-${report.registers.length}`,
          name: fields[1],
          location: /^\d+$/.test(fields[0]) ? 'MC' + fields[0] : fields[0],
          clock: fields[3],
          kind: fields[4],
          data: fields[7],
          setup: timingValue(fields[5]),
          hold: timingValue(fields[6]),
          ceSetup: timingValue(fields[8] || '-'),
          ceHold: timingValue(fields[9] || '-'),
        });
        continue;
      }
      if (section === 'Clock frequency' || section === 'Derived clocks') {
        const clock = line.match(
          /^(\S+) \(([^)]+)\): (?:register to register ([\d.+~]+) ns(?: \((\S+) to (\S+)\))?, )?minimum clock period ([\d.+~]+) ns, fMAX ([\d.]+) MHz(.*)$/,
        );
        if (clock)
          report.clocks.push({
            id: `clock-${report.clocks.length}`,
            name: clock[1],
            kind: clock[2],
            path: timingValue(clock[3] || '-'),
            from: clock[4] || '',
            to: clock[5] || '',
            period: timingValue(clock[6]),
            frequency: timingValue(clock[7]),
          });
        else report.notes.push(line);
        if (clock?.[8].trim())
          report.notes.push(`Clock ${clock[1]}: fMAX ${clock[7]} MHz ${clock[8].trim()}.`);
        continue;
      }
      note += (note ? ' ' : '') + line;
    }
    flush();
  } else if (text.includes('TIMING ANALYSIS') && text.includes('Timing Analysis KEY:')) {
    report.format = 'mach';
    const unit = text.includes('#levels') ? 'levels' : 'passes';
    report.unit = unit;
    report.conditions.push(
      unit === 'levels' ? 'Interconnect levels' : 'Central switch-matrix passes',
    );
    report.notes.push(
      'These are structural counts, not nanoseconds. This report provides no speed grade, hold requirement or clock-frequency limit.',
    );
    report.notes.push(
      'The report names each measured signal; individual path endpoints are not recorded.',
    );
    let rows = false;
    for (const line of lines) {
      if (line.includes('recursive combinatorial paths')) report.notes.push(line.trim());
      if (/^SIGNAL NAME\s+min\s+max/.test(line)) {
        rows = true;
        continue;
      }
      if (!rows) continue;
      const fields = line.trim().split(/\s+/);
      if (fields.length === 9 && fields.slice(1).every((s) => /^(?:\d+|\.\.)$/.test(s))) {
        for (let index = 0; index < 4; index++) {
          if (fields[1 + index * 2] === '..' && fields[2 + index * 2] === '..') continue;
          const kind = ['TSU', 'TCO', 'TPD', 'TCR'][index];
          report.paths.push({
            id: `path-${report.paths.length}`,
            kind,
            from: '',
            to: fields[0],
            pin: '',
            minimum: timingValue(fields[1 + index * 2]),
            delay: timingValue(fields[2 + index * 2]),
            unit,
            signals: [fields[0]],
          });
        }
      } else if (line.trim() === '*** NO DELAYS ****')
        report.notes.push('The report contains no applicable delays.');
    }
  } else {
    report.notes.push(
      'This file has no supported timing section. For an ATF150x, XC9500XL, XC9500 or ispMACH 4000 design, enable timing_report in the fitter options and rebuild.',
    );
  }
  return report;
}
