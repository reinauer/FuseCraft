// SPDX-License-Identifier: BSD-2-Clause
// File > New Simulation: the desktop IDE's .si wizard. `cupl --new-simulation`
// reads the design and writes the template, as the IDE's wizard does.
import { useEffect, useId, useRef, useState } from 'react';
import { Activity, ArrowRight, LoaderCircle, X } from 'lucide-react';
import {
  looksLikeClock,
  parseSimulationSpec,
  signalRoles,
  simulationInput,
  simulationSpec,
  type SignalRole,
  type SimulationSpec,
} from './new_design';
import type { ProjectStorage, ToolRunner } from './workspace';
import './project-dialogs.css';

interface Row {
  include: boolean;
  name: string; // the simulation identifier
  label: string; // the RTL port name shown for it, if any
  text: string; // what the Signal cell shows
  pin: string;
  activeLow: boolean;
  role: SignalRole;
}

// The port names of a synthesized design, by simulation identifier, when
// the synthesis was for the device the settings name.
async function rtlLabels(files: ProjectStorage, source: string): Promise<Map<string, string>> {
  const labels = new Map<string, string>();
  const stem = source.replace(/\.[^./]*$/, '');
  try {
    const map = JSON.parse((await files.read(stem + '.rtlmap')).text);
    const settings = JSON.parse((await files.read(stem + '.rtl.json')).text);
    if (String(map.device).toLowerCase() !== String(settings.device).toLowerCase()) return labels;
    for (const entry of map.signals ?? []) {
      if (
        typeof entry?.symbol === 'string' &&
        typeof entry?.name === 'string' &&
        entry.symbol &&
        entry.name
      )
        labels.set(entry.symbol.toLowerCase(), entry.name);
    }
  } catch {
    /* Without a mapping the identifiers are the names. */
  }
  return labels;
}

export default function NewSimulationDialog({
  source,
  files,
  tools,
  onCreated,
  onClose,
}: {
  source: string;
  files: ProjectStorage;
  tools: ToolRunner;
  onCreated(path: string): Promise<void>;
  onClose(): void;
}) {
  const dialog = useRef<HTMLDialogElement>(null);
  const id = useId();
  const [path, setPath] = useState(source.replace(/\.[^./]*$/, '') + '.si');
  const [vectors, setVectors] = useState(8);
  const [spec, setSpec] = useState<SimulationSpec | null>(null);
  const [rows, setRows] = useState<Row[]>([]);
  const [preview, setPreview] = useState('');
  const [error, setError] = useState('');
  const [busy, setBusy] = useState(true);

  useEffect(() => {
    const element = dialog.current!;
    element.showModal();
    let live = true;
    void (async () => {
      try {
        const input = simulationInput(source);
        const workspace = await files.describe();
        if (!workspace.files.some((file) => file.path === input.path))
          throw new Error(input.missing || `${input.path} is not in the project.`);
        const text = (await files.read(input.path)).text;
        const labels = /\.(v|sv|vhd|vhdl)$/i.test(source)
          ? await rtlLabels(files, source)
          : new Map<string, string>();
        const [result] = await tools.generate([
          { kind: 'simulation', fromPld: true, input: text, print: 'spec' },
        ]);
        if (result.status !== 0) throw new Error(result.errors || 'The design could not be read');
        const parsed = parseSimulationSpec(result.output);
        if (!live) return;
        setSpec(parsed);
        setRows(
          parsed.signals.map((signal) => {
            const label = labels.get(signal.name.toLowerCase()) || signal.name;
            return {
              include: signal.include,
              name: signal.name,
              label,
              text: label,
              pin: signal.pin,
              activeLow: signal.activeLow,
              // The wizard guesses clocks by the name it shows.
              role:
                signal.role === 'output'
                  ? 'output'
                  : label !== signal.name
                    ? looksLikeClock(label, signal.pin)
                      ? 'clock'
                      : 'input'
                    : signal.role,
            };
          }),
        );
      } catch (problem) {
        if (live) setError(problem instanceof Error ? problem.message : String(problem));
      } finally {
        if (live) setBusy(false);
      }
    })();
    return () => {
      live = false;
      element.close();
    };
  }, []);

  // Each change of the table writes the template anew, over edits of the
  // preview, as the desktop wizard does.
  useEffect(() => {
    if (!spec) return;
    let live = true;
    const timer = setTimeout(() => {
      const input = simulationSpec(
        {
          header: spec.header,
          signals: rows.map((row) => ({
            include: row.include,
            // A label leaves the saved identifier unchanged; an edited name
            // replaces it.
            name: row.text.trim() === row.label ? row.name : row.text.trim(),
            pin: row.pin,
            activeLow: row.activeLow,
            role: row.role,
          })),
        },
        vectors,
      );
      tools
        .generate([{ kind: 'simulation', input }])
        .then(([result]) => {
          if (!live) return;
          if (result.status === 0) setPreview(result.output);
          else setError(result.errors);
        })
        .catch((problem) => live && setError(String(problem)));
    }, 120);
    return () => {
      live = false;
      clearTimeout(timer);
    };
  }, [spec, rows, vectors]);

  function change(index: number, update: Partial<Row>) {
    setRows((current) => current.map((row, i) => (i === index ? { ...row, ...update } : row)));
  }

  async function submit(event: React.FormEvent) {
    event.preventDefault();
    if (busy || !spec) return;
    const target = path.trim().replace(/^\/+/, '');
    if (!target || target.endsWith('/')) return setError('Enter a name for the .si file.');
    setBusy(true);
    setError('');
    try {
      const workspace = await files.describe();
      if (workspace.files.some((file) => file.path === target))
        throw new Error(`${target} already exists. Choose another name.`);
      await files.create(target, preview);
      await onCreated(target);
    } catch (problem) {
      setError(problem instanceof Error ? problem.message : String(problem));
    } finally {
      setBusy(false);
    }
  }

  return (
    <dialog
      className="project-dialog new-design-dialog new-simulation-dialog"
      ref={dialog}
      aria-labelledby={`${id}-title`}
      onCancel={(event) => {
        event.preventDefault();
        onClose();
      }}
      onKeyDown={(event) => event.stopPropagation()}
    >
      <form onSubmit={(event) => void submit(event)}>
        <div className="project-dialog-heading">
          <span className="project-dialog-icon">
            <Activity size={22} strokeWidth={1.6} />
          </span>
          <button
            type="button"
            className="project-dialog-close"
            aria-label="Close dialog"
            onClick={onClose}
          >
            <X size={17} />
          </button>
        </div>
        <p className="project-dialog-eyebrow">NEW SIMULATION</p>
        <h2 id={`${id}-title`}>New simulation file (.si)</h2>
        <p className="project-dialog-description">{`Vectors for ${source}`}</p>
        <div className="new-simulation-top">
          <label className="new-design-wide">
            Save .SI As
            <input
              aria-label="Save .SI As"
              value={path}
              disabled={busy}
              autoComplete="off"
              spellCheck={false}
              onChange={(event) => setPath(event.target.value)}
            />
          </label>
          <label>
            Initial Vectors
            <input
              aria-label="Initial Vectors"
              type="number"
              min={1}
              max={256}
              value={vectors}
              disabled={busy}
              onChange={(event) =>
                setVectors(Math.max(1, Math.min(256, Math.floor(Number(event.target.value)) || 1)))
              }
            />
          </label>
        </div>
        <div className="new-design-layout">
          <div className="new-design-table-frame">
            <table className="new-design-table" aria-label="Signals">
              <thead>
                <tr>
                  <th>Include</th>
                  <th>Signal</th>
                  <th>Pin</th>
                  <th>Active Low (!)</th>
                  <th>Role</th>
                </tr>
              </thead>
              <tbody>
                {rows.map((row, index) => (
                  <tr key={index}>
                    <td>
                      <input
                        type="checkbox"
                        aria-label={`Include ${row.label}`}
                        checked={row.include}
                        disabled={busy}
                        onChange={(event) => change(index, { include: event.target.checked })}
                      />
                    </td>
                    <td>
                      <input
                        aria-label={`Signal ${index + 1}`}
                        title={
                          row.label !== row.name ? `Simulation identifier: ${row.name}` : undefined
                        }
                        value={row.text}
                        disabled={busy}
                        spellCheck={false}
                        onChange={(event) => change(index, { text: event.target.value })}
                      />
                    </td>
                    <td>{row.pin}</td>
                    <td>
                      <input
                        type="checkbox"
                        aria-label={`${row.label} active low`}
                        checked={row.activeLow}
                        disabled={busy}
                        onChange={(event) => change(index, { activeLow: event.target.checked })}
                      />
                    </td>
                    <td>
                      <select
                        aria-label={`${row.label} role`}
                        value={row.role}
                        disabled={busy}
                        onChange={(event) =>
                          change(index, { role: event.target.value as SignalRole })
                        }
                      >
                        {signalRoles.map((role) => (
                          <option key={role.id} value={role.id}>
                            {role.label}
                          </option>
                        ))}
                      </select>
                    </td>
                  </tr>
                ))}
              </tbody>
            </table>
          </div>
          <div className="new-design-preview">
            <label htmlFor={`${id}-preview`}>Preview:</label>
            <textarea
              id={`${id}-preview`}
              aria-label="Simulation preview"
              value={preview}
              spellCheck={false}
              onChange={(event) => setPreview(event.target.value)}
            />
          </div>
        </div>
        {error && (
          <p className="project-dialog-error" role="alert">
            {error}
          </p>
        )}
        <div className="project-dialog-actions">
          <button type="button" className="project-dialog-cancel" onClick={onClose}>
            Cancel
          </button>
          <button
            type="submit"
            className="project-dialog-submit"
            disabled={busy || !spec || !preview}
          >
            {busy ? <LoaderCircle size={15} className="spin" /> : <ArrowRight size={15} />}
            Create simulation
          </button>
        </div>
      </form>
    </dialog>
  );
}
