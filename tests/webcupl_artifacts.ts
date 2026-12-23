// SPDX-License-Identifier: BSD-2-Clause
// Compare browser artifact readers with the native FuseCraft Web parsers.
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
import {
  parseDesign,
  parseDiagnostics,
  parseWaveform,
} from "../src/webcupl/frontend/src/artifacts.ts";
import { createLocalBackend } from "../src/webcupl/frontend/src/local_backend.ts";

test(
  "browser parsers match the native compiler and waveform viewer",
  { timeout: 45000 },
  async (t) => {
    assert.ok(process.argv[2], "Pass the native webcupl executable");
    const root = fileURLToPath(new URL("../", import.meta.url));
    const version = (
      await readFile(join(root, "CMakeLists.txt"), "utf8")
    ).match(/project\(fusecraft\s+VERSION\s+([0-9.]+)/)?.[1];
    assert.ok(version);
    const directory = await mkdtemp(join(tmpdir(), "webcupl-artifacts-"));
    for (const stem of ["counter", "gates"])
      for (const extension of ["pld", "si"]) {
        const name = `${stem}.${extension}`;
        await copyFile(
          join(root, "doc/help/examples", name),
          join(directory, name),
        );
      }
    const invalidSource =
      "Name P; Device g22v10;\nPin 2 = a; Pin 3 = b; Pin 23 = y;\nPin 5 = Field;\nField f = [Field,b];\ny = f:3;\n";
    await writeFile(join(directory, "field.pld"), invalidSource);
    const specialWave = `#WAVEFORM
#H Name Special;
#F bits = [q04..q00];
#H ORDER: %2, ! bits, pin, q0..q3;
#V 0001 LLLLH0ZZZZ
#V 0002 ZZZZZ1XNXX
#V 0003 *****CLHZ0
#V 0004 XNXXXK0000
#E 0019 H q03
`;
    await writeFile(join(directory, "special.wo"), specialWave);
    const child = spawn(resolve(process.argv[2]), ["--no-browser", directory], {
      stdio: ["ignore", "pipe", "pipe"],
    });
    let stderr = "";
    child.stderr.on("data", (data) => (stderr += data));
    const output = createInterface({ input: child.stdout });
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
        output.on("line", (line) => {
          if (!line.startsWith("http://")) return;
          clearTimeout(timeout);
          resolveAddress(line);
        });
      });
      const url = new URL(address);
      const backend = createLocalBackend(version, {
        url,
        fetch: (path, options) => fetch(new URL(String(path), url), options),
        storage: { getItem: () => null, setItem: () => {} },
        replaceUrl: () => {},
      });
      const run = async (name: string, action: "build" | "simulate") => {
        let job = await backend.tools.run(name, action);
        const deadline = Date.now() + 10000;
        while (job.running && Date.now() < deadline) {
          await delay(10);
          job = await backend.tools.status();
        }
        assert.equal(job.running, false, job.output);
        return job;
      };
      for (const [stem, count] of [
        ["counter", 20],
        ["gates", 4],
      ] as const) {
        await t.test(`${stem} design and waveform`, async () => {
          const job = await run(`${stem}.pld`, "simulate");
          assert.equal(job.exitCode, 0, job.output);
          const source = (await backend.files.read(`${stem}.pld`)).text;
          const sim = (await backend.files.read(`${stem}.sim`)).text;
          const waveform = (await backend.files.read(`${stem}.wo`)).text;
          const nativeDesign = await backend.tools.design(`${stem}.pld`);
          const actualDesign = parseDesign(source, sim, {
            [nativeDesign.device.toLowerCase()]: nativeDesign,
          });
          for (const key of Object.keys(actualDesign) as Array<
            keyof typeof actualDesign
          >)
            assert.deepEqual(
              actualDesign[key],
              nativeDesign[key],
              `${stem} ${key}`,
            );
          const nativeWave = await backend.tools.waveform(`${stem}.wo`);
          assert.deepEqual(
            parseWaveform(`${stem}.wo`, waveform, { source, sim }),
            nativeWave,
          );
          assert.equal(nativeWave.count, count);
          if (stem === "counter") {
            const bus = nativeWave.signals.find(
              (signal) => signal.name === "count",
            );
            assert.deepEqual(bus?.values.slice(0, 4), ["0", "1", "2", "2"]);
            assert.equal(bus?.values.at(-1), "High-Z");
            assert.equal(
              nativeDesign.assignments.find((pin) => pin.name === "oe")
                ?.activeLow,
              true,
            );
          }
        });
      }
      await t.test(
        "ranges, field polarity, mixed states and vector errors",
        async () => {
          const native = await backend.tools.waveform("special.wo");
          const parsed = parseWaveform("special.wo", specialWave);
          assert.deepEqual(parsed, native);
          assert.deepEqual(parsed.signals[0].values, [
            "01",
            "High-Z",
            "*",
            "X",
          ]);
          assert.deepEqual(parsed.errors, [
            { vector: 3, expected: "H", pin: "q03" },
          ]);
        },
      );
      await t.test(
        "compiler diagnostic navigation matches native",
        async () => {
          const job = await run("field.pld", "build");
          assert.equal(job.exitCode, 1, job.output);
          const parsed = parseDiagnostics(
            job.output,
            "field.pld",
            invalidSource,
          );
          assert.deepEqual(parsed, job.diagnostics);
          assert.ok(
            parsed.some((item) => item.code === "0007ca" && item.line > 0),
          );
        },
      );
      await t.test(
        "simulation mismatches retain waveform and source locations",
        async () => {
          const source = (await backend.files.read("counter.si")).text.replace(
            '"0" L',
            '"1" L',
          );
          await writeFile(join(directory, "counter.si"), source);
          const job = await run("counter.pld", "simulate");
          assert.equal(job.exitCode, 1, job.output);
          const parsed = parseDiagnostics(job.output, "counter.si", source);
          assert.deepEqual(parsed, job.diagnostics);
          assert.equal(
            parsed.find((item) => item.code === "0019sa")?.vector,
            1,
          );
          assert.deepEqual(
            parseWaveform(
              "counter.wo",
              (await backend.files.read("counter.wo")).text,
              {
                source: (await backend.files.read("counter.pld")).text,
                sim: (await backend.files.read("counter.sim")).text,
              },
            ),
            await backend.tools.waveform("counter.wo"),
          );
        },
      );
    } finally {
      output.close();
      if (child.exitCode === null && child.signalCode === null) {
        const exited = once(child, "exit");
        child.kill("SIGTERM");
        await exited;
      }
      await rm(directory, { recursive: true, force: true });
    }
  },
);

test("malformed waveform data is reported instead of displaying invented states", () => {
  assert.throws(
    () => parseWaveform("bad.wo", "#WAVEFORM\n#V 0001 0\n"),
    /Missing #H ORDER/,
  );
  assert.throws(
    () => parseWaveform("bad.wo", "#H ORDER: a, b;\n#V 0001 0\n"),
    /expected 2/,
  );
  assert.throws(
    () => parseWaveform("bad.wo", "#H ORDER: a;\n#V 0001 ?\n"),
    /Invalid waveform vector/,
  );
  assert.throws(
    () => parseWaveform("bad.wo", "#H ORDER: a;\n#E 0019 H a\n"),
    /Invalid waveform error/,
  );
});

test("csim notes on header lines and test values are not mismatches", () => {
  const wave = parseWaveform(
    "notes.wo",
    "#WAVEFORM\n#H Name     x;\n#H PartNo   00;\n#E 0025 \n\n#H ORDER: a, b;\n" +
      "#V 0001 0L\n#E 0021 C\n#V 0002 1H\n#E 0019 L b\n",
  );
  assert.equal(wave.count, 2);
  assert.deepEqual(wave.errors, [{ vector: 1, expected: "L", pin: "b" }]);
});

test("source pins and diagnostics retain polarity, ranges and line numbers", () => {
  const design = parseDesign("Device g22v10; Pin [2..5] = ![q3..q0];");
  assert.deepEqual(
    design.assignments.map((pin) => [pin.number, pin.name, pin.activeLow]),
    [
      [5, "q0", true],
      [4, "q1", true],
      [3, "q2", true],
      [2, "q3", true],
    ],
  );
  const source = "/* Device wrong;\nPin 99 = x; */\nDevice wrong;\nPin 99 = x;";
  const diagnostics = parseDiagnostics(
    "[0016ca] device not in library\n[0012cb] pin/node 99 invalid usage: x\n[0028cb] shared term\n",
    "design.pld",
    source,
  );
  assert.deepEqual(
    diagnostics.map((item) => [item.line, item.severity]),
    [
      [3, "Error"],
      [4, "Error"],
      [0, "Warning"],
    ],
  );
});
