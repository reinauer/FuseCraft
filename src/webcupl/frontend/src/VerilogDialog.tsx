// SPDX-License-Identifier: BSD-2-Clause
import { useEffect, useRef, useState } from 'react';
import { X } from 'lucide-react';
import { normalizeVerilogProject, projectConfigPath } from '../../wasm/verilog_project.mjs';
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
  const [top, setTop] = useState(primary.replace(/\.(v|sv)$/i, ''));
  const [device, setDevice] = useState('g22v10');
  const [sources, setSources] = useState(primary);
  const [pinFile, setPinFile] = useState(primary.replace(/\.(v|sv)$/i, '.pins'));
  const [includes, setIncludes] = useState('');
  const [defines, setDefines] = useState('');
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
        setIncludes(value.includeDirectories.join('\n'));
        setDefines(
          Object.entries(value.defines)
            .map(([name, value]) => `${name}=${value}`)
            .join('\n'),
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
          includeDirectories: lines(includes),
          defines: definitions,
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
      aria-label="Verilog project settings"
      onCancel={(event) => {
        event.preventDefault();
        if (!busy) onClose();
      }}
      onKeyDown={(event) => event.stopPropagation()}
    >
      <form onSubmit={(event) => void submit(event)}>
        <div className="project-dialog-heading">
          <span className="project-dialog-eyebrow">VERILOG PROJECT</span>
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
          Top module
          <input value={top} onChange={(e) => setTop(e.target.value)} required disabled={busy} />
        </label>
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
        <label>
          Include directories · one per line
          <textarea
            value={includes}
            onChange={(e) => setIncludes(e.target.value)}
            disabled={busy}
            rows={2}
          />
        </label>
        <label>
          Definitions · one NAME=value per line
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
