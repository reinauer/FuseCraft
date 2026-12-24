// SPDX-License-Identifier: BSD-2-Clause
import assert from "node:assert/strict";
import { spawnSync } from "node:child_process";
import { createHash, webcrypto } from "node:crypto";
import { mkdir, mkdtemp, readFile, rm, writeFile } from "node:fs/promises";
import { tmpdir } from "node:os";
import { join } from "node:path";
import test from "node:test";
import { fileURLToPath } from "node:url";
import { runInNewContext } from "node:vm";
import { MessageChannel } from "node:worker_threads";

const root = fileURLToPath(new URL("../", import.meta.url));
const template = await readFile(
  join(root, "src/webcupl/service-worker.js"),
  "utf8",
);
const digest = (bytes) => createHash("sha256").update(bytes).digest("hex");
const scope = "https://example.test/playground/";
const files = new Map([
  ["index.html", "<html>FuseCraft</html>"],
  ["assets/editor.js", "export default 1;"],
  ["wasm/cupl.wasm", "\x00asm"],
  ["fonts/font.woff2", "font"],
]);
const release = {
  version: (await readFile(join(root, "CMakeLists.txt"), "utf8")).match(
    /project\(fusecraft\s+VERSION\s+([\d.]+)/,
  )[1],
  build: "test-build",
  assets: [...files].map(([path, contents]) => ({
    path,
    sha256: digest(contents),
  })),
};

class CacheStorage {
  stores = new Map();
  async has(name) {
    return this.stores.has(name);
  }
  async keys() {
    return [...this.stores.keys()];
  }
  async delete(name) {
    return this.stores.delete(name);
  }
  async open(name) {
    if (!this.stores.has(name)) this.stores.set(name, new Map());
    const stored = this.stores.get(name);
    return {
      async keys() {
        return [...stored.keys()].map((url) => new Request(url));
      },
      async match(url) {
        return stored.get(String(url))?.clone();
      },
      async put(url, response) {
        stored.set(String(url), response.clone());
      },
      async delete(url) {
        return stored.delete(String(url));
      },
    };
  }
}

function worker(options = {}) {
  const handlers = new Map();
  const cache = options.cache ?? new CacheStorage();
  const requests = [];
  let claimed = 0;
  let skipped = 0;
  const self = {
    registration: { scope },
    addEventListener: (type, callback) => handlers.set(type, callback),
    skipWaiting: async () => {
      skipped++;
    },
    clients: {
      matchAll: async () => options.windows ?? [{ id: "current", url: scope }],
      claim: async () => {
        claimed++;
      },
    },
  };
  runInNewContext(
    template.replace(
      "/* FUSECRAFT_RELEASE */ null",
      JSON.stringify(options.release ?? release),
    ),
    {
      self,
      caches: cache,
      URL,
      Request,
      Response,
      AbortController,
      Uint8Array,
      crypto: webcrypto,
      fetch: async (url, request) => {
        requests.push({ url, request });
        if (options.fetch) return options.fetch(url, request);
        const path = new URL(url).pathname.slice("/playground/".length);
        return new Response(files.get(path), {
          status: files.has(path) ? 200 : 404,
        });
      },
    },
  );
  async function event(type, value = {}) {
    let result;
    handlers.get(type)({
      ...value,
      waitUntil: (promise) => {
        result = promise;
      },
      respondWith: (promise) => {
        result = promise;
      },
    });
    return result;
  }
  return {
    cache,
    requests,
    event,
    get claimed() {
      return claimed;
    },
    get skipped() {
      return skipped;
    },
    async message(type, source = "current") {
      let response;
      await event("message", {
        data: { type },
        source: { id: source },
        ports: [
          {
            postMessage: (value) => {
              response = value;
            },
          },
        ],
      });
      return response;
    },
  };
}

test("a complete build is available offline only after every verified asset is cached", async () => {
  const instance = worker();
  assert.equal((await instance.message("FUSECRAFT_STATUS")).ready, false);
  await instance.event("install");
  assert.equal((await instance.message("FUSECRAFT_STATUS")).ready, true);
  assert.equal(instance.requests.length, files.size);
  assert.ok(
    instance.requests.every(
      ({ url, request }) =>
        url.startsWith(scope) && request.cache === "no-store",
    ),
  );
  await instance.event("activate");
  assert.equal(
    instance.claimed,
    0,
    "first activation must not change an already loaded application",
  );
  assert.equal(instance.skipped, 0, "updates must wait for explicit approval");
  const response = await instance.event("fetch", {
    request: { method: "GET", mode: "navigate", url: scope + "?view=editor" },
  });
  assert.equal(await response.text(), files.get("index.html"));
  assert.equal(
    instance.requests.length,
    files.size,
    "navigation uses the complete cached build",
  );
  const font = await instance.event("fetch", {
    request: { method: "GET", url: scope + "fonts/font.woff2" },
  });
  assert.equal(await font.text(), "font");
});

test("failed and mixed deployments never replace the installed build", async () => {
  const cache = new CacheStorage();
  const original = worker({ cache });
  await original.event("install");
  const next = worker({
    cache,
    release: { ...release, build: "next" },
    fetch: async () => new Response("different release"),
  });
  await assert.rejects(next.event("install"), /another build/);
  assert.equal((await next.message("FUSECRAFT_STATUS")).ready, false);
  assert.equal((await original.message("FUSECRAFT_STATUS")).ready, true);
  assert.deepEqual(await cache.keys(), [
    "lincupl-webcupl:/playground/:test-build",
  ]);
});

test("an evicted asset is not replaced with bytes from a newer release", async () => {
  const cache = new CacheStorage();
  await worker({ cache }).event("install");
  await (
    await cache.open("lincupl-webcupl:/playground/:test-build")
  ).delete(scope + "wasm/cupl.wasm");
  const missing = worker({
    cache,
    fetch: async () => new Response("new wasm"),
  });
  assert.equal((await missing.message("FUSECRAFT_STATUS")).ready, false);
  const response = await missing.event("fetch", {
    request: { method: "GET", url: scope + "wasm/cupl.wasm" },
  });
  assert.equal(response.status, 503);
});

test("an incomplete application reload offers recovery without deleting surviving files", async () => {
  const cache = new CacheStorage();
  await worker({ cache }).event("install");
  const original = await cache.open("lincupl-webcupl:/playground/:test-build");
  // Keep the index: a missing script must not produce an unusable blank page.
  await original.delete(scope + "assets/editor.js");
  const unavailable = worker({
    cache,
    fetch: async () => new Response("new build"),
  });
  const response = await unavailable.event("fetch", {
    request: { method: "GET", mode: "navigate", url: scope },
  });
  assert.equal(response.status, 503);
  assert.match(response.headers.get("Content-Type"), /text\/html/);
  const html = await response.text();
  assert.match(html, /Update and reopen/);
  const nonce = html.match(/<script nonce="([a-f0-9]+)">/)[1];
  assert.match(
    response.headers.get("Content-Security-Policy"),
    new RegExp(`script-src 'nonce-${nonce}'`),
  );
  assert.doesNotMatch(html, /\bsrc=/);
  assert.equal(
    await (await original.match(scope + "index.html")).text(),
    files.get("index.html"),
  );
  assert.match(
    (await unavailable.message("FUSECRAFT_REPAIR")).error,
    /another build/,
  );
  assert.ok(await original.match(scope + "index.html"));
  const repaired = worker({ cache });
  assert.equal((await repaired.message("FUSECRAFT_REPAIR")).repaired, true);
  assert.equal((await repaired.message("FUSECRAFT_STATUS")).ready, true);
  assert.equal(
    repaired.requests.length,
    1,
    "repair downloads only the missing asset",
  );

  // Exercise the independent recovery page's waiting-worker activation path.
  let reloads = 0;
  let updates = 0;
  const button = {};
  const status = {};
  const changed = new Set();
  const waiting = {
    state: "installed",
    addEventListener: (_, listener) => changed.add(listener),
    removeEventListener: (_, listener) => changed.delete(listener),
    postMessage: ({ type }, [port]) => {
      assert.equal(type, "FUSECRAFT_ACTIVATE");
      port.postMessage({ accepted: true });
      setTimeout(() => {
        waiting.state = "activated";
        for (const listener of changed) listener();
      }, 1);
    },
  };
  const registration = {
    waiting,
    update: async () => {
      updates++;
    },
  };
  runInNewContext(html.match(/<script nonce="[^"]+">([\s\S]+)<\/script>/)[1], {
    document: { getElementById: (id) => (id === "reopen" ? button : status) },
    navigator: { serviceWorker: { getRegistration: async () => registration } },
    location: {
      reload: () => {
        reloads++;
      },
    },
    MessageChannel,
    setTimeout,
    clearTimeout,
  });
  await button.onclick();
  assert.equal(reloads, 1);
  assert.equal(
    updates,
    0,
    "a complete waiting build can recover without a network request",
  );
  assert.equal(changed.size, 0);
});

test("navigation repairs an evicted cache entry when the same build is still hosted", async () => {
  const instance = worker();
  await instance.event("install");
  await (
    await instance.cache.open("lincupl-webcupl:/playground/:test-build")
  ).delete(scope + "index.html");
  const response = await instance.event("fetch", {
    request: { method: "GET", mode: "navigate", url: scope },
  });
  assert.equal(response.status, 200);
  assert.equal(await response.text(), files.get("index.html"));
  assert.equal((await instance.message("FUSECRAFT_STATUS")).ready, true);
});

test("scope and method boundaries leave unrelated pages and project uploads alone", async () => {
  const instance = worker();
  await instance.event("install");
  for (const request of [
    { method: "GET", mode: "navigate", url: "https://example.test/" },
    { method: "GET", url: "https://other.test/playground/index.html" },
    { method: "GET", url: "https://example.test/playground-other/index.html" },
    { method: "POST", url: scope + "index.html" },
  ])
    assert.equal(await instance.event("fetch", { request }), undefined);
});

test("updates require a complete cache and a single application window", async () => {
  const cache = new CacheStorage();
  const empty = worker({ cache });
  assert.match((await empty.message("FUSECRAFT_ACTIVATE")).error, /not finished/);
  const multiple = worker({
    cache,
    windows: [
      { id: "current", url: scope },
      { id: "other", url: scope },
    ],
  });
  await multiple.event("install");
  assert.match(
    (await multiple.message("FUSECRAFT_ACTIVATE")).error,
    /other FuseCraft Web tabs/,
  );
  assert.equal(multiple.skipped, 0);
  const single = worker({
    cache,
    windows: [
      { id: "current", url: scope },
      { id: "website", url: "https://example.test/" },
    ],
  });
  assert.equal((await single.message("FUSECRAFT_ACTIVATE")).accepted, true);
  assert.equal(single.skipped, 1);
});

test("activation removes only older caches belonging to this application scope", async () => {
  const cache = new CacheStorage();
  await cache.open("lincupl-webcupl:/:other-app");
  await cache.open("unrelated");
  await worker({ cache }).event("install");
  const next = worker({ cache, release: { ...release, build: "next" } });
  await next.event("install");
  await next.event("activate");
  assert.deepEqual(
    (await cache.keys()).sort(),
    [
      "lincupl-webcupl:/:other-app",
      "lincupl-webcupl:/playground/:next",
      "unrelated",
    ].sort(),
  );
});

test("manifest generation is reproducible and includes every shipped asset", async () => {
  const directory = await mkdtemp(join(tmpdir(), "webcupl-offline-"));
  try {
    await writeFile(
      join(directory, "index.html"),
      "<html>\n  <head>\n  </head>\n</html>\n",
    );
    await writeFile(join(directory, "engine.wasm"), "wasm");
    await writeFile(join(directory, "licenses.txt"), "licenses");
    for (const engine of ["yosys", "ghdl"]) {
      await mkdir(join(directory, "wasm", engine), { recursive: true });
      await writeFile(join(directory, "wasm", engine, "engine.wasm"), engine);
    }
    const generate = () => {
      const run = spawnSync(
        "python3",
        [join(root, "tools/webcupl_assets.py"), "--offline", directory],
        { encoding: "utf8" },
      );
      assert.equal(run.status, 0, run.stderr);
    };
    generate();
    const first = await readFile(
      join(directory, "offline-manifest.json"),
      "utf8",
    );
    generate();
    assert.equal(
      await readFile(join(directory, "offline-manifest.json"), "utf8"),
      first,
    );
    const manifest = JSON.parse(first);
    assert.deepEqual(
      manifest.assets.map((file) => file.path),
      [
        "engine.wasm",
        "index.html",
        "licenses.txt",
        "wasm/ghdl/engine.wasm",
        "wasm/yosys/engine.wasm",
      ],
    );
    assert.deepEqual(
      manifest.assets
        .filter((asset) => asset.optional)
        .map((asset) => asset.path),
      ["wasm/ghdl/engine.wasm", "wasm/yosys/engine.wasm"],
    );
    for (const asset of manifest.assets)
      assert.equal(
        asset.sha256,
        digest(await readFile(join(directory, asset.path))),
      );
    assert.ok(
      (await readFile(join(directory, "index.html"), "utf8")).includes(
        `content="${manifest.build}"`,
      ),
    );
    await writeFile(join(directory, "engine.wasm"), "changed wasm");
    generate();
    const changed = JSON.parse(
      await readFile(join(directory, "offline-manifest.json"), "utf8"),
    );
    assert.notEqual(changed.build, manifest.build);
    assert.equal(
      changed.version,
      manifest.version,
      "the content ID is not another product version",
    );
  } finally {
    await rm(directory, { recursive: true, force: true });
  }
});

test("large synthesis tools are verified and cached on first use", async () => {
  const asset = {
    path: "wasm/yosys/yosys.core.wasm",
    sha256: digest("optional wasm"),
    optional: true,
  };
  const instance = worker({
    release: { ...release, assets: [...release.assets, asset] },
    fetch: async (url) => {
      const path = new URL(url).pathname.slice("/playground/".length);
      return new Response(
        path === asset.path ? "optional wasm" : files.get(path),
      );
    },
  });
  await instance.event("install");
  assert.equal(instance.requests.length, files.size);
  assert.equal((await instance.message("FUSECRAFT_STATUS")).ready, true);
  const request = { method: "GET", mode: "cors", url: scope + asset.path };
  assert.equal(
    await (await instance.event("fetch", { request })).text(),
    "optional wasm",
  );
  assert.equal(instance.requests.length, files.size + 1);
  assert.equal(
    await (await instance.event("fetch", { request })).text(),
    "optional wasm",
  );
  assert.equal(
    instance.requests.length,
    files.size + 1,
    "second synthesis can load the cached tool offline",
  );
});
