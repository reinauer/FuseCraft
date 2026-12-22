// SPDX-License-Identifier: BSD-2-Clause
import { useEffect, useId, useRef, useState } from 'react';
import { Activity, ArrowRight, FilePlus2, FolderPlus, LoaderCircle, Pencil, X } from 'lucide-react';
import './project-dialogs.css';

export interface ProjectDialogProps {
  kind: 'file' | 'rename';
  name?: string;
  onSubmit(name: string): void | Promise<void>;
  onClose(): void;
  error?: string;
  busy?: boolean;
}

const labels = {
  file: {
    title: 'Give your next idea a file.',
    eyebrow: 'NEW SOURCE FILE',
    label: 'File name',
    placeholder: 'logic.pld',
    description: 'Add a file by name: a .pld starts as an empty CUPL design.',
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
      await onSubmit(value.trim());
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
        <label htmlFor={`${id}-input`}>{copy.label}</label>
        <div className={`project-dialog-field${message ? ' has-error' : ''}`}>
          <span aria-hidden="true">/</span>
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
            maxLength={1024}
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

// File > New: the IDE's new designs, simulations and other files.
export function NewFileChooser({
  design,
  onChoose,
  onClose,
}: {
  // the design a new simulation is for, if any
  design: string;
  onChoose(choice: 'design' | 'simulation' | 'file'): void;
  onClose(): void;
}) {
  const dialog = useRef<HTMLDialogElement>(null);
  const id = useId();
  useEffect(() => {
    const element = dialog.current!;
    element.showModal();
    return () => element.close();
  }, []);
  const choices = [
    {
      choice: 'design' as const,
      icon: FolderPlus,
      title: 'New design',
      detail: 'The New Project wizard: header, device, pins and a generated source.',
      disabled: false,
    },
    {
      choice: 'simulation' as const,
      icon: Activity,
      title: 'New simulation',
      detail: design
        ? `A .si file with the signals of ${design}.`
        : 'Select a design first: the wizard reads its signals.',
      disabled: !design,
    },
    {
      choice: 'file' as const,
      icon: FilePlus2,
      title: 'Other file',
      detail: 'Any file by name: a source, include, pin constraints or vectors.',
      disabled: false,
    },
  ];
  return (
    <dialog
      className="project-dialog"
      ref={dialog}
      aria-labelledby={`${id}-title`}
      onCancel={(event) => {
        event.preventDefault();
        onClose();
      }}
      onKeyDown={(event) => event.stopPropagation()}
      onClick={(event) => {
        if (event.target === event.currentTarget) onClose();
      }}
    >
      <form method="dialog" onSubmit={(event) => event.preventDefault()}>
        <div className="project-dialog-heading">
          <span className="project-dialog-icon">
            <FilePlus2 size={22} strokeWidth={1.6} />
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
        <p className="project-dialog-eyebrow">NEW</p>
        <h2 id={`${id}-title`}>What would you like to add?</h2>
        <div className="new-file-choices">
          {choices.map(({ choice, icon: Icon, title, detail, disabled }) => (
            <button
              key={choice}
              type="button"
              className="new-file-choice"
              disabled={disabled}
              aria-label={title}
              onClick={() => onChoose(choice)}
            >
              <Icon size={18} strokeWidth={1.7} />
              <span>
                <strong>{title}</strong>
                <small>{detail}</small>
              </span>
            </button>
          ))}
        </div>
      </form>
    </dialog>
  );
}
