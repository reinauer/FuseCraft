// SPDX-License-Identifier: BSD-2-Clause
import type { ProjectDocument, ProjectStorage, Workspace } from './workspace';

export interface BrowserFile {
  path: string;
  data: Uint8Array;
}
export interface BrowserSnapshot {
  generation: string;
  files: BrowserFile[];
}
export interface BrowserToolProject extends ProjectStorage {
  snapshot(): Promise<BrowserSnapshot>;
  publish(files: BrowserFile[], generation: string, removePaths?: string[]): Promise<string>;
  exportFiles(): Promise<BrowserFile[]>;
}
export interface StoredBrowserProject {
  schema: 1;
  id: string;
  name: string;
  generation: string;
  files: BrowserFile[];
  generated: string[];
}
export interface BrowserPersistence {
  load(): Promise<StoredBrowserProject | null>;
  // Implementations must compare and save in the same transaction.
  save(project: StoredBrowserProject, expectedGeneration: string | null): Promise<void>;
}

const sourceTypes = new Set([
  'pld',
  'pds',
  'abl',
  'si',
  'inc',
  'dev',
  'v',
  'sv',
  'vhd',
  'vhdl',
  'vh',
  'svh',
  'pins',
  'json',
]);
const textTypes = new Set([
  ...sourceTypes,
  'jed',
  'doc',
  'lst',
  'so',
  'wo',
  'sim',
  'fit',
  'tal',
  'vcd',
  'vo',
  'sdo',
  'txt',
  'edf',
  'synth',
  'rtlmap',
  'cupl',
  'pla',
]);
const generatedTypes = new Set([
  'abs',
  'jed',
  'doc',
  'lst',
  'so',
  'wo',
  'sim',
  'fit',
  'tal',
  'vcd',
  'vo',
  'sdo',
  'tt2',
  'tt3',
  'io',
  'pin',
  'pla',
  'edf',
  'synth',
  'rtlmap',
  'cupl',
  'pdf',
]);
const maxFile = 4 * 1024 * 1024;
const maxProject = 32 * 1024 * 1024;
const suffix = (path: string) => path.split('.').pop()?.toLowerCase() || '';
const conflict = () =>
  new Error('The browser project changed. Reload it before saving or building again.');

function checkedPath(path: string): string {
  if (
    typeof path !== 'string' ||
    !path ||
    /[\\\0-\x1f\x7f]/.test(path) ||
    path.split('/').some((part) => !part || part.startsWith('.'))
  ) {
    throw new Error(`Invalid project path: ${path}`);
  }
  return path;
}

function checkedSourcePath(path: string): string {
  checkedPath(path);
  if (!sourceTypes.has(suffix(path)))
    throw new Error(
      'Choose a CUPL, ABEL-HDL, PALASM, Verilog, VHDL, vector, include, device, pins or JSON source file',
    );
  const directories = path.split('/').slice(0, -1);
  if (
    directories.length > 8 ||
    directories.some((part) => part === 'build' || part === 'node_modules')
  )
    throw new Error('Choose a visible project folder with no more than eight nested directories');
  return path;
}

function checkedFiles(
  files: Iterable<BrowserFile>,
  limits = { maxBytes: maxProject, maxFiles: 3000 },
): BrowserFile[] {
  const paths = new Set<string>();
  let size = 0;
  const result = [];
  for (const file of files) {
    const path = checkedPath(file.path);
    if (paths.has(path)) throw new Error(`Duplicate project path: ${path}`);
    if (!(file.data instanceof Uint8Array)) throw new Error(`Invalid file data: ${path}`);
    if (file.data.byteLength > maxFile) throw new Error(`File exceeds 4 MiB: ${path}`);
    size += file.data.byteLength;
    if (size > limits.maxBytes) throw new Error('The project exceeds 32 MiB');
    paths.add(path);
    if (paths.size > limits.maxFiles) throw new Error('The project exceeds 3000 files');
    result.push({ path, data: Uint8Array.from(file.data) });
  }
  for (const path of paths) {
    const parts = path.split('/');
    parts.pop();
    while (parts.length) {
      if (paths.has(parts.join('/'))) throw new Error(`A file is also a directory: ${path}`);
      parts.pop();
    }
  }
  return result.sort((a, b) => a.path.localeCompare(b.path));
}

function checkedRecord(record: StoredBrowserProject): StoredBrowserProject {
  if (
    !record ||
    record.schema !== 1 ||
    typeof record.id !== 'string' ||
    !record.id ||
    typeof record.generation !== 'string' ||
    !record.generation ||
    typeof record.name !== 'string' ||
    !record.name.trim() ||
    !Array.isArray(record.files) ||
    !Array.isArray(record.generated)
  ) {
    throw new Error('The saved browser project is invalid');
  }
  const files = checkedFiles(record.files);
  const paths = new Set(files.map((file) => file.path));
  if (record.generated.some((path) => !paths.has(path) || sourceTypes.has(suffix(path))))
    throw new Error('The saved browser project has invalid generated files');
  return { ...record, files, generated: [...new Set(record.generated)] };
}

function sameBytes(a: Uint8Array, b: Uint8Array): boolean {
  return a.length === b.length && a.every((value, index) => value === b[index]);
}

async function revision(bytes: Uint8Array): Promise<string> {
  const hash = await crypto.subtle.digest('SHA-256', Uint8Array.from(bytes));
  return Array.from(new Uint8Array(hash), (value) => value.toString(16).padStart(2, '0')).join('');
}

function decode(bytes: Uint8Array): Pick<ProjectDocument, 'text' | 'encoding' | 'newline'> {
  let text;
  let encoding = 'UTF-8';
  try {
    text = new TextDecoder('utf-8', { fatal: true }).decode(bytes);
  } catch {
    // TextDecoder('latin1') uses Windows-1252, unlike the native ISO-8859-1 path.
    text = '';
    for (let offset = 0; offset < bytes.length; offset += 32768)
      text += String.fromCharCode(...bytes.subarray(offset, offset + 32768));
    encoding = 'Latin-1';
  }
  return { text, encoding, newline: text.includes('\r\n') ? 'CRLF' : 'LF' };
}

function encode(text: string, original: Uint8Array): Uint8Array {
  const document = decode(original);
  let replacement = text.replace(/\r\n/g, '\n');
  if (document.newline === 'CRLF') replacement = replacement.replace(/\n/g, '\r\n');
  if (document.encoding === 'Latin-1') {
    if (Array.from(replacement).some((character) => character.codePointAt(0)! > 255))
      throw new Error('This Latin-1 file cannot represent the new characters');
    return Uint8Array.from(replacement, (character) => character.charCodeAt(0));
  }
  const bom = original[0] === 0xef && original[1] === 0xbb && original[2] === 0xbf;
  return new TextEncoder().encode((bom ? '\ufeff' : '') + replacement);
}

// Browser copies and authorized folders use the same file formats and limits.
export const projectFileIO = {
  sourceTypes: sourceTypes as ReadonlySet<string>,
  textTypes: textTypes as ReadonlySet<string>,
  generatedTypes: generatedTypes as ReadonlySet<string>,
  maxFile,
  maxProject,
  suffix,
  checkedPath,
  checkedSourcePath,
  checkedFiles,
  sameBytes,
  revision,
  decode,
  encode,
};

// The one read/write transaction makes the generation check effective across tabs.
export function indexedDBPersistence(factory: IDBFactory = indexedDB): BrowserPersistence {
  async function open(): Promise<IDBDatabase> {
    return new Promise((resolve, reject) => {
      // The name is from before FuseCraft was renamed; it stays so the
      // projects already saved in browsers are found.
      const request = factory.open('lincupl-webcupl', 1);
      let blocked = false;
      request.onupgradeneeded = () => request.result.createObjectStore('projects');
      request.onerror = () =>
        reject(new Error(`Browser storage is unavailable: ${request.error?.message}`));
      request.onblocked = () => {
        blocked = true;
        reject(new Error('Close other FuseCraft Web tabs to upgrade browser storage'));
      };
      request.onsuccess = () => {
        if (blocked) request.result.close();
        else resolve(request.result);
      };
    });
  }
  return {
    async load() {
      const db = await open();
      try {
        return await new Promise<StoredBrowserProject | null>((resolve, reject) => {
          const transaction = db.transaction('projects', 'readonly');
          const request = transaction.objectStore('projects').get('active');
          transaction.oncomplete = () => resolve(request.result ?? null);
          transaction.onabort = () =>
            reject(new Error(`Could not read the browser project: ${transaction.error?.message}`));
        });
      } finally {
        db.close();
      }
    },
    async save(project, expectedGeneration) {
      const db = await open();
      try {
        await new Promise<void>((resolve, reject) => {
          const transaction = db.transaction('projects', 'readwrite');
          const store = transaction.objectStore('projects');
          const request = store.get('active');
          let stale = false;
          request.onsuccess = () => {
            if ((request.result?.generation ?? null) !== expectedGeneration) {
              stale = true;
              transaction.abort();
            } else {
              store.put(project, 'active');
            }
          };
          transaction.oncomplete = () => resolve();
          transaction.onabort = () =>
            reject(
              stale
                ? conflict()
                : new Error(`Could not save the browser project: ${transaction.error?.message}`),
            );
        });
      } finally {
        db.close();
      }
    },
  };
}

export class BrowserProject implements ProjectStorage {
  private persistence: BrowserPersistence;
  private id: string;
  private version: string;

  private constructor(
    project: StoredBrowserProject,
    persistence: BrowserPersistence,
    version: string,
  ) {
    this.id = project.id;
    this.persistence = persistence;
    this.version = version;
  }

  static async open(options: {
    version: string;
    seed: { name: string; files: BrowserFile[] };
    persistence?: BrowserPersistence;
  }): Promise<BrowserProject> {
    const persistence = options.persistence ?? indexedDBPersistence();
    let project = await persistence.load();
    if (!project) {
      project = checkedRecord({
        schema: 1,
        id: crypto.randomUUID(),
        generation: crypto.randomUUID(),
        ...options.seed,
        generated: options.seed.files
          .filter((file) => generatedTypes.has(suffix(file.path)))
          .map((file) => file.path),
      });
      try {
        await persistence.save(project, null);
      } catch (error) {
        // Another tab may have created its project after our first read.
        const concurrent = await persistence.load();
        if (!concurrent) throw error;
        project = concurrent;
      }
    }
    return new BrowserProject(checkedRecord(project), persistence, options.version);
  }

  private async current(): Promise<StoredBrowserProject> {
    const project = await this.persistence.load();
    if (!project || project.id !== this.id) throw conflict();
    return checkedRecord(project);
  }

  async describe(): Promise<Workspace> {
    const project = await this.current();
    return {
      name: project.name,
      root: `browser:${project.id}`,
      version: this.version,
      library: 'fusecraft.dl',
      files: project.files
        .filter((file) => textTypes.has(suffix(file.path)))
        .map((file) => ({
          path: file.path,
          size: file.data.byteLength,
          editable: sourceTypes.has(suffix(file.path)),
        })),
    };
  }

  async read(path: string): Promise<ProjectDocument> {
    checkedPath(path);
    const project = await this.current();
    const file = project.files.find((candidate) => candidate.path === path);
    if (!file || !textTypes.has(suffix(path))) throw new Error(`File is unavailable: ${path}`);
    return {
      ...decode(file.data),
      revision: await revision(file.data),
      editable: sourceTypes.has(suffix(path)),
    };
  }

  async write(path: string, text: string, expectedRevision: string): Promise<{ revision: string }> {
    checkedPath(path);
    if (!sourceTypes.has(suffix(path))) throw new Error('Generated files are read-only');
    const project = await this.current();
    const file = project.files.find((candidate) => candidate.path === path);
    if (!file) throw new Error(`File is unavailable: ${path}`);
    if ((await revision(file.data)) !== expectedRevision) throw conflict();
    const bytes = encode(text, file.data);
    const next = checkedRecord({
      ...project,
      generation: crypto.randomUUID(),
      files: project.files.map((candidate) =>
        candidate.path === path ? { path, data: bytes } : candidate,
      ),
    });
    await this.persistence.save(next, project.generation);
    return { revision: await revision(bytes) };
  }

  async create(path: string, text: string): Promise<ProjectDocument> {
    checkedSourcePath(path);
    const project = await this.current();
    if (project.files.some((file) => file.path === path))
      throw new Error(`A file already exists: ${path}`);
    const data = new TextEncoder().encode(text);
    const next = checkedRecord({
      ...project,
      generation: crypto.randomUUID(),
      files: [...project.files, { path, data }],
    });
    await this.persistence.save(next, project.generation);
    return { ...decode(data), revision: await revision(data), editable: true };
  }

  async rename(
    path: string,
    newPath: string,
    expectedRevision: string,
  ): Promise<{ revision: string }> {
    checkedSourcePath(path);
    checkedSourcePath(newPath);
    const project = await this.current();
    const file = project.files.find((candidate) => candidate.path === path);
    if (!file) throw new Error(`File is unavailable: ${path}`);
    const currentRevision = await revision(file.data);
    if (currentRevision !== expectedRevision) throw conflict();
    if (path === newPath) return { revision: currentRevision };
    if (project.files.some((candidate) => candidate.path === newPath))
      throw new Error(`A file already exists: ${newPath}`);
    const next = checkedRecord({
      ...project,
      generation: crypto.randomUUID(),
      files: project.files.map((candidate) =>
        candidate.path === path ? { path: newPath, data: candidate.data } : candidate,
      ),
    });
    await this.persistence.save(next, project.generation);
    return { revision: currentRevision };
  }

  async createProject(name: string, files: BrowserFile[] = []): Promise<void> {
    if (
      typeof name !== 'string' ||
      !name.trim() ||
      name.trim().length > 120 ||
      /[\0-\x1f\x7f]/.test(name)
    )
      throw new Error('Choose a project name between 1 and 120 characters');
    const project = await this.current();
    const next = checkedRecord({
      schema: 1,
      id: crypto.randomUUID(),
      generation: crypto.randomUUID(),
      name: name.trim(),
      files,
      generated: files
        .filter((file) => generatedTypes.has(suffix(file.path)))
        .map((file) => file.path),
    });
    await this.persistence.save(next, project.generation);
    this.id = next.id;
  }

  async snapshot(): Promise<BrowserSnapshot> {
    const project = await this.current();
    return { generation: project.generation, files: project.files };
  }

  async publish(
    files: BrowserFile[],
    expectedGeneration: string,
    removePaths: string[] = [],
  ): Promise<string> {
    const project = await this.current();
    if (project.generation !== expectedGeneration) throw conflict();
    const merged = new Map(project.files.map((file) => [file.path, file]));
    const generated = new Set(project.generated);
    for (const path of removePaths) {
      checkedPath(path);
      if (!merged.has(path)) continue;
      if (!generated.has(path))
        throw new Error(`Build output cannot remove a project input: ${path}`);
      merged.delete(path);
      generated.delete(path);
    }
    for (const file of checkedFiles(files)) {
      const previous = merged.get(file.path);
      if (previous && !generated.has(file.path)) {
        if (!sameBytes(previous.data, file.data))
          throw new Error(`Build output cannot replace a project input: ${file.path}`);
      } else if (sourceTypes.has(suffix(file.path))) {
        throw new Error(`Build output cannot create a project input: ${file.path}`);
      } else {
        generated.add(file.path);
      }
      merged.set(file.path, file);
    }
    const next = checkedRecord({
      ...project,
      generation: crypto.randomUUID(),
      files: [...merged.values()],
      generated: [...generated],
    });
    await this.persistence.save(next, project.generation);
    return next.generation;
  }

  async importFiles(files: Iterable<File>, name?: string): Promise<void> {
    const project = await this.current();
    const selected = Array.from(files);
    if (!selected.length) throw new Error('Select at least one project file');
    if (selected.length > 3000) throw new Error('The project exceeds 3000 files');
    if (selected.reduce((size, file) => size + file.size, 0) > maxProject)
      throw new Error('The project exceeds 32 MiB');
    const paths = selected.map((file) => checkedPath(file.webkitRelativePath || file.name));
    const folder = paths[0].includes('/') ? paths[0].split('/')[0] : '';
    const commonFolder = folder && paths.every((path) => path.startsWith(`${folder}/`));
    const imported = await Promise.all(
      selected.map(async (file, index) => {
        if (file.size > maxFile) throw new Error(`File exceeds 4 MiB: ${paths[index]}`);
        return {
          path: commonFolder ? paths[index].slice(folder.length + 1) : paths[index],
          data: new Uint8Array(await file.arrayBuffer()),
        };
      }),
    );
    const next = checkedRecord({
      schema: 1,
      id: crypto.randomUUID(),
      generation: crypto.randomUUID(),
      name: name?.trim() || (commonFolder ? folder : selected[0].name.replace(/\.[^.]*$/, '')),
      files: imported,
      generated: imported
        .filter((file) => generatedTypes.has(suffix(file.path)))
        .map((file) => file.path),
    });
    await this.persistence.save(next, project.generation);
    this.id = next.id;
  }

  async exportFiles(): Promise<BrowserFile[]> {
    return (await this.snapshot()).files;
  }
}
