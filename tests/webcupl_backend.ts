// SPDX-License-Identifier: BSD-2-Clause
// Exercise the frontend adapter against real project files and native tools.
import assert from "node:assert/strict";
import { spawn } from "node:child_process";
import { once } from "node:events";
import { copyFile, mkdtemp, readFile, rm, writeFile } from "node:fs/promises";
import { tmpdir } from "node:os";
import { join, resolve } from "node:path";
import { createInterface } from "node:readline";
import test from "node:test";
import { setTimeout as delay } from "node:timers/promises";
import { fileURLToPath } from "node:url";
import { createLocalBackend } from "../src/webcupl/frontend/src/local_backend.ts";
import type { LocalConnection } from "../src/webcupl/frontend/src/local_backend.ts";

test("local workspace adapter", { timeout: 45000 }, async (t) => {
  const root = fileURLToPath(new URL("../", import.meta.url));
  const cmake = await readFile(join(root, "CMakeLists.txt"), "utf8");
  const version = cmake.match(/project\(fusecraft\s+VERSION\s+([0-9.]+)/)?.[1];
  assert.ok(version);
  const project = await mkdtemp(join(tmpdir(), "webcupl-backend-"));
  for (const name of ["counter.pld", "counter.si"])
    await copyFile(join(root, "doc/help/examples", name), join(project, name));
  const child = spawn(resolve(process.argv[2]), ["--no-browser", project], {
    stdio: ["ignore", "pipe", "pipe"],
  });
  let stderr = "";
  child.stderr.on("data", (data) => (stderr += data));
  const lines = createInterface({ input: child.stdout });
  try {
    const address = await new Promise<string>((resolveAddress, reject) => {
      const timeout = setTimeout(
        () => reject(new Error(`No launch URL: ${stderr}`)),
        10000,
      );
      child.once("error", reject);
      child.once("exit", (code) => {
        clearTimeout(timeout);
        reject(new Error(`Service exited (${code}): ${stderr}`));
      });
      lines.on("line", (line) => {
        if (!line.startsWith("http://")) return;
        clearTimeout(timeout);
        resolveAddress(line);
      });
    });
    const url = new URL(address);
    url.search = "?view=workspace";
    const storage = new Map<string, string>();
    let replaced = "";
    const connection: LocalConnection = {
      url,
      fetch: (path, options) => fetch(new URL(String(path), url), options),
      storage: {
        getItem: (key) => storage.get(key) ?? null,
        setItem: (key, value) => void storage.set(key, value),
      },
      replaceUrl: (value) => (replaced = value),
    };
    const backend = createLocalBackend(version, connection);

    await t.test(
      "the launch URL connects with the overall FuseCraft version",
      async () => {
        const workspace = await backend.files.describe();
        assert.equal(workspace.version, version);
        assert.deepEqual(workspace.files.map((file) => file.path).sort(), [
          "counter.pld",
          "counter.si",
        ]);
        assert.equal(replaced, "/?view=workspace");
        assert.equal(
          storage.get("webcupl-token"),
          new URLSearchParams(url.hash.slice(1)).get("token"),
        );
      },
    );

    await t.test(
      "the New Project and New Simulation wizards reach the native generators",
      async () => {
        const workspace = await backend.files.describe();
        assert.ok(workspace.designer);
        const devices = await backend.tools.devices();
        assert.equal(devices.length, workspace.deviceCount);
        assert.ok(devices.some((device) => device.name === "g22v10"));
        const [source, pins] = await backend.tools.generate([
          { kind: "design", input: "name=Gate\ninput=*;a;0\n", print: "source" },
          { kind: "design", input: "name=Gate\n", print: "pins" },
        ]);
        assert.equal(source.status, 0);
        assert.match(source.output, /^Name +Gate ;$/m);
        assert.equal(pins.status, 1);
        assert.match(pins.errors, /only Verilog and VHDL/);
        const design = await backend.files.read("counter.pld");
        const [vectors] = await backend.tools.generate([
          { kind: "simulation", fromPld: true, input: design.text },
        ]);
        assert.match(vectors.output, /^ORDER: /m);
        await assert.rejects(backend.tools.generate([]), /between one and eight/);
      },
    );

    await t.test(
      "reload reconnects without exposing the launch token",
      async () => {
        const reloaded = new URL(url);
        reloaded.hash = "";
        assert.equal(
          (
            await createLocalBackend(version, {
              ...connection,
              url: reloaded,
            }).files.describe()
          ).version,
          version,
        );
      },
    );

    await t.test(
      "disabled browser storage still permits the launch URL",
      async () => {
        const disabled = createLocalBackend(version, {
          ...connection,
          storage: {
            getItem() {
              throw new Error("Storage disabled");
            },
            setItem() {
              throw new Error("Storage disabled");
            },
          },
        });
        assert.equal((await disabled.files.describe()).version, version);
      },
    );

    await t.test(
      "a stale frontend reports the product version mismatch",
      async () => {
        await assert.rejects(
          createLocalBackend("0.0.0", connection).files.describe(),
          /interface is from FuseCraft 0\.0\.0.*local service is from FuseCraft/,
        );
      },
    );

    await t.test("file conflicts preserve the external edit", async () => {
      const original = await backend.files.read("counter.pld");
      const external = original.text + "\n/* external change */\n";
      await writeFile(join(project, "counter.pld"), external);
      await assert.rejects(
        backend.files.write("counter.pld", original.text, original.revision),
        /file changed on disk/,
      );
      assert.equal(
        await readFile(join(project, "counter.pld"), "utf8"),
        external,
      );
      const updated = await backend.files.read("counter.pld");
      await backend.files.write("counter.pld", original.text, updated.revision);
    });

    await t.test(
      "compile and simulate expose real diagnostics, pins and waveforms",
      async () => {
        let job = await backend.tools.run("counter.pld", "simulate");
        const deadline = Date.now() + 20000;
        while (job.running && Date.now() < deadline) {
          await delay(25);
          job = await backend.tools.status();
        }
        assert.equal(job.running, false, job.output);
        assert.equal(job.exitCode, 0, job.output);
        assert.equal(job.diagnostics.length, 0, job.output);
        const wave = await backend.tools.waveform(job.waveform);
        assert.equal(wave.count, 20);
        assert.equal(wave.errors.length, 0);
        assert.deepEqual(
          wave.signals
            .find((signal) => signal.name === "count")
            ?.values.slice(0, 4),
          ["0", "1", "2", "2"],
        );
        const design = await backend.tools.design("counter.pld");
        assert.equal(design.pins, 24);
        assert.ok(
          design.assignments.some(
            (pin) => pin.name === "clk" && pin.number === 1,
          ),
        );
        const jedec = await backend.files.read("counter.jed");
        assert.equal(jedec.editable, false);
        assert.ok(jedec.text.includes("QF5892"));
      },
    );
  } finally {
    lines.close();
    if (child.exitCode === null && child.signalCode === null) {
      const exited = once(child, "exit");
      child.kill("SIGTERM");
      await exited;
    }
    await rm(project, { recursive: true, force: true });
  }
});
