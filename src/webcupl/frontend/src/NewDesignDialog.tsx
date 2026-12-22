// SPDX-License-Identifier: BSD-2-Clause
// File > New Project: the desktop IDE's wizard. `cupl --new-design` numbers
// the pins and writes the files, so both make the same design.
import { useEffect, useId, useMemo, useRef, useState } from 'react';
import { ArrowRight, FolderPlus, LoaderCircle, X } from 'lucide-react';
import {
  defaultCounts,
  defaultDevice,
  designLanguages,
  designSpec,
  headerDefaults,
  headerFields,
  headerLabels,
  isRtlLanguage,
  languageOf,
  numberRows,
  pinKindLabels,
  pinKinds,
  rtlProblem,
  rtlProject,
  specPinNumbers,
  syncPinRows,
  type DesignHeader,
  type DesignLanguage,
  type PinCounts,
  type PinRow,
} from './new_design';
import type { DeviceSummary, ToolRunner } from './workspace';
import './project-dialogs.css';

export interface NewDesignFile {
  path: string;
  text: string;
}

export default function NewDesignDialog({
  mode,
  tools,
  designer,
  onCreate,
  onClose,
}: {
  // project: the files become a new project; file: they join this one
  mode: 'project' | 'file';
  tools: ToolRunner;
  designer?: string;
  onCreate(name: string, files: NewDesignFile[], source: string): Promise<void>;
  onClose(): void;
}) {
  const dialog = useRef<HTMLDialogElement>(null);
  const id = useId();
  const [header, setHeader] = useState<DesignHeader>(() => headerDefaults(designer));
  const [language, setLanguage] = useState<DesignLanguage>('cupl');
  const [device, setDevice] = useState(defaultDevice);
  const [file, setFile] = useState('');
  const [fileEdited, setFileEdited] = useState(false);
  const [counts, setCounts] = useState<PinCounts>(defaultCounts);
  const [rows, setRows] = useState<PinRow[]>(() => syncPinRows([], defaultCounts));
  const [devices, setDevices] = useState<DeviceSummary[]>([]);
  const [preview, setPreview] = useState({ source: '', pins: '', notes: '' });
  const [error, setError] = useState('');
  const [busy, setBusy] = useState(false);
  const rtl = isRtlLanguage(language);
  const suffix = languageOf(language).suffix;
  const path = fileEdited ? file : `${header.name.trim() || 'NewDesign'}.${suffix}`;

  useEffect(() => {
    const element = dialog.current!;
    element.showModal();
    let live = true;
    tools
      .devices()
      .then((list) => live && setDevices(list))
      .catch(() => {
        /* The device field still takes any name. */
      });
    return () => {
      live = false;
      element.close();
    };
  }, []);

  // The spec as the generator gets it; the empty fields take the defaults.
  const spec = useMemo(() => {
    const defaults = headerDefaults(designer);
    const filled = Object.fromEntries(
      headerFields.map((field) => [field, header[field].trim() || defaults[field]]),
    ) as DesignHeader;
    try {
      return {
        text: designSpec({
          header: filled,
          device: device.trim() || defaultDevice,
          language,
          rows,
        }),
        problem: '',
      };
    } catch (problem) {
      return { text: '', problem: problem instanceof Error ? problem.message : String(problem) };
    }
  }, [header, device, language, rows, designer]);

  useEffect(() => {
    if (!spec.text) {
      setPreview({ source: '', pins: '', notes: spec.problem });
      return;
    }
    let live = true;
    const timer = setTimeout(() => {
      const input = spec.text;
      tools
        .generate([
          { kind: 'design', input, print: 'spec' },
          { kind: 'design', input, print: 'source' },
          ...(rtl ? [{ kind: 'design' as const, input, print: 'pins' as const }] : []),
        ])
        .then(([numbered, source, pins]) => {
          if (!live) return;
          if (numbered.status === 0)
            setRows((current) => numberRows(current, specPinNumbers(numbered.output)));
          setPreview({
            source: source.status === 0 ? source.output : '',
            pins: pins?.status === 0 ? pins.output : '',
            notes: [...new Set([numbered.errors, source.errors].map((text) => text.trim()))]
              .filter(Boolean)
              .join('\n'),
          });
        })
        .catch((problem) => live && setPreview({ source: '', pins: '', notes: String(problem) }));
    }, 120);
    return () => {
      live = false;
      clearTimeout(timer);
    };
  }, [spec.text, rtl]);

  function changeCount(kind: keyof PinCounts, value: string) {
    const next = { ...counts, [kind]: Math.max(0, Math.min(64, Number(value) || 0)) };
    setCounts(next);
    setRows((current) => syncPinRows(current, next));
  }
  function changeRow(index: number, change: Partial<PinRow>) {
    setRows((current) => current.map((row, i) => (i === index ? { ...row, ...change } : row)));
  }
  function changeLanguage(next: DesignLanguage) {
    setLanguage(next);
    // A path chosen for another language keeps its folder and name.
    if (fileEdited && file.trim()) {
      const ok =
        new RegExp(`\\.${languageOf(next).suffix}$`, 'i').test(file) ||
        (next === 'verilog' && /\.sv$/i.test(file)) ||
        (next === 'vhdl' && /\.vhdl$/i.test(file));
      if (!ok) setFile(file.replace(/\.[^./]*$/, '') + '.' + languageOf(next).suffix);
    }
  }

  async function submit(event: React.FormEvent) {
    event.preventDefault();
    if (busy) return;
    setError('');
    if (spec.problem) return setError(spec.problem);
    let target = path.trim().replace(/^\/+/, '');
    const name = languageOf(language).name;
    if (!target || target.endsWith('/'))
      return setError(`Enter a file name for the ${name} design.`);
    // The compiler picks the language by the suffix of the source.
    const suffixOk =
      language === 'cupl' ||
      (language === 'verilog' && /\.(v|sv)$/i.test(target)) ||
      (language === 'vhdl' && /\.(vhd|vhdl)$/i.test(target)) ||
      new RegExp(`\\.${suffix}$`, 'i').test(target);
    if (!suffixOk) target += '.' + suffix;
    const slash = target.lastIndexOf('/');
    const folder = slash < 0 ? '' : target.slice(0, slash + 1);
    const primary = target.slice(slash + 1);
    const stem = primary.replace(/\.[^.]*$/, '');
    if (!stem || /[;\r\n]/.test(stem)) return setError('Choose another file name.');
    setBusy(true);
    try {
      const input = spec.text;
      const [unnumbered, module] = await tools.generate([
        { kind: 'design', input, print: 'unnumbered' },
        ...(rtl ? [{ kind: 'design' as const, input, print: 'module' as const }] : []),
      ]);
      const missing = unnumbered.output.split('\n').filter(Boolean);
      if (unnumbered.status !== 0) throw new Error(unnumbered.errors || 'The generator failed');
      if (missing.length)
        throw new Error(
          `${name} designs need a package pin number for every pin. Enter a number for: ${missing.join(', ')}`,
        );
      const [written] = await tools.generate([
        { kind: 'design', input: input + `file=${stem}\n`, write: true },
      ]);
      if (written.status !== 0) throw new Error(written.errors || 'The generator failed');
      const files = written.files.map((f) => ({ path: folder + f.path, text: f.text }));
      // The suffix the user chose (.sv, .vhdl) names the source.
      const generated = files.find((f) => !/\.pins$/i.test(f.path));
      if (generated) generated.path = folder + primary;
      if (rtl) {
        const top = module.output.trim();
        const device_ = device.trim() || defaultDevice;
        const problem = rtlProblem(primary, top, device_);
        if (problem) throw new Error(problem);
        files.push({
          path: folder + stem + '.rtl.json',
          text: rtlProject(primary, top, device_),
        });
      }
      await onCreate(header.name.trim() || 'NewDesign', files, folder + primary);
    } catch (problem) {
      setError(problem instanceof Error ? problem.message : String(problem));
    } finally {
      setBusy(false);
    }
  }

  const selected = devices.find((d) => d.name === device.trim().toLowerCase());
  return (
    <dialog
      className="project-dialog new-design-dialog"
      ref={dialog}
      aria-labelledby={`${id}-title`}
      onCancel={(event) => {
        event.preventDefault();
        if (!busy) onClose();
      }}
      onKeyDown={(event) => event.stopPropagation()}
    >
      <form onSubmit={(event) => void submit(event)}>
        <div className="project-dialog-heading">
          <span className="project-dialog-icon">
            <FolderPlus size={22} strokeWidth={1.6} />
          </span>
          <button
            type="button"
            className="project-dialog-close"
            aria-label="Close dialog"
            disabled={busy}
            onClick={onClose}
          >
            <X size={17} />
          </button>
        </div>
        <p className="project-dialog-eyebrow">
          {mode === 'project' ? 'NEW PROJECT' : 'NEW DESIGN'}
        </p>
        <h2 id={`${id}-title`}>{mode === 'project' ? 'New project' : 'New design'}</h2>
        <div className="new-design-layout">
          <div className="new-design-settings">
            <fieldset>
              <legend>Design header, language and device</legend>
              <div className="new-design-grid">
                {headerFields.map((field) => (
                  <label key={field}>
                    {headerLabels[field]}
                    <input
                      aria-label={headerLabels[field]}
                      value={header[field]}
                      disabled={busy}
                      autoComplete="off"
                      spellCheck={false}
                      onChange={(event) => setHeader({ ...header, [field]: event.target.value })}
                    />
                  </label>
                ))}
                <label>
                  Language
                  <select
                    aria-label="Language"
                    value={language}
                    disabled={busy}
                    onChange={(event) => changeLanguage(event.target.value as DesignLanguage)}
                  >
                    {designLanguages.map((l) => (
                      <option key={l.id} value={l.id}>
                        {l.name}
                      </option>
                    ))}
                  </select>
                </label>
                <label>
                  Device
                  <input
                    aria-label="Device"
                    value={device}
                    list={`${id}-devices`}
                    disabled={busy}
                    autoComplete="off"
                    spellCheck={false}
                    onChange={(event) => setDevice(event.target.value)}
                  />
                  <datalist id={`${id}-devices`}>
                    {devices.map((d) => (
                      <option key={d.name} value={d.name}>
                        {`${d.pins} pins · ${d.package}`}
                      </option>
                    ))}
                  </datalist>
                </label>
                <label className="new-design-wide">
                  File
                  <input
                    aria-label="File"
                    value={path}
                    disabled={busy}
                    autoComplete="off"
                    spellCheck={false}
                    onChange={(event) => {
                      setFile(event.target.value);
                      setFileEdited(true);
                    }}
                  />
                </label>
              </div>
              <p className="project-dialog-hint">
                {selected
                  ? `${selected.name}: ${selected.pins} pins, ${selected.package}, ${selected.terms} product terms.`
                  : devices.length
                    ? 'This device is not in the device library: the pins get no default numbers.'
                    : ''}
                {rtl
                  ? ' Verilog and VHDL designs also get pin constraints (.pins) and project settings (.rtl.json).'
                  : ''}
              </p>
            </fieldset>
            <fieldset>
              <legend>Input pins, output pins and pinnodes</legend>
              <div className="new-design-counts">
                {pinKinds.map((kind) => (
                  <label key={kind}>
                    {kind === 'pinnode' ? 'Pinnodes' : `${pinKindLabels[kind]} pins`}
                    <input
                      aria-label={kind === 'pinnode' ? 'Pinnodes' : `${pinKindLabels[kind]} pins`}
                      type="number"
                      min={0}
                      max={64}
                      value={counts[kind]}
                      disabled={busy}
                      onChange={(event) => changeCount(kind, event.target.value)}
                    />
                  </label>
                ))}
              </div>
              <div className="new-design-table-frame">
                <table className="new-design-table" aria-label="Pins">
                  <thead>
                    <tr>
                      <th>Type</th>
                      <th>Pin/Node #</th>
                      <th>Signal Name</th>
                      <th>Active Low (!)</th>
                      <th>Description</th>
                    </tr>
                  </thead>
                  <tbody>
                    {rows.map((row, index) => {
                      const label = `${pinKindLabels[row.kind]} ${
                        rows.slice(0, index + 1).filter((r) => r.kind === row.kind).length
                      }`;
                      return (
                        <tr key={index}>
                          <td>{pinKindLabels[row.kind]}</td>
                          <td>
                            <input
                              aria-label={`${label} number`}
                              value={row.number}
                              disabled={busy}
                              onChange={(event) =>
                                changeRow(index, { number: event.target.value, edited: true })
                              }
                            />
                          </td>
                          <td>
                            <input
                              aria-label={`${label} name`}
                              value={row.name}
                              disabled={busy}
                              spellCheck={false}
                              onChange={(event) => changeRow(index, { name: event.target.value })}
                            />
                          </td>
                          <td>
                            <input
                              type="checkbox"
                              aria-label={`${label} active low`}
                              checked={row.activeLow}
                              disabled={busy}
                              onChange={(event) =>
                                changeRow(index, { activeLow: event.target.checked })
                              }
                            />
                          </td>
                          <td>
                            <input
                              aria-label={`${label} description`}
                              value={row.comment}
                              disabled={busy}
                              onChange={(event) =>
                                changeRow(index, { comment: event.target.value })
                              }
                            />
                          </td>
                        </tr>
                      );
                    })}
                  </tbody>
                </table>
              </div>
            </fieldset>
          </div>
          <div className="new-design-preview">
            <label htmlFor={`${id}-preview`}>
              {`Generated ${languageOf(language).name} Template Preview (.${suffix}):`}
            </label>
            <textarea
              id={`${id}-preview`}
              aria-label="Source preview"
              readOnly
              value={preview.source}
              spellCheck={false}
            />
            {rtl && (
              <>
                <label htmlFor={`${id}-pins`}>Pin constraints (.pins):</label>
                <textarea
                  id={`${id}-pins`}
                  aria-label="Pin constraints preview"
                  className="new-design-pins"
                  readOnly
                  value={preview.pins}
                  spellCheck={false}
                />
              </>
            )}
            {preview.notes && <p className="project-dialog-hint">{preview.notes}</p>}
          </div>
        </div>
        {error && (
          <p className="project-dialog-error" role="alert">
            {error}
          </p>
        )}
        <div className="project-dialog-actions">
          <button type="button" className="project-dialog-cancel" disabled={busy} onClick={onClose}>
            Cancel
          </button>
          <button type="submit" className="project-dialog-submit" disabled={busy}>
            {busy ? <LoaderCircle size={15} className="spin" /> : <ArrowRight size={15} />}
            {mode === 'project' ? 'Create project' : 'Create design'}
          </button>
        </div>
      </form>
    </dialog>
  );
}
