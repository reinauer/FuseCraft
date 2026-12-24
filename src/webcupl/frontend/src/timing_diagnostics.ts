// SPDX-License-Identifier: BSD-2-Clause
import type { Diagnostic } from './workspace';
import { parseVectorDocument } from './vector_document.ts';

/** Match cell checks to the vector driving the design at the recorded time. */
export function timingDiagnostics(
  output: string,
  vectorPath: string,
  vectors: string,
  source: string,
  periodPs = 100000,
  registers: { instance: string; name: string }[] = [],
): Diagnostic[] {
  const document = parseVectorDocument(vectors, source);
  const diagnostics: Diagnostic[] = [];
  let omitted = 0;
  for (const line of output.split(/\r?\n/)) {
    if (!line.startsWith('FUSECRAFT_TIMING_VIOLATION\t')) continue;
    const fields = line.split('\t');
    if (
      fields.length !== 7 ||
      !/^\d+$/.test(fields[1]) ||
      !/^(setup|hold)$/.test(fields[3]) ||
      !/^(d|t|ce)$/.test(fields[4]) ||
      !/^\d+$/.test(fields[5]) ||
      !/^\d+$/.test(fields[6])
    )
      throw new Error('The timing simulator returned an invalid violation record');
    if (diagnostics.length >= 10000) {
      omitted++;
      continue;
    }
    const time = BigInt(fields[1]);
    const number = time / BigInt(periodPs) + 1n;
    const vector = Number(number > BigInt(document.steps) ? BigInt(document.steps) : number);
    let first = 0,
      last = document.rows.length;
    while (first < last) {
      const middle = first + Math.floor((last - first) / 2);
      if (document.rows[middle].step <= vector) first = middle + 1;
      else last = middle;
    }
    const row = document.rows[first - 1];
    const kind = fields[3] === 'setup' ? 'Setup' : 'Hold';
    const register = registers.find((item) =>
      fields[2]
        .split('.')
        .some((part) => part === item.instance || part.startsWith(item.instance + '$')),
    );
    const target = register ? `${register.name} (${fields[2]})` : fields[2];
    diagnostics.push({
      file: vectorPath,
      line: row?.line || 0,
      column: 1,
      severity: 'Error',
      code: 'timing-' + fields[3],
      vector,
      message: `${kind} violation at ${fields[1]} ps in ${target} (${fields[4]}): required ${fields[5]} ps, observed ${fields[6]} ps.`,
    });
  }
  if (omitted)
    diagnostics.push({
      file: vectorPath,
      line: 0,
      column: 0,
      vector: 0,
      severity: 'Error',
      code: 'timing-limit',
      message: `${omitted} additional timing violations were omitted from Problems. The waveform recording is retained.`,
    });
  return diagnostics;
}
