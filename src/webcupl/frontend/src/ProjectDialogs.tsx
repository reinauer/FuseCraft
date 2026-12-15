// SPDX-License-Identifier: BSD-2-Clause
import { useEffect, useId, useRef, useState } from 'react';
import { ArrowRight, FilePlus2, FolderPlus, LoaderCircle, Pencil, X } from 'lucide-react';
import './project-dialogs.css';

export interface ProjectDialogProps {
  kind: 'project' | 'file' | 'rename';
  name?: string;
  onSubmit(name: string, language?: 'cupl' | 'verilog' | 'vhdl'): void | Promise<void>;
  onClose(): void;
  error?: string;
  busy?: boolean;
}

const labels = {
  project: {
    title: 'A new place for your ideas.',
    eyebrow: 'NEW PROJECT',
    label: 'Project name',
    placeholder: 'My logic project',
    description: 'Start a fresh workspace for your next logic design.',
    hint: 'Your project stays on this device.',
    submit: 'Create project',
    icon: FolderPlus,
  },
  file: {
    title: 'Give your next idea a file.',
    eyebrow: 'NEW SOURCE FILE',
    label: 'File name',
    placeholder: 'logic.pld',
    description: 'Add a design, simulation vectors, or a shared include.',
    hint: '.pld · .abl · .pds · .v · .sv · .vhd · .vhdl · .si · .pins · .json — folders such as logic/counter.pld work too.',
    submit: 'Create file',
    icon: FilePlus2,
  },
  rename: {
    title: 'A better name.',
    eyebrow: 'RENAME FILE',
    label: 'New file name',
    placeholder: 'logic.pld',
    description: 'Rename this source file or move it to another project folder.',
    hint: 'Update any includes or other references to the old name yourself.',
    submit: 'Rename file',
    icon: Pencil,
  },
};

export default function ProjectDialog({
  kind,
  name = '',
  onSubmit,
  onClose,
  error,
  busy = false,
}: ProjectDialogProps) {
  const dialog = useRef<HTMLDialogElement>(null);
  const input = useRef<HTMLInputElement>(null);
  const [value, setValue] = useState(name);
  const [language, setLanguage] = useState<'cupl' | 'verilog' | 'vhdl'>('cupl');
  const [submitting, setSubmitting] = useState(false);
  const [localError, setLocalError] = useState('');
  const id = useId();
  const copy = labels[kind];
  const Icon = copy.icon;
  const pending = busy || submitting;
  const message = localError || error;

  useEffect(() => {
    const element = dialog.current!;
    element.showModal();
    input.current?.focus();
    const end = kind === 'rename' && name.includes('.') ? name.lastIndexOf('.') : name.length;
    input.current?.setSelectionRange(0, end);
    return () => element.close();
  }, []);

  async function submit(event: React.FormEvent) {
    event.preventDefault();
    if (pending || !value.trim()) return;
    setLocalError('');
    setSubmitting(true);
    try {
      await onSubmit(value.trim(), language);
    } catch (error) {
      setLocalError(error instanceof Error ? error.message : String(error));
    } finally {
      setSubmitting(false);
    }
  }

  return (
    <dialog
      className="project-dialog"
      ref={dialog}
      aria-labelledby={`${id}-title`}
      aria-describedby={`${id}-description`}
      onCancel={(event) => {
        event.preventDefault();
        if (!pending) onClose();
      }}
      onKeyDown={(event) => event.stopPropagation()}
      onClick={(event) => {
        if (event.target === event.currentTarget && !pending) onClose();
      }}
    >
      <form onSubmit={(event) => void submit(event)}>
        <div className="project-dialog-heading">
          <span className="project-dialog-icon">
            <Icon size={22} strokeWidth={1.6} />
          </span>
          <button
            type="button"
            className="project-dialog-close"
            aria-label="Close dialog"
            disabled={pending}
            onClick={onClose}
          >
            <X size={17} />
          </button>
        </div>
        <p className="project-dialog-eyebrow">{copy.eyebrow}</p>
        <h2 id={`${id}-title`}>{copy.title}</h2>
        <p className="project-dialog-description" id={`${id}-description`}>
          {copy.description}
        </p>
        {kind === 'project' && (
          <label>
            Design language
            <select
              value={language}
              onChange={(event) => setLanguage(event.target.value as 'cupl' | 'verilog' | 'vhdl')}
              disabled={pending}
            >
              <option value="cupl">CUPL equations</option>
              <option value="verilog">Verilog RTL</option>
              <option value="vhdl">VHDL RTL</option>
            </select>
          </label>
        )}
        <label htmlFor={`${id}-input`}>{copy.label}</label>
        <div className={`project-dialog-field${message ? ' has-error' : ''}`}>
          {kind !== 'project' && <span aria-hidden="true">/</span>}
          <input
            id={`${id}-input`}
            ref={input}
            value={value}
            onChange={(event) => {
              setValue(event.target.value);
              setLocalError('');
            }}
            placeholder={copy.placeholder}
            disabled={pending}
            required
            maxLength={kind === 'project' ? 120 : 1024}
            autoComplete="off"
            spellCheck={false}
            aria-invalid={Boolean(message)}
            aria-describedby={`${id}-hint${message ? ` ${id}-error` : ''}`}
          />
        </div>
        <p className="project-dialog-hint" id={`${id}-hint`}>
          {copy.hint}
        </p>
        {message && (
          <p className="project-dialog-error" id={`${id}-error`} role="alert">
            {message}
          </p>
        )}
        <div className="project-dialog-actions">
          <button
            type="button"
            className="project-dialog-cancel"
            disabled={pending}
            onClick={onClose}
          >
            Cancel
          </button>
          <button
            type="submit"
            className="project-dialog-submit"
            disabled={pending || !value.trim()}
          >
            {pending ? <LoaderCircle size={15} className="spin" /> : <ArrowRight size={15} />}
            {copy.submit}
          </button>
        </div>
      </form>
    </dialog>
  );
}
