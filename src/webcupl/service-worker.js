// SPDX-License-Identifier: BSD-2-Clause
// The static build replaces this value after hashing every application asset.
const RELEASE = /* FUSECRAFT_RELEASE */ null;
const scope = new URL(self.registration.scope);
// Named before the rename to FuseCraft; it stays so updates replace the old caches.
const prefix = `lincupl-webcupl:${scope.pathname}:`;
const cacheName = prefix + RELEASE.build;
const indexUrl = new URL("index.html", scope).href;
const completeUrl = new URL(`__offline_complete__/${RELEASE.build}`, scope)
  .href;
const assets = new Map(
  RELEASE.assets.map((asset) => [new URL(asset.path, scope).href, asset]),
);

async function complete() {
  if (!(await caches.has(cacheName))) return false;
  const cache = await caches.open(cacheName);
  const keys = new Set((await cache.keys()).map((request) => request.url));
  return (
    keys.has(completeUrl) && [...assets.entries()].every(([url, asset]) => asset.optional || keys.has(url))
  );
}

async function verifiedResponse(url, asset, signal) {
  const response = await fetch(url, {
    cache: "no-store",
    credentials: "same-origin",
    signal,
  });
  if (!response.ok || response.redirected)
    throw new Error(`Could not cache ${asset.path}: HTTP ${response.status}`);
  const bytes = await response.clone().arrayBuffer();
  const digest = await crypto.subtle.digest("SHA-256", bytes);
  const hash = [...new Uint8Array(digest)]
    .map((byte) => byte.toString(16).padStart(2, "0"))
    .join("");
  if (hash !== asset.sha256)
    throw new Error(`The downloaded ${asset.path} belongs to another build`);
  return response;
}

let caching;
async function cacheRelease(cleanupOnFailure) {
  if (caching) return caching;
  caching = (async () => {
    if (await complete()) return;
    const controller = new AbortController();
    const cache = await caches.open(cacheName);
    const pending = [...assets.entries()].filter(([, asset]) => !asset.optional);
    const results = await Promise.allSettled(
      Array.from({ length: Math.min(4, pending.length) }, async () => {
        try {
          while (pending.length) {
            const [url, asset] = pending.shift();
            if (await cache.match(url)) continue;
            await cache.put(
              url,
              await verifiedResponse(url, asset, controller.signal),
            );
          }
        } catch (error) {
          controller.abort();
          throw error;
        }
      }),
    );
    const failed = results.find((result) => result.status === "rejected");
    if (failed) {
      // Finish all writes before removing a failed candidate. During repair,
      // retain surviving entries used by this build's other open pages.
      if (cleanupOnFailure) await caches.delete(cacheName);
      throw failed.reason;
    }
    await cache.put(completeUrl, new Response(RELEASE.build));
  })();
  try {
    await caching;
  } finally {
    caching = undefined;
  }
}

self.addEventListener("install", (event) => {
  event.waitUntil(cacheRelease(true));
});

function recoveryResponse() {
  // This page needs no cached assets: it also works after complete eviction.
  // Updating is explicit, and never removes the user's project database.
  const nonce = crypto.randomUUID().replaceAll("-", "");
  return new Response(
    `<!doctype html><html lang="en"><meta charset="utf-8">
<meta name="viewport" content="width=device-width, initial-scale=1">
<title>Reopen FuseCraft Web</title>
<style nonce="${nonce}">body{color-scheme:dark;background:#15191f;color:#edf1f5;font:16px system-ui;max-width:35rem;margin:12vh auto;padding:2rem;line-height:1.6}button{font:inherit;background:#6cb9d5;color:#10171e;border:0;border-radius:8px;padding:.6rem 1rem;cursor:pointer}button:disabled{opacity:.5}p{color:#b8c2cc}</style>
<h1>FuseCraft Web needs to reload</h1>
<p>The browser removed part of this application's offline copy. Connect to the internet and reopen it. Your saved projects remain on this device.</p>
<button id="reopen">Update and reopen</button>
<p id="status" role="status"></p>
<script nonce="${nonce}">
const button = document.getElementById('reopen');
const status = document.getElementById('status');
function message(worker, type) {
  return new Promise((resolve, reject) => {
    const channel = new MessageChannel();
    const timer = setTimeout(() => finish(new Error('The download timed out. Reconnect and try again.')), 120000);
    function finish(error, value) {
      clearTimeout(timer); channel.port1.close(); channel.port2.close();
      if (error) reject(error); else resolve(value);
    }
    channel.port1.onmessage = event => finish(event.data.error ? new Error(event.data.error) : null, event.data);
    try { worker.postMessage({type}, [channel.port2]); } catch (error) { finish(error); }
  });
}
function settled(worker, state) {
  return new Promise((resolve, reject) => {
    const timer = setTimeout(() => finish(new Error('The update timed out. Please try again.')), 120000);
    function finish(error) {
      clearTimeout(timer); worker.removeEventListener('statechange', changed);
      if (error) reject(error); else resolve();
    }
    function changed() {
      if (worker.state === state) finish();
      else if (worker.state === 'redundant') finish(new Error('The application could not be downloaded. Reconnect and try again.'));
    }
    worker.addEventListener('statechange', changed); changed();
  });
}
button.onclick = async () => {
  button.disabled = true;
  status.textContent = 'Downloading the application…';
  try {
    const registration = await navigator.serviceWorker.getRegistration();
    if (!registration) throw new Error('Reload this page while connected to the internet.');
    if (!registration.waiting) await registration.update();
    if (registration.installing) await settled(registration.installing, 'installed');
    if (registration.waiting) {
      const worker = registration.waiting;
      await message(worker, 'FUSECRAFT_ACTIVATE');
      await settled(worker, 'activated');
    } else {
      if (!registration.active) throw new Error('Reload this page while connected to the internet.');
      await message(registration.active, 'FUSECRAFT_REPAIR');
    }
    location.reload();
  } catch (error) {
    status.textContent = error.message;
    button.disabled = false;
  }
};
</script></html>`,
    {
      status: 503,
      headers: {
        "Content-Type": "text/html; charset=utf-8",
        "Cache-Control": "no-store",
        "Content-Security-Policy": `default-src 'none'; script-src 'nonce-${nonce}'; style-src 'nonce-${nonce}'; connect-src 'self'; worker-src 'self'; base-uri 'none'; form-action 'none'; frame-ancestors 'none'`,
      },
    },
  );
}

self.addEventListener("activate", (event) => {
  event.waitUntil(
    (async () => {
      if (!(await complete()))
        throw new Error("The offline application is incomplete");
      for (const name of await caches.keys())
        if (name.startsWith(prefix) && name !== cacheName)
          await caches.delete(name);
      // Do not claim a page that loaded its scripts from a different build.
      // The next navigation will use this complete application cache.
    })(),
  );
});

self.addEventListener("fetch", (event) => {
  if (event.request.method !== "GET") return;
  const url = new URL(event.request.url);
  if (url.origin !== scope.origin || !url.pathname.startsWith(scope.pathname))
    return;
  const navigation =
    event.request.mode === "navigate" &&
    (url.pathname === scope.pathname ||
      url.pathname === new URL(indexUrl).pathname);
  const key = navigation ? indexUrl : url.origin + url.pathname;
  const asset = assets.get(key);
  if (!asset) return;
  event.respondWith(
    (async () => {
      if (navigation && !(await complete())) {
        try {
          await cacheRelease(false);
        } catch {
          return recoveryResponse();
        }
      }
      const cache = await caches.open(cacheName);
      const cached = await cache.match(key);
      if (cached) return cached;
      // If the browser evicted an entry, never mix in an unverified newer asset.
      try {
        const response = await verifiedResponse(key, asset);
        await cache.put(key, response.clone());
        return response;
      } catch {
        if (navigation) return recoveryResponse();
        return new Response(
          "This FuseCraft build is unavailable. Reconnect and reload to update.",
          {
            status: 503,
            headers: {
              "Content-Type": "text/plain; charset=utf-8",
              "Cache-Control": "no-store",
            },
          },
        );
      }
    })(),
  );
});

self.addEventListener("message", (event) => {
  const port = event.ports[0];
  if (!port) return;
  if (event.data?.type === "FUSECRAFT_STATUS") {
    event.waitUntil(
      (async () => {
        port.postMessage({
          version: RELEASE.version,
          build: RELEASE.build,
          ready: await complete(),
        });
      })(),
    );
  } else if (event.data?.type === "FUSECRAFT_ACTIVATE") {
    event.waitUntil(
      (async () => {
        const windows = (
          await self.clients.matchAll({
            type: "window",
            includeUncontrolled: true,
          })
        ).filter(
          (client) =>
            new URL(client.url).origin === scope.origin &&
            new URL(client.url).pathname.startsWith(scope.pathname),
        );
        if (windows.some((client) => client.id !== event.source?.id)) {
          port.postMessage({
            error: "Close other FuseCraft Web tabs before applying the update.",
          });
        } else if (!(await complete())) {
          port.postMessage({
            error: "The update has not finished downloading.",
          });
        } else {
          port.postMessage({ accepted: true });
          await self.skipWaiting();
        }
      })(),
    );
  } else if (event.data?.type === "FUSECRAFT_REPAIR") {
    event.waitUntil(
      (async () => {
        try {
          await cacheRelease(false);
          port.postMessage({ repaired: true });
        } catch (error) {
          port.postMessage({ error: error.message });
        }
      })(),
    );
  }
});
