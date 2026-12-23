// SPDX-License-Identifier: BSD-2-Clause
import type { DeviceSummary, GeneratorResult, Workspace, WorkspaceBackend } from './workspace';

export interface LocalConnection {
  url: URL;
  fetch: typeof fetch;
  storage: Pick<Storage, 'getItem' | 'setItem'>;
  replaceUrl(url: string): void;
}

// Only this adapter knows about loopback HTTP and the launch token. The
// workspace interface can also be supplied by browser storage and workers.
export function createLocalBackend(version: string, connection: LocalConnection): WorkspaceBackend {
  const supplied = new URLSearchParams(connection.url.hash.slice(1)).get('token');
  let token = supplied || '';
  try {
    if (supplied) connection.storage.setItem('webcupl-token', supplied);
    else token = connection.storage.getItem('webcupl-token') || '';
  } catch {
    // The launch URL still works when browser storage is disabled.
  }
  if (supplied) connection.replaceUrl(connection.url.pathname + connection.url.search);

  async function request<T>(path: string, method = 'GET', data?: unknown): Promise<T> {
    const response = await connection.fetch(`/api/${path}`, {
      method,
      headers: {
        Authorization: `Bearer ${token}`,
        ...(data === undefined ? {} : { 'Content-Type': 'application/json' }),
      },
      body: data === undefined ? undefined : JSON.stringify(data),
    });
    const result = await response.json();
    if (!response.ok) throw new Error(result.error || `Request failed (${response.status})`);
    return result;
  }
  const query = (path: string) => `path=${encodeURIComponent(path)}`;
  return {
    files: {
      async describe() {
        const workspace = await request<Workspace>('workspace');
        if (workspace.version !== version)
          throw new Error(
            `This interface is from FuseCraft ${version}, but the local service is from ` +
              `FuseCraft ${workspace.version}. Reload the application after updating FuseCraft.`,
          );
        return workspace;
      },
      read: (path) => request(`file?${query(path)}`),
      write: (path, text, revision) => request(`file?${query(path)}`, 'PUT', { text, revision }),
      create: (path, text) => request('file', 'POST', { path, text }),
      rename: (path, newPath, revision) => request('rename', 'POST', { path, newPath, revision }),
    },
    tools: {
      status: () => request('job'),
      run: (source, action, options) => request('run', 'POST', { source, action, options }),
      stop: () => request('stop', 'POST', {}),
      design: (path) => request(`design?${query(path)}`),
      waveform: (path) => request(`waveform?${query(path)}`),
      generate: async (requests) =>
        (await request<{ results: GeneratorResult[] }>('generate', 'POST', { requests })).results,
      devices: async () => (await request<{ devices: DeviceSummary[] }>('devices')).devices,
    },
  };
}
