// SPDX-License-Identifier: BSD-2-Clause
import { defaultVerilogFiles } from '../../wasm/verilog_project.mjs';
import { useEffect, useRef, useState } from 'react';
import { zipSync, unzipSync } from 'fflate';
import App from './App';
import { BrowserProject, type BrowserToolProject } from './browser_storage';
import { createBrowserBackend } from './browser_backend';
import type { WorkspaceBackend } from './workspace';
import {
  DirectoryProject,
  directoryPermission,
  requestDirectoryAccess,
  rememberedDirectory,
  rememberDirectory,
  forgetDirectory,
  type DirectoryHandle,
} from './directory_storage';
import { startOffline, type OfflineController, type OfflineState } from './offline';

type Session = {
  project: BrowserToolProject;
  backend: WorkspaceBackend;
  id: string;
  storage: 'folder' | 'browser';
};
export default function BrowserApp() {
  const [session, setSession] = useState<Session>();
  const [error, setError] = useState('');
  const filesInput = useRef<HTMLInputElement>(null);
  const folderInput = useRef<HTMLInputElement>(null);
  const browserProject = useRef<BrowserProject | null>(null);
  const beforeOpen = useRef<() => Promise<void>>(async () => {});
  const offlineController = useRef<OfflineController | null>(null);
  const [offline, setOffline] = useState<OfflineState>();
  const [reconnect, setReconnect] = useState<{ id: string; handle: DirectoryHandle } | null>(null);
  const [folderDialog, setFolderDialog] = useState(false);
  const [updating, setUpdating] = useState(false);
  const [switching, setSwitching] = useState(false);
  const directFolders =
    typeof (window as Window & { showDirectoryPicker?: unknown }).showDirectoryPicker ===
    'function';
  async function mount(project: BrowserToolProject) {
    const workspace = await project.describe();
    setSession({
      project,
      backend: createBrowserBackend(project),
      id: workspace.root,
      storage: project instanceof DirectoryProject ? 'folder' : 'browser',
    });
  }
  useEffect(() => {
    let disposed = false;
    void startOffline((state) => {
      if (!disposed) setOffline(state);
    })
      .then((controller) => {
        if (disposed) controller.dispose();
        else offlineController.current = controller;
      })
      .catch((error) => {
        if (!disposed) setError(String(error));
      });
    return () => {
      disposed = true;
      offlineController.current?.dispose();
    };
  }, []);
  useEffect(() => {
    let disposed = false;
    void (async () => {
      const files = await Promise.all(
        ['counter.pld', 'counter.si'].map(async (path) => {
          const response = await fetch(new URL(`examples/${path}`, document.baseURI));
          if (!response.ok) throw new Error('The example project could not be loaded');
          return { path, data: new Uint8Array(await response.arrayBuffer()) };
        }),
      );
      const project = await BrowserProject.open({
        version: __LINCUPL_VERSION__,
        seed: { name: 'Counter', files },
      });
      browserProject.current = project;
      try {
        const saved = await rememberedDirectory();
        if (saved && !disposed) {
          if ((await directoryPermission(saved.handle)) === 'granted') {
            await mount(await DirectoryProject.open({ ...saved, version: __LINCUPL_VERSION__ }));
            return;
          }
          setReconnect(saved);
        }
      } catch (error) {
        if (!disposed) setError(`The previous folder could not be reopened. ${String(error)}`);
      }
      if (!disposed) await mount(project);
    })().catch((error) => {
      if (!disposed) setError(String(error));
    });
    return () => {
      disposed = true;
    };
  }, []);
  if (!session)
    return (
      <div className="browser-start">
        <strong>WebCUPL</strong>
        <p>{error || 'Opening your workspace…'}</p>
        {error && <button onClick={() => location.reload()}>Try again</button>}
      </div>
    );
  const { project } = session;
  async function importSelection(selection: File[]) {
    if (!selection.length) return;
    if (
      !confirm(
        'Open another project? This replaces the saved browser copy. Download the current project first if you want to keep it.',
      )
    )
      return;
    setSwitching(true);
    try {
      let files = selection;
      let name: string | undefined;
      if (selection.length === 1 && /\.zip$/i.test(selection[0].name)) {
        const archive = selection[0];
        if (archive.size > 32 * 1024 * 1024) throw new Error('The archive exceeds 32 MiB');
        let size = 0,
          count = 0;
        const unpacked = unzipSync(new Uint8Array(await archive.arrayBuffer()), {
          filter: (entry) => {
            if (entry.name.endsWith('/')) return false;
            size += entry.originalSize;
            count++;
            if (entry.originalSize > 4 * 1024 * 1024 || size > 32 * 1024 * 1024 || count > 3000)
              throw new Error('The archive exceeds the project size limit');
            return true;
          },
        });
        files = Object.entries(unpacked).map(
          ([path, data]) => new File([Uint8Array.from(data)], path),
        );
        name = archive.name.replace(/\.zip$/i, '');
      }
      await beforeOpen.current();
      const copy = browserProject.current!;
      await copy.importFiles(files, name);
      try {
        await forgetDirectory();
      } catch {
        setError('The project opened, but the previous folder could not be forgotten.');
      }
      setReconnect(null);
      await mount(copy);
    } finally {
      setSwitching(false);
    }
  }
  async function select(folder: boolean, save: () => Promise<void>) {
    beforeOpen.current = save;
    if (folder) setFolderDialog(true);
    else filesInput.current?.click();
  }
  async function chooseFolder() {
    if (!directFolders) {
      folderInput.current?.click();
      setFolderDialog(false);
      return;
    }
    try {
      const picker = (
        window as unknown as {
          showDirectoryPicker(options: { mode: string }): Promise<DirectoryHandle>;
        }
      ).showDirectoryPicker;
      const handle = await picker.call(window, { mode: 'readwrite' });
      setSwitching(true);
      await beforeOpen.current();
      const folder = await DirectoryProject.open({ handle, version: __LINCUPL_VERSION__ });
      await mount(folder);
      setFolderDialog(false);
      setReconnect(null);
      try {
        await rememberDirectory({ id: folder.id, handle });
      } catch {
        setError('The folder is open, but this browser could not remember it for next time.');
      }
    } catch (error) {
      if (!(error instanceof DOMException && error.name === 'AbortError')) setError(String(error));
    } finally {
      setSwitching(false);
    }
  }
  async function reconnectFolder(save: () => Promise<void>) {
    if (!reconnect) return;
    const permission = requestDirectoryAccess(reconnect.handle);
    setSwitching(true);
    try {
      if (!(await permission))
        throw new Error('Folder permission was not granted. Your files have not been changed.');
      await save();
      await mount(await DirectoryProject.open({ ...reconnect, version: __LINCUPL_VERSION__ }));
      setReconnect(null);
    } finally {
      setSwitching(false);
    }
  }
  function selected(input: HTMLInputElement) {
    const selection = Array.from(input.files || []);
    input.value = '';
    void importSelection(selection).catch((error) => setError(String(error)));
  }
  async function downloadProject() {
    const files = await project.exportFiles();
    const contents = Object.fromEntries(files.map((file) => [file.path, file.data]));
    const url = URL.createObjectURL(
      new Blob([Uint8Array.from(zipSync(contents))], { type: 'application/zip' }),
    );
    const anchor = document.createElement('a');
    anchor.href = url;
    anchor.download = `${(await project.describe()).name.replace(/[^\w.-]/g, '_')}.zip`;
    anchor.click();
    setTimeout(() => URL.revokeObjectURL(url), 1000);
  }
  async function createProject(
    name: string,
    save: () => Promise<void>,
    language: 'cupl' | 'verilog' | 'vhdl' = 'cupl',
  ) {
    if (
      !confirm(
        'Create a new project? This replaces the saved browser copy. Download the current project first if you want to keep it.',
      )
    )
      return;
    setSwitching(true);
    try {
      await save();
      const encoder = new TextEncoder();
      const copy = browserProject.current!;
      await copy.createProject(
        name,
        language !== 'cupl'
          ? defaultVerilogFiles(language === 'vhdl' ? 'counter.vhd' : 'counter.v').map(
              ({ path, text }) => ({
                path,
                data: encoder.encode(text),
              }),
            )
          : [
              {
                path: 'design.pld',
                data: encoder.encode(
                  'Name Design;\nDevice g22v10;\n\nPin 2 = a;\nPin 23 = q;\n\nq = a;\n',
                ),
              },
              { path: 'design.si', data: encoder.encode('ORDER: a,q;\nVECTORS:\n0L\n1H\n') },
            ],
      );
      try {
        await forgetDirectory();
      } catch {
        setError('The project was created, but the previous folder could not be forgotten.');
      }
      setReconnect(null);
      await mount(copy);
    } finally {
      setSwitching(false);
    }
  }
  async function applyUpdate(save: () => Promise<void>) {
    setUpdating(true);
    try {
      await save();
      await offlineController.current!.applyUpdate();
    } finally {
      setUpdating(false);
    }
  }
  return (
    <>
      <input
        type="file"
        multiple
        hidden
        ref={filesInput}
        aria-label="Project files or ZIP"
        onChange={(event) => selected(event.currentTarget)}
      />
      <input
        type="file"
        multiple
        hidden
        aria-label="Project folder"
        ref={(input) => {
          folderInput.current = input;
          input?.setAttribute('webkitdirectory', '');
        }}
        onChange={(event) => selected(event.currentTarget)}
      />
      {error && (
        <div className="browser-error" role="alert">
          {error}
          <button onClick={() => setError('')}>Dismiss</button>
        </div>
      )}
      {offline?.error && !error && (
        <div className="browser-error" role="status">
          Offline copy unavailable: {offline.error}
          <button
            onClick={() =>
              void offlineController.current
                ?.checkForUpdate()
                .catch((error) => setError(String(error)))
            }
          >
            Retry
          </button>
        </div>
      )}
      {folderDialog && (
        <div
          className="modal-backdrop"
          onClick={(event) => {
            if (event.target === event.currentTarget) setFolderDialog(false);
          }}
        >
          <section
            className="browser-folder-dialog"
            role="dialog"
            aria-modal="true"
            aria-labelledby="folder-title"
            onKeyDown={(event) => {
              event.stopPropagation();
              if (event.key === 'Escape') setFolderDialog(false);
            }}
          >
            <h2 id="folder-title">Open a local folder</h2>
            <p>
              {directFolders
                ? 'Edit files and save build results directly to a folder on your device. Your browser will ask for permission to read and write that folder.'
                : 'This browser imports a local copy. Save keeps it in browser storage; download a ZIP to keep your changes outside the browser.'}
            </p>
            <p>
              {directFolders
                ? 'Your files stay on your device. Nothing is uploaded.'
                : 'The file picker may call this “Upload”. Nothing is sent to the website; WebCUPL reads the files on your device.'}
            </p>
            <div>
              <button autoFocus onClick={() => void chooseFolder()}>
                Choose folder
              </button>
              <button onClick={() => setFolderDialog(false)}>Cancel</button>
            </div>
          </section>
        </div>
      )}
      {updating && (
        <div className="modal-backdrop">
          <section className="browser-folder-dialog" role="status">
            Saving changes and updating WebCUPL…
          </section>
        </div>
      )}
      {switching && (
        <div className="modal-backdrop">
          <section className="browser-folder-dialog" role="status">
            Opening your project…
          </section>
        </div>
      )}
      <div inert={updating || switching || folderDialog}>
        <App
          key={session.id}
          backend={session.backend}
          projectActions={{
            createProject,
            openFiles: (save) => select(false, save),
            openFolder: (save) => select(true, save),
            download: downloadProject,
            reconnect: reconnect ? reconnectFolder : undefined,
            update: offline?.updateAvailable ? applyUpdate : undefined,
            storage: session.storage,
            locked: updating || switching || folderDialog,
            offline: offline?.ready
              ? 'Offline ready'
              : offline?.supported && !offline.error
                ? 'Preparing offline copy…'
                : 'Runs on your device',
          }}
        />
      </div>
    </>
  );
}
