// SPDX-License-Identifier: BSD-2-Clause
import { Cpu } from 'lucide-react';
import type { Design } from './workspace';
import { signalMatches } from './timing';

export default function Pinout({
  design,
  select,
  selectedSignals = [],
  selectedPins = [],
}: {
  design: Design;
  selectedSignals?: string[];
  selectedPins?: string[];
  select: (name: string) => void;
}) {
  const byNumber = new Map(design.assignments.map((pin) => [pin.number, pin]));
  const twoRows = design.pins <= 40 && design.pins % 2 === 0 && design.package !== 'LCC / PLCC';
  function pin(number: number) {
    const assignment = byNumber.get(number);
    const selected =
      selectedPins.includes(String(number)) ||
      (assignment && signalMatches(assignment.name, selectedSignals));
    const label = assignment ? `${assignment.activeLow ? '!' : ''}${assignment.name}` : '—';
    return (
      <button
        key={number}
        className={`package-pin ${assignment?.output ? 'output' : ''} ${assignment ? '' : 'unassigned'} ${selected ? 'timing-selected' : ''}`}
        aria-pressed={Boolean(selected)}
        disabled={!assignment}
        aria-label={`Pin ${number}: ${assignment ? label : 'not assigned in source'}`}
        title={`Pin ${number}: ${assignment ? label : 'not assigned in source'}`}
        onClick={() => assignment && select(assignment.name)}
      >
        <span className="pin-name">{label}</span>
        <b>{number}</b>
        <i className="pin-lead" />
      </button>
    );
  }
  if (!twoRows)
    return (
      <div className="package-pin-list">
        {Array.from({ length: design.pins }, (_, i) => pin(i + 1))}
      </div>
    );
  const half = design.pins / 2;
  return (
    <div className="package-pinout" aria-label={`${design.pins}-pin numbered map`}>
      <div className="package-bank left">{Array.from({ length: half }, (_, i) => pin(i + 1))}</div>
      <div className="package-body">
        <div className="chip-notch" />
        <i className="pin-one-mark" />
        <Cpu size={24} strokeWidth={1} />
        <strong>{design.device.toUpperCase()}</strong>
        <small>{design.pins} PINS</small>
      </div>
      <div className="package-bank right">
        {Array.from({ length: half }, (_, i) => pin(design.pins - i))}
      </div>
    </div>
  );
}
