// SPDX-License-Identifier: BSD-2-Clause
import { useEffect, useRef, useState } from 'react';
import { X } from 'lucide-react';
import {
  designStem,
  isVhdl,
  normalizeVerilogProject,
  projectConfigPath,
} from '../../wasm/verilog_project.mjs';
import type { ProjectStorage } from './workspace';
import './project-dialogs.css';

export default function VerilogDialog({
  source,
  files,
  onClose,
  onSaved,
}: {
  source: string;
  files: ProjectStorage;
  onClose(): void;
  onSaved(): Promise<void>;
}) {
  const dialog = useRef<HTMLDialogElement>(null);
  const primary = source.split('/').pop()!;
  const vhdl = isVhdl(source);
  const language = vhdl ? 'VHDL' : 'Verilog';
  const [top, setTop] = useState(designStem(primary));
  const [device, setDevice] = useState('g22v10');
  const [sources, setSources] = useState(primary);
  const [pinFile, setPinFile] = useState(designStem(primary) + '.pins');
  const [includes, setIncludes] = useState('');
  const [defines, setDefines] = useState('');
  const [architecture, setArchitecture] = useState('');
  const [standard, setStandard] = useState<'93' | '08'>('08');
  const [workLibrary, setWorkLibrary] = useState('work');
  const [libraries, setLibraries] = useState('');
  const [revision, setRevision] = useState<string>();
  const [error, setError] = useState('');
  const [busy, setBusy] = useState(true);
  useEffect(() => {
    const element = dialog.current!;
    element.showModal();
    let live = true;
    void (async () => {
      try {
        const workspace = await files.describe();
        if (!workspace.files.some((file) => file.path === projectConfigPath(source))) return;
        const saved = await files.read(projectConfigPath(source));
        const value = normalizeVerilogProject(JSON.parse(saved.text), primary);
        if (!live) return;
        setTop(value.top);
        setDevice(value.device);
        setSources(value.sources.join('\n'));
        setPinFile(value.pinFile);
        setIncludes((value.includeDirectories ?? []).join('\n'));
        setDefines(
          Object.entries((vhdl ? value.generics : value.defines) ?? {})
            .map(([name, value]) => `${name}=${value}`)
            .join('\n'),
        );
        setArchitecture(value.architecture ?? '');
        setStandard(value.vhdlStandard ?? '08');
        setWorkLibrary(value.workLibrary ?? 'work');
        setLibraries(
          (value.librarySources ?? []).map(({ library, path }) => `${library}=${path}`).join('\n'),
        );
        setRevision(saved.revision);
      } catch (error) {
        if (live) setError(String(error));
      } finally {
        if (live) setBusy(false);
      }
    })();
    return () => {
      live = false;
      element.close();
    };
  }, []);
  const lines = (text: string) =>
    text
      .split('\n')
      .map((line) => line.trim())
      .filter(Boolean);
  async function submit(event: React.FormEvent) {
    event.preventDefault();
    setError('');
    setBusy(true);
    try {
      const definitions: Record<string, string> = Object.create(null);
      for (const line of lines(defines)) {
        const separator = line.indexOf('=');
        if (vhdl && separator < 0) throw new Error('Enter each generic as NAME=value');
        const name = (separator < 0 ? line : line.slice(0, separator)).trim();
        if (Object.hasOwn(definitions, name)) throw new Error(`Duplicate definition: ${name}`);
        definitions[name] = separator < 0 ? '1' : line.slice(separator + 1);
      }
      const value = normalizeVerilogProject(
        {
          top,
          device,
          sources: lines(sources),
          pinFile,
          ...(vhdl
            ? {
                architecture,
                vhdlStandard: standard,
                workLibrary,
                generics: definitions,
                librarySources: lines(libraries).map((line) => {
                  const separator = line.indexOf('=');
                  if (separator < 0) throw new Error('Enter each dependency as LIBRARY=source.vhd');
                  return {
                    library: line.slice(0, separator).trim(),
                    path: line.slice(separator + 1).trim(),
                  };
                }),
              }
            : { includeDirectories: lines(includes), defines: definitions }),
        },
        primary,
      );
      const text = JSON.stringify(value, null, 2) + '\n';
      if (revision) await files.write(projectConfigPath(source), text, revision);
      else await files.create(projectConfigPath(source), text);
      await onSaved();
      onClose();
    } catch (error) {
      setError(error instanceof Error ? error.message : String(error));
    } finally {
      setBusy(false);
    }
  }
  return (
    <dialog
      ref={dialog}
      className="project-dialog verilog-dialog"
      aria-label={`${language} project settings`}
      onCancel={(event) => {
        event.preventDefault();
        if (!busy) onClose();
      }}
      onKeyDown={(event) => event.stopPropagation()}
    >
      <form onSubmit={(event) => void submit(event)}>
        <div className="project-dialog-heading">
          <span className="project-dialog-eyebrow">{language.toUpperCase()} PROJECT</span>
          <button
            type="button"
            className="project-dialog-close"
            aria-label="Close settings"
            disabled={busy}
            onClick={onClose}
          >
            <X size={17} />
          </button>
        </div>
        <h2>From logic to pins.</h2>
        <p className="project-dialog-description">
          Settings for {primary}. File paths are relative to its folder. Pin assignments use signal
          : pin, including bus bits such as count[0] : 23.
        </p>
        <label>
          {vhdl ? 'Top entity' : 'Top module'}
          <input value={top} onChange={(e) => setTop(e.target.value)} required disabled={busy} />
        </label>
        {vhdl && (
          <div className="rtl-settings-row">
            <label>
              Architecture · optional
              <input
                value={architecture}
                onChange={(event) => setArchitecture(event.target.value)}
                disabled={busy}
                placeholder="Use the entity's default"
              />
            </label>
            <label>
              VHDL standard
              <select
                aria-label="VHDL standard"
                value={standard}
                onChange={(event) => setStandard(event.target.value as '93' | '08')}
                disabled={busy}
              >
                <option value="08">VHDL-2008</option>
                <option value="93">VHDL-1993</option>
              </select>
            </label>
          </div>
        )}
        <label>
          Device
          <input
            value={device}
            onChange={(e) => setDevice(e.target.value)}
            required
            disabled={busy}
          />
        </label>
        <label>
          Pin assignments file
          <input
            value={pinFile}
            onChange={(e) => setPinFile(e.target.value)}
            required
            disabled={busy}
          />
        </label>
        <label>
          Source files · one per line
          <textarea
            value={sources}
            onChange={(e) => setSources(e.target.value)}
            required
            disabled={busy}
            rows={3}
          />
        </label>
        {vhdl ? (
          <>
            <label>
              Work library
              <input
                value={workLibrary}
                onChange={(event) => setWorkLibrary(event.target.value)}
                required
                disabled={busy}
              />
            </label>
            <label>
              Library sources · one LIBRARY=path per line, in dependency order
              <textarea
                value={libraries}
                onChange={(event) => setLibraries(event.target.value)}
                disabled={busy}
                rows={3}
                placeholder="helpers=lib/constants.vhd"
              />
            </label>
          </>
        ) : (
          <label>
            Include directories · one per line
            <textarea
              value={includes}
              onChange={(e) => setIncludes(e.target.value)}
              disabled={busy}
              rows={2}
            />
          </label>
        )}
        <label>
          {vhdl ? 'Generics' : 'Definitions'} · one NAME=value per line
          <textarea
            value={defines}
            onChange={(e) => setDefines(e.target.value)}
            disabled={busy}
            rows={3}
          />
        </label>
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
            Save settings
          </button>
        </div>
      </form>
    </dialog>
  );
}
