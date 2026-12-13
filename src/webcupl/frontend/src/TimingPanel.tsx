// SPDX-License-Identifier: BSD-2-Clause
import { useState } from 'react';
import { ArrowDown, ArrowUp, ArrowRight, Clock3, FileText, RefreshCw, Play } from 'lucide-react';
import type { TimingReport, TimingValue } from './timing';
import './timing.css';

export interface TimingSelection {
  id: string;
  signals: string[];
  pins: string[];
}
type Cell = string | TimingValue;
interface Row {
  id: string;
  cells: Cell[];
  signals: string[];
  pins: string[];
}
function tableValue(cell: Cell): string | number | null {
  return typeof cell === 'string' ? cell : cell.value;
}
function TimingTable({
  title,
  columns,
  rows,
  selected,
  select,
}: {
  title: string;
  columns: string[];
  rows: Row[];
  selected: string;
  select: (selection: TimingSelection) => void;
}) {
  const [sort, setSort] = useState({ column: 0, reverse: false });
  const ordered = [...rows].sort((a, b) => {
    const left = tableValue(a.cells[sort.column]),
      right = tableValue(b.cells[sort.column]);
    if (left === null) return right === null ? 0 : 1;
    if (right === null) return -1;
    const order =
      typeof left === 'number' && typeof right === 'number'
        ? left - right
        : String(left).localeCompare(String(right), undefined, { numeric: true });
    return sort.reverse ? -order : order;
  });
  return (
    <section className="timing-section">
      <h3>
        {title}
        <span>{rows.length}</span>
      </h3>
      {!rows.length ? (
        <p className="timing-no-rows">No applicable entries in this report.</p>
      ) : (
        <table aria-label={title}>
          <thead>
            <tr>
              {columns.map((column, index) => (
                <th
                  key={column}
                  aria-sort={
                    sort.column === index ? (sort.reverse ? 'descending' : 'ascending') : 'none'
                  }
                >
                  <button
                    onClick={() =>
                      setSort({ column: index, reverse: sort.column === index && !sort.reverse })
                    }
                  >
                    {column}
                    {sort.column === index &&
                      (sort.reverse ? <ArrowDown size={11} /> : <ArrowUp size={11} />)}
                  </button>
                </th>
              ))}
            </tr>
          </thead>
          <tbody>
            {ordered.map((row) => (
              <tr
                key={row.id}
                className={selected === row.id ? 'selected' : ''}
                aria-selected={selected === row.id}
                tabIndex={0}
                onClick={() => select(row)}
                onKeyDown={(event) => {
                  if (event.key === 'Enter' || event.key === ' ') {
                    event.preventDefault();
                    select(row);
                  }
                }}
              >
                {row.cells.map((cell, index) => (
                  <td key={index} className={typeof cell === 'string' ? '' : 'numeric'}>
                    {typeof cell === 'string' ? cell || '—' : cell.text}
                  </td>
                ))}
              </tr>
            ))}
          </tbody>
        </table>
      )}
    </section>
  );
}
export default function TimingPanel({
  report,
  paths,
  source,
  setSource,
  loading,
  error,
  selected,
  select,
  showSignals,
  refresh,
  contextDevice,
  stale,
  runSimulation,
  busy,
}: {
  report: TimingReport | null;
  paths: string[];
  source: string;
  setSource: (path: string) => void;
  loading: boolean;
  error: string;
  selected: TimingSelection | null;
  select: (selection: TimingSelection) => void;
  showSignals: () => void;
  refresh: () => void;
  contextDevice: string;
  stale: boolean;
  runSimulation: () => void;
  busy: boolean;
}) {
  const pathsUnit = report?.unit || 'ns';
  const range = pathsUnit !== 'ns';
  return (
    <div className="timing-panel">
      <div className="timing-toolbar">
        <Clock3 size={15} />
        <strong>Timing</strong>
        {paths.length > 0 && (
          <select
            aria-label="Timing report"
            value={source}
            onChange={(event) => setSource(event.target.value)}
          >
            {!source && <option value="">Choose a report</option>}
            {paths.map((path) => (
              <option key={path} value={path}>
                {path}
              </option>
            ))}
          </select>
        )}
        <div className="spacer" />
        <button
          className="button subtle timing-show-signals"
          disabled={busy}
          onClick={runSimulation}
        >
          <Play size={13} />
          Run Timing Simulation
        </button>
        {selected && (
          <button className="button subtle timing-show-signals" onClick={showSignals}>
            Show signals <ArrowRight size={13} />
          </button>
        )}
        <button
          className="icon-button"
          aria-label="Reload timing report"
          disabled={loading || !source}
          onClick={refresh}
        >
          <RefreshCw size={14} className={loading ? 'timing-loading' : ''} />
        </button>
      </div>
      <div className="timing-scroll">
        {error ? (
          <div className="timing-empty" role="alert">
            <Clock3 size={26} />
            <h3>Could not read timing report</h3>
            <p>{error}</p>
          </div>
        ) : !report ? (
          <div className="timing-empty">
            <Clock3 size={28} />
            <h3>{loading ? 'Reading timing…' : 'Inspect your design’s timing.'}</h3>
            <p>Open a fitter report, or build a design with timing reports enabled.</p>
            <p className="muted">
              Enable <code>timing_report = on</code> in the <code>atmel</code> or{' '}
              <code>xilinx</code> fitter properties.
            </p>
          </div>
        ) : (
          <>
            <div className="timing-summary">
              <div>
                <span>DEVICE</span>
                <strong>{report.device || contextDevice || 'Not recorded'}</strong>
              </div>
              <div>
                <span>SPEED GRADE</span>
                <strong>{report.grade || 'Not recorded'}</strong>
              </div>
              <div>
                <span>REPORT</span>
                <strong>
                  <FileText size={12} />
                  {report.path.split('/').pop()}
                </strong>
              </div>
            </div>
            {stale && (
              <p className="timing-status">
                Source edits or a newer build are pending. These results belong to the previous fit.
              </p>
            )}
            {report.conditions.length > 0 && (
              <div className="timing-conditions">
                {report.conditions.map((line, i) => (
                  <p key={i}>{line}</p>
                ))}
              </div>
            )}
            {report.format === 'mach' && (
              <p className="timing-status">
                Structural {pathsUnit} · no time or clock-frequency values are supplied by this
                report.
              </p>
            )}
            {report.format !== 'unknown' && (
              <>
                <TimingTable
                  title={range ? 'Structural delays' : 'Propagation delays'}
                  columns={
                    range
                      ? [
                          'Kind',
                          'Reported signal',
                          `Minimum (${pathsUnit})`,
                          `Maximum (${pathsUnit})`,
                        ]
                      : ['Kind', 'From', 'To', 'Pin', 'Delay (ns)']
                  }
                  rows={report.paths.map((path) => ({
                    id: path.id,
                    signals: path.signals,
                    pins: path.pin ? [path.pin] : [],
                    cells: range
                      ? [path.kind, path.to, path.minimum, path.delay]
                      : [path.kind, path.from, path.to, path.pin, path.delay],
                  }))}
                  selected={selected?.id || ''}
                  select={select}
                />
                {!range && (
                  <>
                    <TimingTable
                      title="Setup and hold requirements"
                      columns={[
                        'Register',
                        'Location',
                        'Clock',
                        'Clock kind',
                        'Data',
                        'Setup (ns)',
                        'Hold (ns)',
                        ...(report.format === 'xc9500xl' ? ['CE setup (ns)', 'CE hold (ns)'] : []),
                      ]}
                      rows={report.registers.map((row) => ({
                        id: row.id,
                        signals: [row.name, row.clock, row.data].filter((name) => name !== '-'),
                        pins: [],
                        cells: [
                          row.name,
                          row.location,
                          row.clock,
                          row.kind,
                          row.data,
                          row.setup,
                          row.hold,
                          ...(report.format === 'xc9500xl' ? [row.ceSetup, row.ceHold] : []),
                        ],
                      }))}
                      selected={selected?.id || ''}
                      select={select}
                    />
                    <TimingTable
                      title="Clock limits"
                      columns={[
                        'Clock',
                        'Kind',
                        ...(report.format === 'xc9500xl' ? ['From', 'To'] : []),
                        'Register path (ns)',
                        'Minimum period (ns)',
                        'Maximum frequency (MHz)',
                      ]}
                      rows={report.clocks.map((row) => ({
                        id: row.id,
                        signals: [row.name, row.from, row.to].filter(Boolean),
                        pins: [],
                        cells: [
                          row.name,
                          row.kind,
                          ...(report.format === 'xc9500xl' ? [row.from, row.to] : []),
                          row.path,
                          row.period,
                          row.frequency,
                        ],
                      }))}
                      selected={selected?.id || ''}
                      select={select}
                    />
                  </>
                )}
              </>
            )}
            {report.notes.length > 0 && (
              <details
                className="timing-notes"
                open={report.format === 'unknown' || !report.paths.length}
              >
                <summary>
                  Model notes and unavailable data <span>{report.notes.length}</span>
                </summary>
                {report.notes.map((line, index) => (
                  <p key={index}>{line}</p>
                ))}
              </details>
            )}
          </>
        )}
      </div>
    </div>
  );
}
