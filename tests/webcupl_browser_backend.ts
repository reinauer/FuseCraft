// SPDX-License-Identifier: BSD-2-Clause
import assert from "node:assert/strict";
import test from "node:test";
import { setImmediate as nextTurn } from "node:timers/promises";
import { createBrowserBackend } from "../src/webcupl/frontend/src/browser_backend.ts";
import { BrowserProject } from "../src/webcupl/frontend/src/browser_storage.ts";
import { defaultCompiler } from "../src/webcupl/frontend/src/tool_options.ts";
import type {
  BrowserFile,
  BrowserPersistence,
  StoredBrowserProject,
} from "../src/webcupl/frontend/src/browser_storage.ts";

const encode = (text: string) => new TextEncoder().encode(text);
const source = "Name part; Device g22v10; Pin 2=a; Pin 23=q; q=a;\n";
const sourcePath = "nested/part.pld";
const seed = {
  name: "Browser project",
  files: [
    { path: sourcePath, data: encode(source) },
    { path: "nested/part.si", data: encode("ORDER: a,q;\nVECTORS:\n0L\n1H\n") },
    { path: "nested/part.wo", data: encode("old waveform") },
    { path: "nested/part.jed", data: encode("old fuse map") },
  ],
};

class MemoryStore implements BrowserPersistence {
  record: StoredBrowserProject | null = null;
  afterSave?: (project: StoredBrowserProject) => Promise<void>;
  async load() {
    return structuredClone(this.record);
  }
  async save(project: StoredBrowserProject, expectedGeneration: string | null) {
    if ((this.record?.generation ?? null) !== expectedGeneration)
      throw new Error("The browser project changed");
    this.record = structuredClone(project);
    await this.afterSave?.(structuredClone(project));
  }
}

interface WorkerRequest {
  id: string;
  tool: string;
  args: string[];
  cwd: string;
  files: BrowserFile[];
  sources?: string[];
  top?: string;
}

async function until(
  predicate: () => boolean | Promise<boolean>,
  message: string,
) {
  const deadline = Date.now() + 3000;
  while (!(await predicate())) {
    assert.ok(Date.now() < deadline, message);
    await nextTurn();
  }
}

async function fixture(extraFiles: BrowserFile[] = []) {
  const store = new MemoryStore();
  const project = await BrowserProject.open({
    version: "test-version",
    seed: { ...seed, files: [...seed.files, ...extraFiles] },
    persistence: store,
  });
  const workers: ControlledWorker[] = [];
  class ControlledWorker {
    request!: WorkerRequest;
    terminated = false;
    onmessage?: (event: { data: unknown }) => void;
    onerror?: (event: { message: string }) => void;
    onmessageerror?: () => void;
    constructor() {
      workers.push(this);
    }
    postMessage(request: WorkerRequest) {
      this.request = structuredClone(request);
    }
    terminate() {
      this.terminated = true;
    }
    complete(files: BrowserFile[], status = 0, stdout: string[] = []) {
      this.onmessage?.({
        data: {
          id: this.request.id,
          result: {
            status,
            stdout,
            stderr: [],
            files: structuredClone(files),
          },
        },
      });
    }
  }
  const properties = ["Worker", "document", "fetch"] as const;
  const originals = properties.map((name) =>
    Object.getOwnPropertyDescriptor(globalThis, name),
  );
  Object.defineProperties(globalThis, {
    Worker: { value: ControlledWorker, configurable: true, writable: true },
    document: {
      value: { baseURI: "https://webcupl.test/" },
      configurable: true,
      writable: true,
    },
    fetch: {
      configurable: true,
      writable: true,
      value: async (input: URL) => {
        if (input.href === "https://webcupl.test/wasm/fusecraft.dl")
          return new Response(Uint8Array.from([0, 1, 2, 3]));
        if (input.href === "https://webcupl.test/devices.json")
          return new Response("{}", {
            headers: { "Content-Type": "application/json" },
          });
        if (input.href === "https://webcupl.test/wasm/atf150x_cells.v")
          return new Response("// timing cells");
        if (input.href === "https://webcupl.test/wasm/xc95xl_cells.v")
          return new Response("// XC9500XL timing cells");
        if (input.href === "https://webcupl.test/wasm/lc4k_cells.v")
          return new Response("// ispMACH 4000 timing cells");
        if (input.href === "https://webcupl.test/wasm/fusecraft_timing_checks.v")
          return new Response("// timing checks");
        throw new Error(`Unexpected asset request: ${input}`);
      },
    },
  });
  const backend = createBrowserBackend(project);
  return {
    project,
    store,
    backend,
    workers,
    async cleanup() {
      await backend.tools.stop();
      await nextTurn();
      properties.forEach((name, index) => {
        if (originals[index])
          Object.defineProperty(globalThis, name, originals[index]!);
        else Reflect.deleteProperty(globalThis, name);
      });
    },
  };
}

test("browser backend protects project changes across asynchronous jobs", async (t) => {
  await t.test("simultaneous requests start only one compilation", async () => {
    const f = await fixture();
    try {
      const requests = await Promise.allSettled([
        f.backend.tools.run(sourcePath, "build"),
        f.backend.tools.run(sourcePath, "build"),
      ]);
      assert.equal(
        requests.filter((request) => request.status === "fulfilled").length,
        1,
      );
      const rejected = requests.find(
        (request) => request.status === "rejected",
      );
      assert.ok(rejected && rejected.status === "rejected");
      assert.match(String(rejected.reason), /already running/);
      await until(
        () => f.workers.length > 0,
        "The compiler worker did not start",
      );
      assert.equal(f.workers.length, 1);
      const worker = f.workers[0];
      // The source is below the project root, so compilation must resolve its
      // companion files in that directory while keeping project-relative paths.
      assert.equal(worker.request.cwd, "nested");
      assert.ok(
        worker.request.files.some((file) => file.path === "nested/part.si"),
      );
      worker.complete([
        ...worker.request.files,
        { path: "nested/part.jed", data: encode("new fuse map") },
      ]);
      await until(
        async () => !(await f.backend.tools.status()).running,
        "The compilation did not finish",
      );
      assert.equal((await f.backend.tools.status()).exitCode, 0);
      assert.equal(
        (await f.project.read("nested/part.jed")).text,
        "new fuse map",
      );
      assert.equal(worker.terminated, true);
      assert.equal(f.workers.length, 1);
    } finally {
      await f.cleanup();
    }
  });

  await t.test(
    "stopping a worker prevents late results from publishing",
    async () => {
      const f = await fixture();
      try {
        const before = await f.project.snapshot();
        await f.backend.tools.run(sourcePath, "simulate");
        await until(
          () => f.workers.length === 1,
          "The compiler worker did not start",
        );
        const worker = f.workers[0];
        const stopped = await f.backend.tools.stop();
        assert.equal(stopped.cancelled, true);
        assert.equal(stopped.running, false);
        assert.equal(worker.terminated, true);
        // Deliver a queued response even though terminate() was called.
        worker.complete([
          ...worker.request.files,
          { path: "nested/part.jed", data: encode("late fuse map") },
        ]);
        await nextTurn();
        await nextTurn();
        assert.deepEqual(await f.project.snapshot(), before);
        assert.equal((await f.backend.tools.status()).exitCode, -1);
        assert.equal(
          f.workers.length,
          1,
          "A cancelled build must not start simulation",
        );
      } finally {
        await f.cleanup();
      }
    },
  );

  await t.test(
    "a source saved at the phase boundary invalidates simulation results",
    async () => {
      const f = await fixture();
      try {
        const secondTab = await BrowserProject.open({
          version: "test-version",
          seed,
          persistence: f.store,
        });
        const updatedSource = source + "/* saved in another tab */\n";
        let edited = false;
        f.store.afterSave = async (committed) => {
          if (!committed.files.some((file) => file.path === "nested/part.abs"))
            return;
          f.store.afterSave = undefined;
          // Commit an independent edit after compilation was saved but before
          // its publish promise returns to the simulator orchestration.
          const original = await secondTab.read(sourcePath);
          await secondTab.write(sourcePath, updatedSource, original.revision);
          edited = true;
        };
        await f.backend.tools.run(sourcePath, "simulate");
        await until(
          () => f.workers.length === 1,
          "The compiler worker did not start",
        );
        const compiler = f.workers[0];
        compiler.complete([
          ...compiler.request.files,
          { path: "nested/part.abs", data: Uint8Array.from([1, 2, 3]) },
          { path: "nested/part.sim", data: encode("%END\n") },
        ]);
        await until(
          () => f.workers.length === 2,
          "The simulator worker did not start",
        );
        assert.equal(edited, true);
        const simulator = f.workers[1];
        simulator.complete([
          ...simulator.request.files,
          {
            path: "nested/part.wo",
            data: encode("waveforms for the old source"),
          },
          {
            path: "nested/part.so",
            data: encode("results for the old source"),
          },
        ]);
        await until(
          async () => !(await f.backend.tools.status()).running,
          "The simulation did not finish",
        );
        const job = await f.backend.tools.status();
        assert.equal(job.exitCode, -1);
        assert.match(job.output, /project changed/);
        assert.equal(job.waveform, "");
        assert.equal((await f.project.read(sourcePath)).text, updatedSource);
        const paths = (await f.project.snapshot()).files.map(
          (file) => file.path,
        );
        assert.ok(
          !paths.includes("nested/part.wo"),
          "Old or stale waveforms must not be offered",
        );
        assert.ok(
          !paths.includes("nested/part.so"),
          "Stale simulation results must not be published",
        );
        assert.ok(f.workers.every((worker) => worker.terminated));
      } finally {
        await f.cleanup();
      }
    },
  );
});

test("browser tool controls preserve inputs and report proof outcomes", async (t) => {
  await t.test("compiler options reach the existing entry point", async () => {
    const f = await fixture();
    try {
      await f.backend.tools.run(sourcePath, "build", {
        compiler: {
          ...defaultCompiler,
          minimization: 2,
          edif: true,
          keepXor: true,
        },
      });
      await until(() => f.workers.length === 1, "The compiler did not start");
      const worker = f.workers[0];
      assert.deepEqual(worker.request.args, [
        "-jalxn",
        "-m2",
        "-kx",
        "-t",
        "part.pld",
      ]);
      worker.complete(worker.request.files);
      await until(
        async () => !(await f.backend.tools.status()).running,
        "The build did not finish",
      );
    } finally {
      await f.cleanup();
    }
  });

  await t.test(
    "JEDEC simulation skips compilation and preserves the fuse map",
    async () => {
      const f = await fixture([
        { path: "other.jed", data: encode("other fuse map") },
      ]);
      try {
        await f.backend.tools.run("nested/part.jed", "jedec");
        await until(
          () => f.workers.length === 1,
          "The simulator did not start",
        );
        const worker = f.workers[0];
        assert.equal(worker.request.tool, "csim");
        assert.equal(worker.request.cwd, "nested");
        assert.deepEqual(worker.request.args, ["-flnw", "part.jed"]);
        assert.ok(
          worker.request.files.some((file) => file.path === "nested/part.jed"),
        );
        assert.ok(
          !worker.request.files.some((file) => file.path === "nested/part.wo"),
        );
        worker.complete([
          ...worker.request.files.filter((file) => !file.path.endsWith(".jed")),
          { path: "nested/part.jed", data: encode("changed fuse map") },
          { path: "other.jed", data: encode("unrelated changed fuse map") },
          { path: "nested/part.wo", data: encode("current waveform") },
          { path: "nested/part.so", data: encode("current report") },
        ]);
        await until(
          async () => !(await f.backend.tools.status()).running,
          "The simulation did not finish",
        );
        assert.equal(
          (await f.backend.tools.status()).waveform,
          "nested/part.wo",
        );
        assert.equal(
          (await f.project.read("nested/part.jed")).text,
          "old fuse map",
        );
        assert.equal(
          (await f.project.read("other.jed")).text,
          "other fuse map",
        );
        assert.equal(
          (await f.project.read("nested/part.wo")).text,
          "current waveform",
        );
        assert.equal(f.workers.length, 1);
      } finally {
        await f.cleanup();
      }
    },
  );

  await t.test(
    "equivalence keeps all three outcomes and never publishes",
    async () => {
      const f = await fixture([
        { path: "reference/part.jed", data: encode("reference fuse map") },
      ]);
      try {
        const original = await f.project.snapshot();
        for (const status of [0, 1, 2]) {
          await f.backend.tools.run("nested/part.jed", "compare", {
            reference: "reference/part.jed",
            device: "g22v10",
            sequential: true,
            maxInputs: 12,
            maxStates: 100,
            maxTransitions: 5000,
          });
          await until(
            () => f.workers.length === status + 1,
            "The comparer did not start",
          );
          const worker = f.workers[status];
          assert.equal(worker.request.tool, "jedcompare");
          assert.equal(worker.request.cwd, "");
          assert.deepEqual(worker.request.args, [
            "-d",
            "g22v10",
            "--sequential",
            "--max-inputs",
            "12",
            "--max-states",
            "100",
            "--max-transitions",
            "5000",
            "--",
            "nested/part.jed",
            "reference/part.jed",
          ]);
          worker.complete(
            [{ path: "new.jed", data: encode("must not be published") }],
            status,
          );
          await until(
            async () => !(await f.backend.tools.status()).running,
            "The comparison did not finish",
          );
          assert.equal((await f.backend.tools.status()).exitCode, status);
          assert.equal((await f.backend.tools.status()).waveform, "");
          assert.deepEqual(await f.project.snapshot(), original);
        }
      } finally {
        await f.cleanup();
      }
    },
  );

  await t.test("a save during comparison invalidates its result", async () => {
    const f = await fixture();
    try {
      await f.backend.tools.run("nested/part.jed", "compare", {
        reference: "nested/part.jed",
      });
      await until(() => f.workers.length === 1, "The comparer did not start");
      const document = await f.project.read(sourcePath);
      await f.project.write(
        sourcePath,
        source + "/* changed */",
        document.revision,
      );
      f.workers[0].complete(f.workers[0].request.files);
      await until(
        async () => !(await f.backend.tools.status()).running,
        "The comparison did not finish",
      );
      const job = await f.backend.tools.status();
      assert.equal(job.exitCode, -1);
      assert.match(job.output, /project changed during comparison/);
      assert.equal(
        (await f.project.read(sourcePath)).text,
        source + "/* changed */",
      );
    } finally {
      await f.cleanup();
    }
  });

  await t.test(
    "invalid reference paths and options never start a worker",
    async () => {
      const f = await fixture();
      try {
        for (const reference of [
          "missing.jed",
          "../outside.jed",
          sourcePath,
          "",
        ])
          await assert.rejects(
            f.backend.tools.run("nested/part.jed", "compare", { reference }),
            /existing reference JEDEC/,
          );
        await assert.rejects(
          f.backend.tools.run(sourcePath, "build", {
            compiler: { ...defaultCompiler, minimization: 5 },
          }),
          /minimization/,
        );
        await assert.rejects(
          f.backend.tools.run(sourcePath, "jedec"),
          /Select a JEDEC/,
        );
        assert.equal(f.workers.length, 0);
      } finally {
        await f.cleanup();
      }
    },
  );
});

test("timing simulation publishes only a complete isolated result", async (t) => {
  async function start() {
    const f = await fixture();
    const before = await f.project.snapshot();
    await f.backend.tools.run(sourcePath, "timing", { vectorPeriodPs: 200000 });
    await until(() => f.workers.length === 1, "Timing compiler did not start");
    const compiled = [
      ...f.workers[0].request.files,
      {
        path: "nested/part.fit",
        data: encode("fit1504 -i part.tt2 -CUPL -dev P1504C44\n"),
      },
      { path: "nested/part.tt2", data: encode("PLA") },
      { path: "nested/part.jed", data: encode("new fuse map") },
    ];
    f.workers[0].complete(compiled);
    await until(() => f.workers.length === 2, "Timing fitter did not start");
    assert.deepEqual(await f.project.snapshot(), before);
    assert.equal(f.workers[1].request.tool, "fit1504");
    assert.deepEqual(f.workers[1].request.args.slice(-6), [
      "-str",
      "timing_netlist",
      "ON",
      "-str",
      "timing_report",
      "ON",
    ]);
    f.workers[1].complete([
      ...compiled,
      {
        path: "nested/part.vo",
        data: encode("module part(a,q); input a; output q; endmodule"),
      },
      { path: "nested/part.sdo", data: encode("SDF") },
    ]);
    await until(() => f.workers.length === 3, "Timing simulator did not start");
    assert.deepEqual(await f.project.snapshot(), before);
    assert.equal(f.workers[2].request.tool, "timing");
    assert.equal(f.workers[2].request.top, "fusecraft_tb");
    assert.equal(f.workers[2].request.sources?.length, 3);
    const bench = f.workers[2].request.files.find((file) =>
      file.path.endsWith("timing_tb.v"),
    );
    assert.ok(bench);
    assert.ok(new TextDecoder().decode(bench.data).includes("#50000;"));
    return { f, before };
  }
  await t.test(
    "success opens its VCD and keeps helper sources private",
    async () => {
      const { f } = await start();
      try {
        f.workers[2].complete(
          [{ path: "nested/part.timing.vcd", data: encode("recording") }],
          0,
          ["FUSECRAFT_TIMING_COMPLETE"],
        );
        await until(
          async () => !(await f.backend.tools.status()).running,
          "Timing job did not finish",
        );
        assert.equal(
          (await f.backend.tools.status()).waveform,
          "nested/part.timing.vcd",
        );
        assert.equal(
          (await f.project.read("nested/part.jed")).text,
          "new fuse map",
        );
        assert.ok(
          !(await f.project.snapshot()).files.some((file) =>
            file.path.includes("__fusecraft_"),
          ),
        );
      } finally {
        await f.cleanup();
      }
    },
  );
  await t.test(
    "incomplete simulation leaves previous artifacts untouched",
    async () => {
      const { f, before } = await start();
      try {
        f.workers[2].complete([
          { path: "nested/part.timing.vcd", data: encode("truncated") },
        ]);
        await until(
          async () => !(await f.backend.tools.status()).running,
          "Timing job did not stop",
        );
        assert.notEqual((await f.backend.tools.status()).exitCode, 0);
        assert.deepEqual(await f.project.snapshot(), before);
      } finally {
        await f.cleanup();
      }
    },
  );
  await t.test(
    "cancellation does not publish completed compilation",
    async () => {
      const { f, before } = await start();
      try {
        await f.backend.tools.stop();
        f.workers[2].complete(
          [{ path: "nested/part.timing.vcd", data: encode("late") }],
          0,
          ["FUSECRAFT_TIMING_COMPLETE"],
        );
        await nextTurn();
        assert.deepEqual(await f.project.snapshot(), before);
      } finally {
        await f.cleanup();
      }
    },
  );
});

test("timing compiler failure retains clickable diagnostics and previous outputs", async () => {
  const f = await fixture();
  try {
    const original = await f.project.read(sourcePath);
    await f.project.write(
      sourcePath,
      source.replace("; Device", ";\nDevice"),
      original.revision,
    );
    const before = await f.project.snapshot();
    await f.backend.tools.run(sourcePath, "timing");
    await until(() => f.workers.length === 1, "Compiler did not start");
    f.workers[0].complete([], 1, ["[0016ca] device not in library"]);
    await until(
      async () => !(await f.backend.tools.status()).running,
      "Failed compilation did not stop",
    );
    const job = await f.backend.tools.status();
    assert.equal(job.diagnostics.length, 1);
    assert.equal(job.diagnostics[0].file, sourcePath);
    assert.equal(job.diagnostics[0].line, 2);
    assert.deepEqual(await f.project.snapshot(), before);
    assert.equal(f.workers.length, 1);
  } finally {
    await f.cleanup();
  }
});

test("XC9500XL timing uses its fitter and cell library", async () => {
  const f = await fixture();
  try {
    await f.backend.tools.run(sourcePath, "timing");
    await until(() => f.workers.length === 1, "Compiler did not start");
    const compiled = [
      ...f.workers[0].request.files,
      {
        path: "nested/part.fit",
        data: encode(
          "xc95fit fit report\nDesign: part.tt2\nDevice: XC9536XL-PC44\n",
        ),
      },
      {
        path: "nested/part.tt2",
        data: encode("#$ PROPERTY xilinx Verilog_sim = OFF"),
      },
    ];
    f.workers[0].complete(compiled);
    await until(() => f.workers.length === 2, "XC9500XL fitter did not start");
    assert.equal(f.workers[1].request.tool, "xc95fit");
    assert.deepEqual(f.workers[1].request.args, [
      "part.tt2",
      "-p",
      "XC9536XL-PC44",
      "-str",
      "Verilog_sim",
      "sdf",
      "-str",
      "timing_report",
      "ON",
    ]);
    f.workers[1].complete([
      ...compiled,
      {
        path: "nested/part.vo",
        data: encode("module part(a,q); input a; output q; endmodule"),
      },
      { path: "nested/part.sdo", data: encode("SDF") },
    ]);
    await until(
      () => f.workers.length === 3,
      "XC9500XL simulator did not start",
    );
    const cells = f.workers[2].request.files.find((file) =>
      file.path.endsWith("timing_cells.v"),
    );
    assert.equal(
      new TextDecoder().decode(cells!.data),
      "// XC9500XL timing cells",
    );
    f.workers[2].complete(
      [{ path: "nested/part.timing.vcd", data: encode("recording") }],
      0,
      ["FUSECRAFT_TIMING_COMPLETE"],
    );
    await until(
      async () => !(await f.backend.tools.status()).running,
      "Simulation did not finish",
    );
    assert.equal(
      (await f.backend.tools.status()).waveform,
      "nested/part.timing.vcd",
    );
  } finally {
    await f.cleanup();
  }
});

test("ispMACH 4000 timing refits the PLA with its options and uses the lc4k cells", async () => {
  const f = await fixture();
  try {
    // A preload vector: machfitr's netlist gets the preload tasks.
    const vectors = await f.project.read("nested/part.si");
    await f.project.write("nested/part.si", "ORDER: a,q;\nVECTORS:\nP1\n0H\n", vectors.revision);
    await f.backend.tools.run(sourcePath, "timing");
    await until(() => f.workers.length === 1, "Compiler did not start");
    const compiled = [
      ...f.workers[0].request.files,
      {
        path: "nested/part.fit",
        data: encode("Design part fitted to lc4032v-tq44 (LC4032V-T44)\n"),
      },
      {
        path: "nested/part.pla",
        data: encode(
          "#$ PROPERTY lattice tPD = 7.5;\n#$ PROPERTY lattice TIMER_DIV = 128;\n" +
            "#$ PROPERTY lattice timing_netlist = off;\n.i 1\n",
        ),
      },
    ];
    f.workers[0].complete(compiled);
    await until(() => f.workers.length === 2, "machfitr did not start");
    assert.equal(f.workers[1].request.tool, "machfitr");
    assert.deepEqual(f.workers[1].request.args, [
      "part.pla",
      "-str",
      "tPD",
      "7.5",
      "-str",
      "Verilog_sim",
      "sdf",
      "-str",
      "timing_report",
      "ON",
    ]);
    const fitted =
      "module part(a,q); input a; output q;\n" +
      "    lc4k_dff #(.INIT(1'b0)) A13$reg (.d(a), .clk(a), .ce(1'b1), .ar(1'b0), .ap(1'b0), .q(A13$reg_o));\n" +
      "    lc4k_obuf #(.OD(1'b0)) P14$obuf (.i(A13$reg_o), .oe(1'b1), .pad(q));\nendmodule\n";
    f.workers[1].complete([
      ...compiled,
      { path: "nested/part.vo", data: encode(fitted) },
      { path: "nested/part.sdo", data: encode("SDF") },
    ]);
    await until(() => f.workers.length === 3, "ispMACH 4000 simulator did not start");
    const simulated = (path: string) =>
      new TextDecoder().decode(
        f.workers[2].request.files.find((file) => file.path === path)!.data,
      );
    assert.match(simulated("nested/part.vo"), /\/\/ FUSECRAFT_PRELOAD 14 q\n/);
    assert.match(simulated("nested/part.vo"), /14: fusecraft\$hold\$A13\$reg = value;/);
    const bench = f.workers[2].request.files.find((file) => file.path.endsWith("timing_tb.v"));
    assert.match(new TextDecoder().decode(bench!.data), /\.fusecraft\$preload\(14, 1'b1\);/);
    const cells = f.workers[2].request.files.find((file) =>
      file.path.endsWith("timing_cells.v"),
    );
    assert.equal(
      new TextDecoder().decode(cells!.data),
      "// ispMACH 4000 timing cells",
    );
    f.workers[2].complete(
      [{ path: "nested/part.timing.vcd", data: encode("recording") }],
      0,
      ["FUSECRAFT_TIMING_COMPLETE"],
    );
    await until(
      async () => !(await f.backend.tools.status()).running,
      "Simulation did not finish",
    );
    assert.equal(
      (await f.backend.tools.status()).waveform,
      "nested/part.timing.vcd",
    );
    // The project keeps the netlist as machfitr wrote it.
    assert.equal((await f.project.read("nested/part.vo")).text, fitted);
  } finally {
    await f.cleanup();
  }
});

test("completed timing violations retain recordings and clickable vector diagnostics", async () => {
  const f = await fixture();
  try {
    await f.backend.tools.run(sourcePath, "timing", { vectorPeriodPs: 1000 });
    await until(() => f.workers.length === 1, "Compiler did not start");
    const compiled = [
      ...f.workers[0].request.files,
      {
        path: "nested/part.fit",
        data: encode("fit1504 -i part.tt2 -CUPL -dev P1504C44\n"),
      },
      { path: "nested/part.tt2", data: encode("PLA") },
    ];
    f.workers[0].complete(compiled);
    await until(() => f.workers.length === 2, "Fitter did not start");
    f.workers[1].complete([
      ...compiled,
      {
        path: "nested/part.vo",
        data: encode("module part(a,q); input a; output q; endmodule"),
      },
      { path: "nested/part.sdo", data: encode("SDF") },
    ]);
    await until(() => f.workers.length === 3, "Simulator did not start");
    f.workers[2].complete(
      [{ path: "nested/part.timing.vcd", data: encode("recording") }],
      0,
      [
        "FUSECRAFT_TIMING_VIOLATION\t1250\tfusecraft_tb.__fusecraft_dut.MC3$ff\tsetup\td\t1000\t500",
        "FUSECRAFT_TIMING_COMPLETE",
      ],
    );
    await until(
      async () => !(await f.backend.tools.status()).running,
      "Simulation did not finish",
    );
    const job = await f.backend.tools.status();
    assert.equal(job.exitCode, 1);
    assert.equal(job.waveform, "nested/part.timing.vcd");
    assert.equal(job.diagnostics[0].file, "nested/part.si");
    assert.equal(job.diagnostics[0].line, 4);
    assert.equal(job.diagnostics[0].vector, 2);
    assert.equal(job.diagnostics[0].code, "timing-setup");
    assert.equal((await f.project.read(job.waveform)).text, "recording");
    assert.ok(
      !(await f.project.snapshot()).files.some((file) =>
        file.path.endsWith("fusecraft_timing_checks.v"),
      ),
    );
  } finally {
    await f.cleanup();
  }
});

for (const [extension, language] of [
  ["v", "verilog"],
  ["vhd", "vhdl"],
])
  test(`${language} builds route through synthesis and invalidate pin labels after settings change`, async () => {
    const { defaultVerilogFiles } =
      await import("../src/webcupl/wasm/verilog_project.mjs");
    const { verilogDiagnostics } =
      await import("../src/webcupl/frontend/src/browser_backend.ts");
    const rtlFiles = defaultVerilogFiles(`nested/rtl.${extension}`).map(
      ({ path, text }) => ({ path, data: encode(text) }),
    );
    const f = await fixture(rtlFiles);
    try {
      await f.backend.tools.run(`nested/rtl.${extension}`, "build");
      await until(() => f.workers.length === 1, "RTL synthesis did not start");
      assert.equal(f.workers[0].request.tool, language);
      assert.equal(
        (f.workers[0].request as WorkerRequest & { source: string }).source,
        `nested/rtl.${extension}`,
      );
      assert.ok(!f.workers[0].request.args.includes(`rtl.${extension}`));
      f.workers[0].complete([
        ...f.workers[0].request.files,
        {
          path: "nested/rtl.synth",
          data: encode("Device g22v10; Pin 1=v0; Pin 23=v2; v2.d=v0;"),
        },
        {
          path: "nested/rtl.rtlmap",
          data: encode(
            JSON.stringify({
              device: "g22v10",
              signals: [
                { name: "clk", symbol: "v0", pin: 1, direction: "input" },
                {
                  name: "count[0]",
                  symbol: "v2",
                  pin: 23,
                  direction: "output",
                },
              ],
            }),
          ),
        },
        { path: "nested/rtl.jed", data: encode("fuses") },
      ]);
      await until(
        async () => !(await f.backend.tools.status()).running,
        "RTL compilation did not complete",
      );
      assert.equal((await f.backend.tools.status()).exitCode, 0);
      assert.deepEqual(
        (
          await f.backend.tools.design(`nested/rtl.${extension}`)
        ).assignments.map((pin) => pin.name),
        ["clk", "count[0]"],
      );
      const pins = await f.project.read("nested/rtl.pins");
      await f.project.write(
        "nested/rtl.pins",
        pins.text.replace("23", "22"),
        pins.revision,
      );
      assert.deepEqual(
        (await f.backend.tools.design(`nested/rtl.${extension}`)).assignments,
        [],
      );
      const diagnostics = verilogDiagnostics(
        "/project/folder%20with%20spaces/rtl.sv:7.3-6: ERROR: unexpected token\n/project/leaf.vh:2: Include file missing\n",
      );
      assert.equal(diagnostics[0].file, "folder with spaces/rtl.sv");
      assert.equal(diagnostics[0].line, 7);
      assert.equal(diagnostics[0].column, 3);
      assert.equal(diagnostics[1].file, "leaf.vh");
      const vhdlDiagnostics = verilogDiagnostics(
        "/project/folder with spaces/helper.vhdl:7:13: no declaration for missing\n",
      );
      assert.equal(vhdlDiagnostics[0].file, "folder with spaces/helper.vhdl");
      assert.equal(vhdlDiagnostics[0].line, 7);
      assert.equal(vhdlDiagnostics[0].column, 13);
      assert.equal(vhdlDiagnostics[0].code, "vhdl");
      const note = verilogDiagnostics(
        "/project/logic.vhd:4:5:note: synthesized ROM",
      )[0];
      assert.equal(note.severity, "Note");
      assert.equal(note.message, "synthesized ROM");
      assert.equal(
        verilogDiagnostics("/project/literal%20name.vhd:2:3: error")[0].file,
        "literal%20name.vhd",
      );
    } finally {
      await f.cleanup();
    }
  });

test("ABEL-HDL builds compile their module and read pins from its CUPL translation", async () => {
  const { translatedDiagnostics } =
    await import("../src/webcupl/frontend/src/browser_backend.ts");
  const { designStem } = await import("../src/webcupl/wasm/verilog_project.mjs");
  assert.equal(designStem("nested/gates.abl"), "nested/gates");
  assert.equal(designStem("nested/gates.PDS"), "nested/gates");
  const module =
    "module gates\ngates device 'P16V8';\na, b pin 2, 3;\ny pin 19 istype 'com';\nequations\ny = a & b;\nend\n";
  const f = await fixture([{ path: "nested/gates.abl", data: encode(module) }]);
  try {
    await f.backend.tools.run("nested/gates.abl", "build");
    await until(() => f.workers.length === 1, "ABEL-HDL build did not start");
    assert.equal(f.workers[0].request.tool, "cupl");
    assert.ok(f.workers[0].request.args.includes("gates.abl"));
    f.workers[0].complete([
      ...f.workers[0].request.files,
      {
        path: "nested/gates.synth",
        data: encode("Name gates;\nDevice g16v8;\nPIN 2 = a;\nPIN 3 = b;\nPIN 19 = y;\ny = a & b;\n"),
      },
      { path: "nested/gates.jed", data: encode("fuses") },
    ]);
    await until(
      async () => !(await f.backend.tools.status()).running,
      "ABEL-HDL build did not complete",
    );
    assert.equal((await f.backend.tools.status()).exitCode, 0);
    const design = await f.backend.tools.design("nested/gates.abl");
    assert.deepEqual(
      design.assignments.map((pin) => [pin.number, pin.name]),
      [
        [2, "a"],
        [3, "b"],
        [19, "y"],
      ],
    );

    await f.backend.tools.run("nested/gates.abl", "build");
    await until(() => f.workers.length === 2, "second ABEL-HDL build did not start");
    f.workers[1].complete(f.workers[1].request.files, 1, [
      "gates.abl:6: error: c is not declared",
      "ABEL-HDL: 1 error.",
    ]);
    await until(
      async () => !(await f.backend.tools.status()).running,
      "failed ABEL-HDL build did not complete",
    );
    const failed = await f.backend.tools.status();
    assert.equal(failed.exitCode, 1);
    assert.deepEqual(
      failed.diagnostics.map((d) => [d.file, d.line, d.severity, d.message]),
      [["nested/gates.abl", 6, "Error", "c is not declared"]],
    );
  } finally {
    await f.cleanup();
  }
  const palasm = translatedDiagnostics(
    "decoder.pds:12:5: error: 'C' is not declared\n/project/logic/decoder.pds:20: warning: not translated\n",
    "logic/decoder.pds",
  );
  assert.deepEqual(
    palasm.map((d) => [d.file, d.line, d.column, d.severity, d.code]),
    [
      ["logic/decoder.pds", 12, 5, "Error", "palasm"],
      ["logic/decoder.pds", 20, 1, "Warning", "palasm"],
    ],
  );
});

test("the New Project and New Simulation generators run cupl in a worker of their own", async () => {
  const f = await fixture();
  try {
    const pending = f.backend.tools.generate([
      { kind: "design", input: "name=Gate\n", print: "source" },
      { kind: "design", input: "name=Gate\nfile=gate\n", write: true },
      { kind: "simulation", fromPld: true, input: source, print: "spec" },
    ]);
    await until(() => f.workers.length > 0, "The generator worker did not start");
    const worker = f.workers[0];
    const request = worker.request as unknown as {
      id: string;
      tool: string;
      library: Uint8Array;
      requests: { args: string[]; input: string }[];
    };
    assert.equal(request.tool, "generate");
    assert.deepEqual(Array.from(request.library), [0, 1, 2, 3]);
    assert.deepEqual(
      request.requests.map((run) => run.args),
      [
        ["--new-design", "-", "-u", "/library/fusecraft.dl", "--print", "source"],
        ["--new-design", "-", "-u", "/library/fusecraft.dl", "--output-dir", "."],
        ["--new-simulation", "--from-pld", "-", "-u", "/library/fusecraft.dl", "--print", "spec"],
      ],
    );
    assert.equal(request.requests[2].input, source);
    // A running job neither blocks nor stops the generator.
    assert.equal((await f.backend.tools.status()).running, false);
    worker.onmessage?.({
      data: {
        id: request.id,
        result: [
          { status: 0, stdout: ["Name Gate;", ""], stderr: [], files: [] },
          {
            status: 0,
            stdout: [],
            stderr: [],
            files: [{ path: "gate.pld", data: Uint8Array.from([0x63, 0x61, 0x66, 0xe9]) }],
          },
          { status: 1, stdout: [], stderr: ["cupl: cannot read -"], files: [] },
        ],
      },
    });
    const results = await pending;
    assert.deepEqual(results, [
      { status: 0, output: "Name Gate;\n\n", errors: "", files: [] },
      { status: 0, output: "", errors: "", files: [{ path: "gate.pld", text: "café" }] },
      { status: 1, output: "", errors: "cupl: cannot read -\n", files: [] },
    ]);
    assert.equal(worker.terminated, true);
    await assert.rejects(
      f.backend.tools.generate([{ kind: "design", input: "", fromPld: true }]),
      /Unknown generator request/,
    );
    assert.deepEqual(await f.backend.tools.devices(), []);
  } finally {
    await f.cleanup();
  }
});
