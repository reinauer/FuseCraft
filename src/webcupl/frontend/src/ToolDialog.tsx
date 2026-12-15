// SPDX-License-Identifier: BSD-2-Clause
import { useEffect, useRef, useState } from 'react';
import { Clock3, Cpu, Equal, Hammer, Play, X } from 'lucide-react';
import type { ProjectFile } from './workspace';
import {
  compilerArgs,
  defaultCompiler,
  type CompilerOptions,
  type ToolAction,
  type ToolOptions,
} from './tool_options';
import './tool-dialog.css';

export default function ToolDialog({
  files,
  selected,
  target,
  initialTab = 'compiler',
  compiler,
  onCompilerChange,
  onRun,
  onClose,
}: {
  files: ProjectFile[];
  selected: string;
  target: string;
  initialTab?: 'compiler' | 'timing';
  compiler: CompilerOptions;
  onCompilerChange(value: CompilerOptions): void;
  onRun(source: string, action: ToolAction, options: ToolOptions): void;
  onClose(): void;
}) {
  const jedFiles = files.filter((file) => /\.jed$/i.test(file.path));
  const [tab, setTab] = useState<'compiler' | 'jedec' | 'compare' | 'timing'>(initialTab);
  const pldFiles = files.filter((file) => /\.(pld|pds|abl|v|sv|vhd|vhdl)$/i.test(file.path));
  const [timingSource, setTimingSource] = useState(
    pldFiles.find((file) => file.path === target)?.path || pldFiles[0]?.path || '',
  );
  const [periodNs, setPeriodNs] = useState(100);
  const [source, setSource] = useState(
    jedFiles.find((file) => file.path === selected)?.path || jedFiles[0]?.path || '',
  );
  const [reference, setReference] = useState(jedFiles[1]?.path || jedFiles[0]?.path || '');
  const [device, setDevice] = useState('');
  const [sequential, setSequential] = useState(false);
  const [maxInputs, setMaxInputs] = useState(16);
  const [maxStates, setMaxStates] = useState(10000);
  const [maxTransitions, setMaxTransitions] = useState(1000000);
  const dialog = useRef<HTMLElement>(null);
  useEffect(() => {
    const previous = document.activeElement as HTMLElement;
    dialog.current?.querySelector<HTMLElement>('button')?.focus();
    return () => previous?.focus();
  }, []);
  function fileSelect(label: string, value: string, change: (value: string) => void) {
    return (
      <label className="tool-field">
        <span>{label}</span>
        <select value={value} onChange={(event) => change(event.target.value)} required>
          {!jedFiles.length && <option value="">Build or open a JEDEC file first</option>}
          {jedFiles.map((file) => (
            <option key={file.path}>{file.path}</option>
          ))}
        </select>
      </label>
    );
  }
  const boxes: [keyof Omit<CompilerOptions, 'minimization'>, string][] = [
    ['oneHot', 'One-hot state encoding'],
    ['bestPolarity', 'Optimize output polarity'],
    ['keepXor', 'Preserve XOR terms'],
    ['shareTerms', 'Share product terms'],
    ['noSharing', 'Disable product-term sharing'],
    ['secureDevice', 'Program security fuse'],
    ['edif', 'Export EDIF netlist'],
    ['pla', 'Export PLA equations'],
    ['fusePlot', 'Include fuse plot'],
  ];
  return (
    <div
      className="modal-backdrop"
      onMouseDown={(event) => {
        if (event.target === event.currentTarget) onClose();
      }}
    >
      <section
        ref={dialog}
        className="tool-dialog"
        role="dialog"
        aria-modal="true"
        aria-labelledby="tools-title"
        onKeyDown={(event) => {
          event.stopPropagation();
          if (event.key === 'Escape') onClose();
          if (event.key === 'Tab') {
            const items = Array.from(
              dialog.current!.querySelectorAll<HTMLElement>('button:not(:disabled), input, select'),
            );
            if (event.shiftKey && document.activeElement === items[0]) {
              event.preventDefault();
              items.at(-1)?.focus();
            } else if (!event.shiftKey && document.activeElement === items.at(-1)) {
              event.preventDefault();
              items[0]?.focus();
            }
          }
        }}
      >
        <header>
          <div>
            <span className="eyebrow">WORKSPACE TOOLS</span>
            <h2 id="tools-title">Build. Simulate. Verify.</h2>
          </div>
          <button className="icon-button" aria-label="Close tools" onClick={onClose}>
            <X size={18} />
          </button>
        </header>
        <nav aria-label="Tool selection">
          {(
            [
              ['compiler', Hammer, 'Compiler'],
              ['jedec', Cpu, 'JEDEC simulation'],
              ['timing', Clock3, 'Timing simulation'],
              ['compare', Equal, 'Equivalence'],
            ] as const
          ).map(([id, Icon, label]) => (
            <button
              key={id}
              className={tab === id ? 'selected' : ''}
              aria-pressed={tab === id}
              onClick={() => setTab(id)}
            >
              <Icon size={16} />
              {label}
            </button>
          ))}
        </nav>
        {tab === 'compiler' ? (
          <div className="tool-content">
            <p>
              Compiler options apply to Build and Simulate. JEDEC, simulation data, listings and
              equations are always generated.
            </p>
            <label className="tool-field">
              <span>Logic minimization</span>
              <select
                value={compiler.minimization}
                onChange={(event) =>
                  onCompilerChange({ ...compiler, minimization: Number(event.target.value) })
                }
              >
                {['None', 'Quick', 'Quine–McCluskey', 'Presto', 'Espresso'].map((name, index) => (
                  <option key={name} value={index}>
                    {name}
                  </option>
                ))}
              </select>
            </label>
            <div className="tool-checks">
              {boxes.map(([key, label]) => (
                <label key={key}>
                  <input
                    type="checkbox"
                    checked={compiler[key]}
                    onChange={(event) =>
                      onCompilerChange({
                        ...compiler,
                        [key]: event.target.checked,
                        ...(key === 'shareTerms' && event.target.checked
                          ? { noSharing: false }
                          : {}),
                        ...(key === 'noSharing' && event.target.checked
                          ? { shareTerms: false }
                          : {}),
                      })
                    }
                  />
                  <span>{label}</span>
                </label>
              ))}
            </div>
            <code className="tool-command">cupl {compilerArgs(compiler).join(' ')} design.pld</code>
            <footer>
              <button
                className="button subtle"
                onClick={() => onCompilerChange({ ...defaultCompiler })}
              >
                Restore defaults
              </button>
              <button className="button primary" onClick={onClose}>
                Done
              </button>
            </footer>
          </div>
        ) : (
          <form
            className="tool-content"
            onSubmit={(event) => {
              event.preventDefault();
              onRun(tab === 'timing' ? timingSource : source, tab, {
                vectorPeriodPs: tab === 'timing' ? Math.round(periodNs * 1000) : undefined,
                device,
                reference: tab === 'compare' ? reference : undefined,
                sequential,
                maxInputs,
                maxStates,
                maxTransitions,
              });
            }}
          >
            <p>
              {tab === 'timing'
                ? 'Rebuild an ATF150x, XC9500XL, XC9500 or ispMACH 4000 design with its fitted netlist and SDF, drive the companion .si vectors, and open a timestamped waveform recording.'
                : tab === 'jedec'
                  ? 'Simulate the programmed fuse map using its matching .si vector file. This does not rebuild the source.'
                  : 'Compare physical pin behavior, including output enables. A limit reached is inconclusive, never a successful proof.'}
            </p>
            {tab === 'timing' ? (
              <>
                <label className="tool-field">
                  <span>CUPL source</span>
                  <select
                    value={timingSource}
                    onChange={(event) => setTimingSource(event.target.value)}
                    required
                  >
                    {!pldFiles.length && (
                      <option value="">
                        Open a CUPL, ABEL-HDL, PALASM, Verilog or VHDL source first
                      </option>
                    )}
                    {pldFiles.map((file) => (
                      <option key={file.path}>{file.path}</option>
                    ))}
                  </select>
                </label>
                <label className="tool-field">
                  <span>Vector period (ns)</span>
                  <input
                    type="number"
                    min={0.004}
                    max={1000000000}
                    step={0.004}
                    required
                    value={periodNs}
                    onChange={(event) => setPeriodNs(event.target.valueAsNumber)}
                  />
                </label>
                <p className="muted">
                  C/K pulses switch at ¼ and ¾ of each period. SDF propagation delays are simulated;
                  modeled setup/hold violations appear under Problems and keep their waveform.
                  Output expectations are observed, not checked. P vectors load raw register state
                  without polarity inversion.
                </p>
              </>
            ) : (
              fileSelect(tab === 'compare' ? 'Left JEDEC file' : 'JEDEC file', source, setSource)
            )}
            {tab === 'compare' && fileSelect('Right JEDEC file', reference, setReference)}
            {tab === 'compare' && (
              <>
                <label className="tool-field">
                  <span>
                    Device override <small>optional</small>
                  </span>
                  <input
                    value={device}
                    onChange={(event) => setDevice(event.target.value)}
                    placeholder="Detect from JEDEC"
                    pattern="[A-Za-z0-9_]*"
                  />
                </label>
                <label className="tool-toggle">
                  <input
                    type="checkbox"
                    checked={sequential}
                    onChange={(event) => setSequential(event.target.checked)}
                  />
                  <span>
                    Sequential equivalence
                    <small>Explore reachable states from configured power-up</small>
                  </span>
                </label>
                <div className="tool-limits">
                  <label className="tool-field">
                    <span>Maximum inputs</span>
                    <input
                      type="number"
                      min={0}
                      max={20}
                      required
                      value={maxInputs}
                      onChange={(event) => setMaxInputs(event.target.valueAsNumber)}
                    />
                  </label>
                  {sequential && (
                    <>
                      <label className="tool-field">
                        <span>Maximum states</span>
                        <input
                          type="number"
                          min={1}
                          max={1000000}
                          required
                          value={maxStates}
                          onChange={(event) => setMaxStates(event.target.valueAsNumber)}
                        />
                      </label>
                      <label className="tool-field">
                        <span>Maximum transitions</span>
                        <input
                          type="number"
                          min={1}
                          max={1000000000}
                          required
                          value={maxTransitions}
                          onChange={(event) => setMaxTransitions(event.target.valueAsNumber)}
                        />
                      </label>
                    </>
                  )}
                </div>
              </>
            )}
            <footer>
              <span className="muted">
                Results appear in {tab === 'compare' ? 'Output' : 'Waveforms'}.
              </span>
              <button
                className="button primary"
                type="submit"
                disabled={
                  tab === 'timing' ? !timingSource : !source || (tab === 'compare' && !reference)
                }
              >
                <Play size={14} />
                {tab === 'timing'
                  ? 'Run Timing Simulation'
                  : tab === 'jedec'
                    ? 'Simulate JEDEC'
                    : 'Compare JEDEC files'}
              </button>
            </footer>
          </form>
        )}
      </section>
    </div>
  );
}
