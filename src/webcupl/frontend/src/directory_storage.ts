// SPDX-License-Identifier: BSD-2-Clause
import { projectFileIO as io } from './browser_storage.ts';
import type { BrowserFile, BrowserSnapshot, BrowserToolProject } from './browser_storage';
import type { ProjectDocument, Workspace } from './workspace';

export interface DirectoryWriter {
  write(data: Uint8Array): Promise<void>;
  close(): Promise<void>;
  abort(): Promise<void>;
}
export interface DirectoryFileHandle {
  readonly kind: 'file';
  readonly name: string;
  getFile(): Promise<File>;
  createWritable(options?: {
    keepExistingData?: boolean;
    mode?: 'exclusive';
  }): Promise<DirectoryWriter>;
  isSameEntry?(other: DirectoryFileHandle): Promise<boolean>;
}
export interface DirectoryHandle {
  readonly kind: 'directory';
  readonly name: string;
  values(): AsyncIterableIterator<DirectoryHandle | DirectoryFileHandle>;
  getDirectoryHandle(name: string, options?: { create?: boolean }): Promise<DirectoryHandle>;
  getFileHandle(name: string, options?: { create?: boolean }): Promise<DirectoryFileHandle>;
  removeEntry(name: string): Promise<void>;
  queryPermission(options: { mode: 'readwrite' }): Promise<PermissionState>;
  requestPermission(options: { mode: 'readwrite' }): Promise<PermissionState>;
  isSameEntry?(other: DirectoryHandle): Promise<boolean>;
}
export interface SavedDirectory {
  id: string;
  handle: DirectoryHandle;
}

export class DirectoryPermissionError extends Error {
  constructor() {
    super(
      'Reconnect this folder to grant read and write access. Your files have not been uploaded.',
    );
    this.name = 'DirectoryPermissionError';
  }
}

export class DirectoryCommitError extends Error {
  readonly completedPaths: string[];
  constructor(cause: unknown, completedPaths: string[], cleanupPaths: string[]) {
    const reason = cause instanceof Error ? cause.message : String(cause);
    super(
      `Could not finish updating the folder: ${reason}` +
        (completedPaths.length ? ` Files already updated: ${completedPaths.join(', ')}.` : '') +
        (cleanupPaths.length ? ` New files needing review: ${cleanupPaths.join(', ')}.` : '') +
        ' Review the folder before retrying.',
    );
    this.name = 'DirectoryCommitError';
    this.completedPaths = [...completedPaths];
  }
}

export function directoryPermission(handle: DirectoryHandle): Promise<PermissionState> {
  return handle.queryPermission({ mode: 'readwrite' });
}

// Call only from an explicit Open/Reconnect gesture. No other operation prompts.
export async function requestDirectoryAccess(handle: DirectoryHandle): Promise<boolean> {
  return (
    (await directoryPermission(handle)) === 'granted' ||
    (await handle.requestPermission({ mode: 'readwrite' })) === 'granted'
  );
}

const conflict = () =>
  new Error('The folder changed on disk. Reload it before saving or building again.');
const missing = (error: unknown) => error instanceof Error && error.name === 'NotFoundError';
let localLock: Promise<void> = Promise.resolve();

function withFolderLock<T>(operation: () => Promise<T>): Promise<T> {
  // Picker calls can give the same folder different workspace IDs. Serialize
  // all folder operations across this origin so those sessions still share CAS.
  const result = localLock.then(() => {
    const locks = globalThis.navigator?.locks;
    // Named before the rename to FuseCraft; open tabs of the previous version share it.
    return locks ? locks.request('lincupl-folder-writes', operation) : operation();
  });
  localLock = result.then(
    () => {},
    () => {},
  );
  return result;
}

async function fileBytes(handle: DirectoryFileHandle): Promise<Uint8Array> {
  const file = await handle.getFile();
  if (file.size > io.maxFile) throw new Error(`File exceeds 4 MiB: ${handle.name}`);
  const bytes = new Uint8Array(await file.arrayBuffer());
  if (bytes.length > io.maxFile) throw new Error(`File exceeds 4 MiB: ${handle.name}`);
  return bytes;
}

async function generation(files: Iterable<BrowserFile>): Promise<string> {
  const ordered = [...files].sort((a, b) => (a.path < b.path ? -1 : a.path > b.path ? 1 : 0));
  const entries = await Promise.all(
    ordered.map(async (file) => `${file.path.length}:${file.path}:${await io.revision(file.data)}`),
  );
  return io.revision(new TextEncoder().encode(entries.join('\n')));
}

interface StagedFile {
  path: string;
  handle: DirectoryFileHandle;
  writer: DirectoryWriter;
  closed: boolean;
  data: Uint8Array;
}

export class DirectoryProject implements BrowserToolProject {
  readonly id: string;
  readonly handle: DirectoryHandle;
  private version: string;
  private generated = new Map<string, string>();

  private constructor(handle: DirectoryHandle, version: string, id: string) {
    this.handle = handle;
    this.version = version;
    this.id = id;
  }

  static async open(options: {
    handle: DirectoryHandle;
    version: string;
    id?: string;
  }): Promise<DirectoryProject> {
    const project = new DirectoryProject(
      options.handle,
      options.version,
      options.id ?? crypto.randomUUID(),
    );
    await project.snapshot();
    return project;
  }

  private async requireAccess() {
    if ((await directoryPermission(this.handle)) !== 'granted')
      throw new DirectoryPermissionError();
  }

  private async parent(
    path: string,
    create = false,
  ): Promise<{ directory: DirectoryHandle; name: string }> {
    const parts = io.checkedPath(path).split('/');
    const name = parts.pop()!;
    let directory = this.handle;
    for (const part of parts) directory = await directory.getDirectoryHandle(part, { create });
    return { directory, name };
  }

  private async lookup(path: string): Promise<DirectoryFileHandle | undefined> {
    try {
      const { directory, name } = await this.parent(path);
      return await directory.getFileHandle(name);
    } catch (error) {
      if (missing(error)) return;
      throw error;
    }
  }

  private async scan(
    limits = { maxBytes: io.maxProject, maxFiles: 3000 },
  ): Promise<BrowserSnapshot> {
    await this.requireAccess();
    const files: BrowserFile[] = [];
    let size = 0;
    async function walk(directory: DirectoryHandle, prefix = '', depth = 0) {
      for await (const entry of directory.values()) {
        // Match the local workspace's hidden/build-directory policy. Writable
        // streams may expose their temporary swap files while being staged.
        if (entry.name.startsWith('.') || entry.name.endsWith('.crswap')) continue;
        const path = io.checkedPath(prefix + entry.name);
        if (entry.kind === 'directory') {
          if (depth < 8 && entry.name !== 'build' && entry.name !== 'node_modules')
            await walk(entry, `${path}/`, depth + 1);
        } else {
          const data = await fileBytes(entry);
          size += data.length;
          if (size > limits.maxBytes) throw new Error('The project exceeds 32 MiB');
          files.push({ path, data });
          if (files.length > limits.maxFiles) throw new Error('The project exceeds 3000 files');
        }
      }
    }
    await walk(this.handle);
    const checked = io.checkedFiles(files, limits);
    return { files: checked, generation: await generation(checked) };
  }

  async snapshot(): Promise<BrowserSnapshot> {
    return withFolderLock(() => this.scan());
  }

  async describe(): Promise<Workspace> {
    const { files } = await this.snapshot();
    return {
      name: this.handle.name,
      root: `directory:${this.id}`,
      version: this.version,
      library: 'fusecraft.dl',
      files: files
        .filter((file) => io.textTypes.has(io.suffix(file.path)))
        .map((file) => ({
          path: file.path,
          size: file.data.length,
          editable: io.sourceTypes.has(io.suffix(file.path)),
        })),
    };
  }

  async read(path: string): Promise<ProjectDocument> {
    return withFolderLock(async () => {
      await this.requireAccess();
      if (!io.textTypes.has(io.suffix(path))) throw new Error(`File is unavailable: ${path}`);
      const handle = await this.lookup(path);
      if (!handle) throw new Error(`File is unavailable: ${path}`);
      const data = await fileBytes(handle);
      return {
        ...io.decode(data),
        revision: await io.revision(data),
        editable: io.sourceTypes.has(io.suffix(path)),
      };
    });
  }

  private async assertState(
    expected: Map<string, BrowserFile>,
    limits: { maxBytes: number; maxFiles: number },
  ) {
    const actual = await this.scan(limits);
    if (actual.generation !== (await generation(expected.values()))) throw conflict();
  }

  // A close commits one file. The API has no transaction spanning several
  // files, so errors after a close report exactly which paths were updated.
  private async apply(
    before: BrowserSnapshot,
    writes: BrowserFile[],
    removals: string[],
  ): Promise<string> {
    const expected = new Map(before.files.map((file) => [file.path, file]));
    // Renames and replacements can briefly hold both old and new files. Permit
    // only that bounded temporary space during inspection; public snapshots
    // and the validated final project keep the normal size/count limits.
    const limits = {
      maxBytes: Math.max(
        io.maxProject,
        before.files.reduce((sum, file) => sum + file.data.length, 0) +
          writes.reduce(
            (sum, file) =>
              sum + Math.max(0, file.data.length - (expected.get(file.path)?.data.length ?? 0)),
            0,
          ),
      ),
      maxFiles: Math.max(
        3000,
        before.files.length + writes.filter((file) => !expected.has(file.path)).length,
      ),
    };
    const staged: StagedFile[] = [];
    const created = new Map<string, DirectoryFileHandle>();
    const completed: string[] = [];
    try {
      for (const file of writes) {
        const old = expected.get(file.path);
        let handle = await this.lookup(file.path);
        if (old) {
          if (!handle || !io.sameBytes(await fileBytes(handle), old.data)) throw conflict();
        } else {
          if (handle) throw conflict();
          const { directory, name } = await this.parent(file.path, true);
          handle = await directory.getFileHandle(name, { create: true });
          if ((await fileBytes(handle)).length) throw conflict();
          created.set(file.path, handle);
          expected.set(file.path, { path: file.path, data: new Uint8Array() });
        }
        const writer = await handle!.createWritable({ keepExistingData: false, mode: 'exclusive' });
        staged.push({ ...file, handle: handle!, writer, closed: false });
        await writer.write(file.data);
      }
      // All streams are staged before the first existing file is replaced.
      // Recheck the complete snapshot before each close or deletion as an
      // external editor does not participate in Web Locks.
      for (const file of staged) {
        await this.requireAccess();
        await this.assertState(expected, limits);
        await file.writer.close();
        file.closed = true;
        completed.push(file.path);
        expected.set(file.path, { path: file.path, data: file.data });
        if (!io.sourceTypes.has(io.suffix(file.path)))
          this.generated.set(file.path, await io.revision(file.data));
      }
      for (const path of removals) {
        await this.requireAccess();
        await this.assertState(expected, limits);
        const { directory, name } = await this.parent(path);
        await directory.removeEntry(name);
        completed.push(path);
        expected.delete(path);
        this.generated.delete(path);
      }
      await this.assertState(expected, limits);
      return generation(expected.values());
    } catch (error) {
      await Promise.allSettled(
        staged.filter((file) => !file.closed).map((file) => file.writer.abort()),
      );
      const cleanup: string[] = [];
      for (const [path, original] of created) {
        if (completed.includes(path)) continue;
        try {
          const current = await this.lookup(path);
          if (!current) continue;
          if (current.isSameEntry && !(await current.isSameEntry(original))) continue;
          if ((await fileBytes(current)).length) {
            cleanup.push(path);
            continue;
          }
          const { directory, name } = await this.parent(path);
          await directory.removeEntry(name);
        } catch {
          cleanup.push(path);
        }
      }
      throw new DirectoryCommitError(error, completed, cleanup);
    }
  }

  async write(path: string, text: string, expectedRevision: string): Promise<{ revision: string }> {
    return withFolderLock(async () => {
      io.checkedPath(path);
      if (!io.sourceTypes.has(io.suffix(path))) throw new Error('Generated files are read-only');
      const before = await this.scan();
      const old = before.files.find((file) => file.path === path);
      if (!old) throw new Error(`File is unavailable: ${path}`);
      if ((await io.revision(old.data)) !== expectedRevision) throw conflict();
      const file = { path, data: io.encode(text, old.data) };
      io.checkedFiles(before.files.map((existing) => (existing.path === path ? file : existing)));
      await this.apply(before, io.sameBytes(old.data, file.data) ? [] : [file], []);
      return { revision: await io.revision(file.data) };
    });
  }

  async create(path: string, text: string): Promise<ProjectDocument> {
    return withFolderLock(async () => {
      io.checkedSourcePath(path);
      const before = await this.scan();
      if (before.files.some((file) => file.path === path))
        throw new Error(`A file already exists: ${path}`);
      const data = new TextEncoder().encode(text);
      io.checkedFiles([...before.files, { path, data }]);
      await this.apply(before, [{ path, data }], []);
      return { ...io.decode(data), revision: await io.revision(data), editable: true };
    });
  }

  async rename(
    path: string,
    newPath: string,
    expectedRevision: string,
  ): Promise<{ revision: string }> {
    return withFolderLock(async () => {
      io.checkedSourcePath(path);
      io.checkedSourcePath(newPath);
      const before = await this.scan();
      const file = before.files.find((candidate) => candidate.path === path);
      if (!file) throw new Error(`File is unavailable: ${path}`);
      const currentRevision = await io.revision(file.data);
      if (currentRevision !== expectedRevision) throw conflict();
      if (path === newPath) return { revision: currentRevision };
      if (before.files.some((candidate) => candidate.path === newPath))
        throw new Error(`A file already exists: ${newPath}`);
      io.checkedFiles(
        before.files.map((candidate) =>
          candidate.path === path ? { path: newPath, data: candidate.data } : candidate,
        ),
      );
      await this.apply(before, [{ path: newPath, data: file.data }], [path]);
      return { revision: currentRevision };
    });
  }

  async publish(
    files: BrowserFile[],
    expectedGeneration: string,
    removePaths: string[] = [],
  ): Promise<string> {
    return withFolderLock(async () => {
      const before = await this.scan();
      if (before.generation !== expectedGeneration) throw conflict();
      const current = new Map(before.files.map((file) => [file.path, file]));
      const incoming = io.checkedFiles(files);
      const incomingPaths = new Set(incoming.map((file) => file.path));
      const writes: BrowserFile[] = [];
      const removals: string[] = [];
      for (const file of incoming) {
        const previous = current.get(file.path);
        if (previous && io.sameBytes(previous.data, file.data)) continue;
        const source = io.sourceTypes.has(io.suffix(file.path));
        const owned =
          previous && this.generated.get(file.path) === (await io.revision(previous.data));
        if (source || (previous && !owned && !io.generatedTypes.has(io.suffix(file.path))))
          throw new Error(`Build output cannot replace a project input: ${file.path}`);
        writes.push(file);
        current.set(file.path, file);
      }
      for (const path of new Set(removePaths)) {
        io.checkedPath(path);
        if (incomingPaths.has(path)) continue;
        const previous = current.get(path);
        if (!previous) continue;
        if (io.sourceTypes.has(io.suffix(path)))
          throw new Error(`Build output cannot remove a project input: ${path}`);
        // Native or externally edited outputs belong to the user. Keep them
        // on disk; only outputs still matching our own writes can be removed.
        if (this.generated.get(path) !== (await io.revision(previous.data))) continue;
        removals.push(path);
        current.delete(path);
      }
      io.checkedFiles(current.values());
      return this.apply(before, writes, removals);
    });
  }

  async exportFiles(): Promise<BrowserFile[]> {
    return (await this.snapshot()).files;
  }
}

export interface DirectoryPersistence {
  load(): Promise<SavedDirectory | null>;
  save(directory: SavedDirectory): Promise<void>;
  clear(): Promise<void>;
}

export function directoryPersistence(factory: IDBFactory = indexedDB): DirectoryPersistence {
  async function transaction<T>(
    mode: IDBTransactionMode,
    action: (store: IDBObjectStore) => IDBRequest<T>,
  ): Promise<T> {
    const db = await new Promise<IDBDatabase>((resolve, reject) => {
      // Named before the rename to FuseCraft; it keeps the folders already granted.
      const request = factory.open('lincupl-webcupl-folders', 1);
      let blocked = false;
      request.onupgradeneeded = () => request.result.createObjectStore('handles');
      request.onerror = () => reject(request.error);
      request.onblocked = () => {
        blocked = true;
        reject(new Error('Close other FuseCraft Web tabs before reconnecting this folder'));
      };
      request.onsuccess = () => (blocked ? request.result.close() : resolve(request.result));
    });
    try {
      return await new Promise<T>((resolve, reject) => {
        const tx = db.transaction('handles', mode);
        const request = action(tx.objectStore('handles'));
        tx.oncomplete = () => resolve(request.result);
        tx.onabort = () => reject(new Error(`Could not remember the folder: ${tx.error?.message}`));
      });
    } finally {
      db.close();
    }
  }
  return {
    load: async () =>
      (await transaction<SavedDirectory | undefined>('readonly', (store) => store.get('active'))) ??
      null,
    save: async (value) => {
      await transaction('readwrite', (store) => store.put(value, 'active'));
    },
    clear: async () => {
      await transaction('readwrite', (store) => store.delete('active'));
    },
  };
}

export async function rememberedDirectory(
  store = directoryPersistence(),
): Promise<SavedDirectory | null> {
  const saved = await store.load();
  if (saved && (!saved.id || saved.handle?.kind !== 'directory'))
    throw new Error('The remembered folder is invalid');
  return saved;
}

export function rememberDirectory(
  directory: SavedDirectory,
  store = directoryPersistence(),
): Promise<void> {
  return store.save(directory);
}

export function forgetDirectory(store = directoryPersistence()): Promise<void> {
  return store.clear();
}
