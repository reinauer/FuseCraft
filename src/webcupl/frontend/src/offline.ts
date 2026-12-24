// SPDX-License-Identifier: BSD-2-Clause
export interface OfflineState {
  supported: boolean;
  ready: boolean;
  updateAvailable: boolean;
  version: string;
  build: string;
  error: string;
}
export interface OfflineController {
  checkForUpdate(): Promise<void>;
  // Call after saving changes and stopping jobs; activation reloads this page.
  applyUpdate(): Promise<void>;
  dispose(): void;
}
type WorkerStatus = { ready: boolean; version: string; build: string };

function message<T>(worker: ServiceWorker, type: string): Promise<T> {
  return new Promise((resolve, reject) => {
    const channel = new MessageChannel();
    const timeout = setTimeout(() => {
      channel.port1.close();
      reject(new Error('The offline application did not respond. Reload and try again.'));
    }, 10000);
    channel.port1.onmessage = ({ data }) => {
      clearTimeout(timeout);
      channel.port1.close();
      if (data.error) reject(new Error(String(data.error)));
      else resolve(data as T);
    };
    try {
      worker.postMessage({ type }, [channel.port2]);
    } catch (error) {
      clearTimeout(timeout);
      channel.port1.close();
      channel.port2.close();
      reject(error);
    }
  });
}

export async function startOffline(
  onState: (state: OfflineState) => void,
): Promise<OfflineController> {
  const supported = 'serviceWorker' in navigator && window.isSecureContext;
  const state: OfflineState = {
    supported,
    ready: false,
    updateAvailable: false,
    version: '',
    build: '',
    error: '',
  };
  const pageBuild =
    document.querySelector<HTMLMetaElement>('meta[name="fusecraft-build"]')?.content ?? '';
  const base = new URL('./', document.baseURI);
  let disposed = false;
  let applying = false;
  let registration: ServiceWorkerRegistration | undefined;
  const listeners: Array<() => void> = [];
  const emit = () => {
    if (!disposed) onState({ ...state });
  };
  const fail = (error: unknown) => {
    state.error = error instanceof Error ? error.message : String(error);
    emit();
  };
  async function refresh() {
    if (!registration || disposed) return;
    const active = registration.active;
    const waiting = registration.waiting;
    const status = active ? await message<WorkerStatus>(active, 'FUSECRAFT_STATUS') : undefined;
    if (disposed) return;
    state.ready = Boolean(status?.ready && status.build === pageBuild);
    state.version = status?.version ?? '';
    state.build = status?.build ?? '';
    state.updateAvailable = Boolean(waiting || (status && status.build !== pageBuild));
    emit();
  }
  function observe(worker: ServiceWorker | null) {
    if (!worker) return;
    const changed = () => {
      if (worker.state === 'redundant')
        fail(new Error('The offline download did not complete. Reconnect and try again.'));
      else void refresh().catch(fail);
    };
    worker.addEventListener('statechange', changed);
    listeners.push(() => worker.removeEventListener('statechange', changed));
  }
  const controllerChanged = () => {
    if (!applying) void refresh().catch(fail);
  };
  emit();
  if (supported) {
    try {
      registration = await navigator.serviceWorker.register(new URL('service-worker.js', base), {
        scope: base.href,
        updateViaCache: 'none',
      });
      const found = () => observe(registration?.installing ?? null);
      registration.addEventListener('updatefound', found);
      listeners.push(() => registration?.removeEventListener('updatefound', found));
      observe(registration.installing);
      navigator.serviceWorker.addEventListener('controllerchange', controllerChanged);
      listeners.push(() =>
        navigator.serviceWorker.removeEventListener('controllerchange', controllerChanged),
      );
      await refresh();
    } catch (error) {
      fail(error);
    }
  }
  return {
    async checkForUpdate() {
      if (!registration) throw new Error('Offline storage is unavailable in this browser.');
      state.error = '';
      await registration.update();
      await refresh();
    },
    async applyUpdate() {
      if (!registration) throw new Error('Offline storage is unavailable in this browser.');
      if (applying) return;
      const waiting = registration.waiting;
      if (!waiting) {
        await refresh();
        if (state.updateAvailable) location.reload();
        return;
      }
      applying = true;
      try {
        await message(waiting, 'FUSECRAFT_ACTIVATE');
        await new Promise<void>((resolve, reject) => {
          const timeout = setTimeout(
            () => done(new Error('The update could not activate. Reload and try again.')),
            15000,
          );
          const done = (error?: Error) => {
            clearTimeout(timeout);
            waiting.removeEventListener('statechange', changed);
            if (error) reject(error);
            else resolve();
          };
          const changed = () => {
            if (waiting.state === 'activated') done();
            else if (waiting.state === 'redundant')
              done(new Error('The update could not activate.'));
          };
          waiting.addEventListener('statechange', changed);
          changed();
        });
        location.reload();
      } finally {
        applying = false;
      }
    },
    dispose() {
      disposed = true;
      listeners.forEach((remove) => remove());
    },
  };
}
