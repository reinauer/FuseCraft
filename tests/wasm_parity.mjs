// SPDX-License-Identifier: BSD-2-Clause
// Compare browser tool modules with the native compiler and simulator.
import assert from "node:assert/strict";
import { spawnSync } from "node:child_process";
import {
  mkdir,
  mkdtemp,
  readFile,
  readdir,
  rm,
  writeFile,
} from "node:fs/promises";
import { tmpdir } from "node:os";
import { dirname, join, resolve } from "node:path";
import { fileURLToPath, pathToFileURL } from "node:url";

assert.ok(
  process.argv.length >= 4 && process.argv.length <= 5,
  "Usage: node tests/wasm_parity.mjs native-bin-dir wasm-bin-dir [fixtures.json]",
);
const nativeBin = resolve(process.argv[2]);
const wasmBin = resolve(process.argv[3]);
const root = fileURLToPath(new URL("../", import.meta.url));
const nativeLibrary = resolve(nativeBin, "../share/fusecraft/fusecraft.dl");
const library = await readFile(join(wasmBin, "fusecraft.dl"));
assert.ok(
  library.equals(await readFile(nativeLibrary)),
  "Native and WebAssembly builds must use the same device library",
);
const { runTool } = await import(pathToFileURL(join(wasmBin, "run.mjs")));
const { availableFitters } = await import(
  pathToFileURL(join(wasmBin, "fitters.mjs"))
);
const epoch = 1767225600;
const temporary = await mkdtemp(join(tmpdir(), "fusecraft-wasm-parity-"));
const artifacts = ["abs", "doc", "jed", "lst", "sim", "so", "wo"];
const cases = [];
const fixtures = new WeakMap();
let invocation = 0;

async function collectFiles(directory, prefix = "") {
  const files = [];
  for (const entry of await readdir(directory, { withFileTypes: true })) {
    const path = prefix + entry.name;
    if (entry.isDirectory()) {
      files.push(
        ...(await collectFiles(join(directory, entry.name), path + "/")),
      );
    } else if (entry.isFile()) {
      files.push({ path, data: await readFile(join(directory, entry.name)) });
    }
  }
  return files;
}

async function runNative(tool, args, files, options = {}) {
  const directory = join(temporary, String(++invocation));
  const workingDirectory = join(directory, options.cwd ?? "");
  await mkdir(workingDirectory, { recursive: true });
  for (const file of files) {
    const target = join(directory, file.path);
    await mkdir(dirname(target), { recursive: true });
    await writeFile(target, file.data);
  }
  const env = {
    ...process.env,
    FUSECRAFT_SHARE: dirname(nativeLibrary),
    SOURCE_DATE_EPOCH: String(epoch),
    FUSECRAFT_FIT150X_MODE: options.fitterMode ?? "legacy",
    TZ: "UTC",
  };
  delete env.LIBCUPL;
  delete env.FITTERDIR;
  delete env.FUSECRAFT_FITTERS;
  const result = spawnSync(
    join(nativeBin, tool + (process.platform === "win32" ? ".exe" : "")),
    args,
    { cwd: workingDirectory, env, encoding: "utf8", timeout: 30000 },
  );
  assert.ifError(result.error);
  assert.equal(result.signal, null, `${tool} terminated by ${result.signal}`);
  return {
    status: result.status,
    stdout: result.stdout.split(/\r?\n/),
    stderr: result.stderr.split(/\r?\n/),
    files: await collectFiles(directory),
  };
}

function output(result) {
  return [...result.stdout, ...result.stderr].join("\n");
}

function file(result, path) {
  const found = result.files.find((entry) => entry.path === path);
  assert.ok(found, `Missing output ${path}\n${output(result)}`);
  return Buffer.from(found.data);
}

function normalizeFitterTiming(bytes) {
  // report.c records measured wall time, independently of SOURCE_DATE_EPOCH.
  // Latin-1 round-tripping leaves every byte outside this exact footer intact.
  return Buffer.from(
    bytes
      .toString("latin1")
      .replace(
        /^(FIT150[248] completed in )\d+\.\d{2}( seconds)(\r?)$/gm,
        "$1<elapsed>$2$3",
      ),
    "latin1",
  );
}

function compareArtifacts(native, wasm, name, extensions = artifacts) {
  for (const extension of extensions) {
    const path = `${name}.${extension}`;
    const expected = file(native, path);
    const actual = file(wasm, path);
    const expectedBytes =
      extension === "fit" ? normalizeFitterTiming(expected) : expected;
    const actualBytes =
      extension === "fit" ? normalizeFitterTiming(actual) : actual;
    const difference = expectedBytes.findIndex(
      (value, offset) => value !== actualBytes[offset],
    );
    assert.ok(
      expectedBytes.equals(actualBytes),
      `Native/WebAssembly output differs: ${path}, byte ${difference}\n` +
        `native: ${JSON.stringify(expectedBytes.subarray(Math.max(0, difference - 60), difference + 100).toString())}\n` +
        `wasm: ${JSON.stringify(actualBytes.subarray(Math.max(0, difference - 60), difference + 100).toString())}`,
    );
    const fixture = fixtures.get(native);
    if (fixture && extension === "fit")
      fixture.expected.normalizedFitTiming = true;
    if (
      fixture &&
      !fixture.expected.files.some((entry) => entry.path === path)
    ) {
      fixture.expected.files.push({ path, data: expected.toString("base64") });
    }
  }
}

async function runPair(tool, args, files, status = 0, options = {}) {
  const native = await runNative(tool, args, files.native ?? files, options);
  const wasm = await runTool({
    tool,
    args,
    files: files.wasm ?? files,
    library,
    epoch,
    ...options,
  });
  for (const [label, result] of Object.entries({ native, wasm })) {
    assert.equal(result.status, status, `${label} ${tool}:\n${output(result)}`);
  }
  const fixture = {
    label: `${tool} ${args.join(" ")} (${cases.length + 1})`,
    tool,
    args,
    epoch,
    ...options,
    files: (files.native ?? files).map(({ path, data }) => ({
      path,
      data: Buffer.from(data).toString("base64"),
    })),
    expected: { status, files: [] },
  };
  cases.push(fixture);
  fixtures.set(native, fixture);
  return { native, wasm };
}

function inputs(pair) {
  return { native: pair.native.files, wasm: pair.wasm.files };
}

async function example(name) {
  return Promise.all(
    ["pld", "si"].map(async (extension) => ({
      path: `${name}.${extension}`,
      data: await readFile(
        join(root, "doc/help/examples", `${name}.${extension}`),
      ),
    })),
  );
}

function atfExample(part, registered, cwd = "") {
  const prefix = cwd ? `${cwd}/` : "";
  const packagePins = part === 1508 ? 84 : 44;
  const vectors = registered
    ? ["00L", "C1H", "C0L", "01L", "C1H"]
    : ["00L", "01H", "10L", "11H"];
  return {
    vectors,
    files: [
      {
        path: `${prefix}part.pld`,
        data: Buffer.from(
          `Name part; Device f${part}plcc${packagePins};\n` +
            "Pin 2=a; Pin 1=clk; Pin 4=q;\n" +
            (registered ? "q.d=a; q.ck=clk;\n" : "q=a;\n"),
        ),
      },
      {
        path: `${prefix}part.si`,
        data: Buffer.from(`ORDER: clk,a,q;\nVECTORS:\n${vectors.join("\n")}\n`),
      },
    ],
  };
}

async function atfParity() {
  const fittedArtifacts = [
    "abs",
    "doc",
    "jed",
    "lst",
    "sim",
    "fit",
    "io",
    "pin",
    "pla",
    "tt2",
    "tt3",
  ];
  let first;
  for (const fitterMode of ["legacy", "extended"]) {
    for (const part of [1502, 1504, 1508]) {
      for (const registered of [false, true]) {
        // Exercise projects opened in subdirectories without changing source names.
        const cwd =
          fitterMode === "extended" && part === 1508 && registered
            ? "nested/project"
            : "";
        const options = { fitterMode, cwd };
        const sample = atfExample(part, registered, cwd);
        const name = cwd ? `${cwd}/part` : "part";
        const compiled = await runPair(
          "cupl",
          ["-jalxnm4", "part.pld"],
          sample.files,
          0,
          options,
        );
        compareArtifacts(compiled.native, compiled.wasm, name, fittedArtifacts);
        for (const result of Object.values(compiled)) {
          assert.match(output(result), /Design fits successfully/);
          assert.match(output(result), new RegExp(`ATF${part} Fitter`));
        }
        fixtures.get(compiled.native).expected.diagnostics = [
          `ATF${part} Fitter`,
          "Design fits successfully",
        ];
        first ??= { compiled, sample, options };
        const jedFiles = Object.fromEntries(
          Object.entries(inputs(compiled)).map(([kind, files]) => [
            kind,
            files.filter((entry) => !entry.path.endsWith(".abs")),
          ]),
        );
        const simulated = await runPair(
          "csim",
          ["-flnw", "part.pld"],
          jedFiles,
          0,
          options,
        );
        compareArtifacts(simulated.native, simulated.wasm, name, ["so", "wo"]);
        const rows = file(simulated.wasm, `${name}.wo`)
          .toString()
          .split(/\r?\n/)
          .filter((line) => line.startsWith("#V "));
        assert.deepEqual(
          rows,
          sample.vectors.map(
            (vector, index) =>
              `#V ${String(index + 1).padStart(4, "0")} ${vector}`,
          ),
        );
        console.log(
          `ATF${part} ${fitterMode} ${registered ? "registered" : "combinational"}: fitter artifacts and JEDEC vectors match`,
        );
      }
    }
  }

  // A present but invalid gate library must fail inside the fitter, and that
  // exit status must return through the compiler's synchronous fitter handoff.
  const failed = await runPair(
    "cupl",
    ["-jalxnm4", "part.pld"],
    [
      ...first.sample.files,
      { path: "atmel.std", data: Buffer.from("not_a_gate_library\n") },
    ],
    1,
    first.options,
  );
  for (const result of Object.values(failed)) {
    assert.match(output(result), /\[0010ck\] Fitter could not fit design/);
    assert.ok(!result.files.some((entry) => entry.path.endsWith(".jed")));
  }
  compareArtifacts(failed.native, failed.wasm, "part", ["fit", "tt2"]);
  fixtures.get(failed.native).expected.diagnostics = [
    "[0010ck] Fitter could not fit design",
  ];
  const recovered = await runPair(
    "cupl",
    ["-jalxnm4", "part.pld"],
    first.sample.files,
    0,
    first.options,
  );
  compareArtifacts(recovered.native, recovered.wasm, "part", fittedArtifacts);
  compareArtifacts(
    first.compiled.wasm,
    recovered.wasm,
    "part",
    fittedArtifacts,
  );
}

async function machParity() {
  const devices = {
    mach110: 13,
    mach210: 13,
    mach435: 20,
    mach446: 13,
    mach465: 187,
  };
  let direct;
  for (const [device, clock] of Object.entries(devices)) {
    for (const registered of [false, true]) {
      const cwd = device === "mach465" ? "nested/mach" : "";
      const prefix = cwd ? `${cwd}/` : "";
      const files = [
        {
          path: `${prefix}part.pld`,
          data: Buffer.from(
            `Name part; Device ${device};\n` +
              `Pin ${clock}=clk; Pin=a; Pin=b; Pin=c; Pin=d; Pin=y; Pin=z;\n` +
              (registered ? "y.d=a & b # c; y.ck=clk;\n" : "y=a & b # c;\n") +
              "z=a $ d;\n",
          ),
        },
      ];
      const pair = await runPair("cupl", ["-jalxnm4", "part.pld"], files, 0, {
        cwd,
      });
      compareArtifacts(pair.native, pair.wasm, `${prefix}part`, [
        "abs",
        "doc",
        "jed",
        "lst",
        "sim",
        "pla",
      ]);
      for (const result of Object.values(pair))
        assert.match(output(result), /machfitr/);
      fixtures.get(pair.native).expected.diagnostics = ["machfitr"];
      direct ??= pair;
    }
  }
  // Exercise the fitter entry point too, without cupl driving the handoff.
  const directFiles = Object.fromEntries(
    Object.entries(inputs(direct)).map(([kind, files]) => [
      kind,
      files.filter((entry) => entry.path !== "part.jed"),
    ]),
  );
  const fitted = await runPair("machfitr", ["part.pla"], directFiles);
  compareArtifacts(fitted.native, fitted.wasm, "part", ["jed"]);

  // The C++ error must be caught inside machfitr and returned to cupl.
  const failed = await runPair(
    "cupl",
    ["-jalxnm4", "bad.pld"],
    [
      {
        path: "bad.pld",
        data: Buffer.from(
          "Name bad; Device mach210;\n" +
            "Pin 2=a; Pin 3=b; Pin 4=clk; Pin=q; q.d=a & !b; q.ck=clk;\n",
        ),
      },
    ],
    1,
  );
  for (const result of Object.values(failed)) {
    assert.match(output(result), /clock must use a dedicated clock pin/);
    assert.match(output(result), /Fitter could not fit design/);
    assert.ok(!result.files.some((entry) => entry.path.endsWith(".jed")));
  }
  fixtures.get(failed.native).expected.diagnostics = [
    "clock must use a dedicated clock pin",
    "Fitter could not fit design",
  ];
  console.log(
    "MACH devices: combinational/registered fits, nested paths and errors match",
  );
}

// ABEL-HDL and PALASM sources go through the same compiler entry point:
// the translation, its vectors and the fitted results must match.
async function hdlParity() {
  const abel = await runPair(
    "cupl",
    ["-jalxnm4", "counter.abl"],
    [
      {
        path: "counter.abl",
        data: Buffer.from(
          "module counter\n" +
            "title 'ABEL-HDL counter';\n" +
            "device 'P16V8C';\n" +
            "clk, rst pin 1, 2;\n" +
            "q1, q0 pin 15, 14 istype 'reg';\n" +
            "cnt = [q1, q0];\n" +
            "equations\n" +
            "cnt.clk = clk;\n" +
            "when rst then cnt := 0; else cnt := cnt + 1;\n" +
            "test_vectors ([clk, rst] -> cnt)\n" +
            " [.C., 1] -> 0;\n [.C., 0] -> 1;\n [.C., 0] -> 2;\n" +
            " [.C., 0] -> 3;\n [.C., 0] -> 0;\n" +
            "end counter\n",
        ),
      },
    ],
  );
  compareArtifacts(abel.native, abel.wasm, "counter", [
    "abs",
    "doc",
    "jed",
    "lst",
    "si",
    "synth",
  ]);
  assert.match(file(abel.wasm, "counter.synth").toString(), /Device\s+g16v8;/);
  const abelSimulated = await runPair(
    "csim",
    ["-lnw", "counter"],
    inputs(abel),
  );
  compareArtifacts(abelSimulated.native, abelSimulated.wasm, "counter", [
    "so",
    "wo",
  ]);
  assert.deepEqual(
    file(abelSimulated.wasm, "counter.wo")
      .toString()
      .split(/\r?\n/)
      .filter((line) => line.startsWith("#V ")),
    ["C1HH", "C0HL", "C0LH", "C0LL", "C0HH"].map(
      (vector, index) => `#V ${String(index + 1).padStart(4, "0")} ${vector}`,
    ),
  );

  const palasm = await runPair(
    "cupl",
    ["-jalxnm4", "sim.pds"],
    [
      {
        path: "sim.pds",
        data: Buffer.from(
          "TITLE    Simulation\nPATTERN  P1\nREVISION A\n" +
            "AUTHOR   FuseCraft tests\nCOMPANY  FuseCraft\nDATE     12/14/26\n" +
            "CHIP SIM PALCE22V10\n" +
            "PIN 1 CLK\nPIN 2 A\nPIN 3 /B\nPIN 4 RST\n" +
            "PIN 23 Q0\nPIN 22 /Q1\nPIN 21 Y\n" +
            "EQUATIONS\n" +
            "Q0 := A * /Q0\nQ0.RSTF = RST\nQ1 := Q0\nQ1.RSTF = RST\n" +
            "Y = A * B\n" +
            "SIMULATION\n" +
            "SETF RST /A /B          ; reset\n" +
            "CHECK /Q0 /Q1 /Y\n" +
            "SETF /RST A\nCLOCKF CLK\nCHECK Q0 /Q1 /Y\n" +
            "SETF B\nCLOCKF CLK\nCHECK Q1 /Q0 Y\n",
        ),
      },
    ],
  );
  compareArtifacts(palasm.native, palasm.wasm, "sim", [
    "abs",
    "doc",
    "jed",
    "lst",
    "si",
    "cupl",
  ]);
  const palasmSimulated = await runPair(
    "csim",
    ["-lnw", "sim"],
    inputs(palasm),
  );
  compareArtifacts(palasmSimulated.native, palasmSimulated.wasm, "sim", [
    "so",
    "wo",
  ]);
  assert.deepEqual(
    file(palasmSimulated.wasm, "sim.wo")
      .toString()
      .split(/\r?\n/)
      .filter((line) => line.startsWith("#V ")),
    ["X001LLL", "C100LLH", "C110HHL"].map(
      (vector, index) => `#V ${String(index + 1).padStart(4, "0")} ${vector}`,
    ),
  );

  // An ABEL-HDL module for the ispMACH 4000: machfitr fits the translation,
  // and its timing rerun writes the netlist and SDF the timing simulation
  // reads.
  if (!availableFitters.includes("machfitr")) return;
  const lc4k = await runPair(
    "cupl",
    ["-jalxnm4", "lc4k.abl"],
    [
      {
        path: "lc4k.abl",
        data: Buffer.from(
          "module lc4k\n" +
            "device 'LC4032V-75T44I';\n" +
            "clk, rst pin 43, 2;\n" +
            "q1, q0 pin 14, 15 istype 'reg';\n" +
            "cnt = [q1, q0];\n" +
            "equations\n" +
            "cnt.clk = clk;\n" +
            "when rst then cnt := 0; else cnt := cnt + 1;\n" +
            "test_vectors ([clk, rst] -> cnt)\n" +
            " [.C., 1] -> 0;\n [.C., 0] -> 1;\n [.C., 0] -> 2;\n" +
            " [.C., 0] -> 3;\n" +
            "end lc4k\n",
        ),
      },
    ],
  );
  compareArtifacts(lc4k.native, lc4k.wasm, "lc4k", [
    "abs",
    "doc",
    "jed",
    "lst",
    "sim",
    "si",
    "synth",
    "pla",
    "fit",
  ]);
  for (const result of Object.values(lc4k))
    assert.match(output(result), /machfitr/);
  fixtures.get(lc4k.native).expected.diagnostics = ["machfitr"];
  const lc4kSimulated = await runPair("csim", ["-lnw", "lc4k"], inputs(lc4k));
  compareArtifacts(lc4kSimulated.native, lc4kSimulated.wasm, "lc4k", [
    "so",
    "wo",
  ]);
  assert.deepEqual(
    file(lc4kSimulated.wasm, "lc4k.wo")
      .toString()
      .split(/\r?\n/)
      .filter((line) => line.startsWith("#V ")),
    ["C1LL", "C0LH", "C0HL", "C0HH"].map(
      (vector, index) => `#V ${String(index + 1).padStart(4, "0")} ${vector}`,
    ),
  );
  const timed = await runPair(
    "machfitr",
    ["lc4k.pla", "-str", "Verilog_sim", "sdf", "-str", "timing_report", "ON"],
    inputs(lc4k),
  );
  compareArtifacts(timed.native, timed.wasm, "lc4k", ["jed", "vo", "sdo"]);
  const netlist = file(timed.wasm, "lc4k.vo").toString();
  assert.match(netlist, /lc4k_dff\b/);
  assert.match(netlist, /P14\$obuf/);
  console.log(
    "ABEL-HDL and PALASM: translations, vectors, ispMACH 4000 fit and timing artifacts match",
  );
}

async function xc95Parity() {
  for (const registered of [false, true]) {
    const cwd = registered ? "nested/xc95" : "";
    const prefix = cwd ? `${cwd}/` : "";
    const vectors = registered
      ? ["00L", "C1H", "C0L", "01L", "C1H"]
      : ["00L", "01H", "10L", "11H"];
    const compiled = await runPair(
      "cupl",
      ["-jalxnm4", "part.pld"],
      [
        {
          path: `${prefix}part.pld`,
          data: Buffer.from(
            "Name part; Device xc9536xlpc44;\n" +
              "Property xilinx {Verilog_sim=OFF;};\n" +
              "Pin 5=clk; Pin 1=a; Pin 2=q;\n" +
              (registered ? "q.d=a; q.ck=clk;\n" : "q=a;\n"),
          ),
        },
        {
          path: `${prefix}part.si`,
          data: Buffer.from(
            `ORDER: clk,a,q;\nVECTORS:\n${vectors.join("\n")}\n`,
          ),
        },
      ],
      0,
      { cwd },
    );
    compareArtifacts(compiled.native, compiled.wasm, `${prefix}part`, [
      "abs",
      "doc",
      "jed",
      "lst",
      "sim",
      "pla",
      "fit",
    ]);
    const simulated = await runPair(
      "csim",
      ["-flnw", "part.pld"],
      Object.fromEntries(
        Object.entries(inputs(compiled)).map(([kind, files]) => [
          kind,
          files.filter((entry) => !entry.path.endsWith(".abs")),
        ]),
      ),
      0,
      { cwd },
    );
    compareArtifacts(simulated.native, simulated.wasm, `${prefix}part`, [
      "so",
      "wo",
    ]);
    assert.deepEqual(
      file(simulated.wasm, `${prefix}part.wo`)
        .toString()
        .split(/\r?\n/)
        .filter((line) => line.startsWith("#V ")),
      vectors.map(
        (vector, index) => `#V ${String(index + 1).padStart(4, "0")} ${vector}`,
      ),
    );
    const fitted = await runPair(
      "xc95fit",
      [
        "part.pla",
        "-p",
        "xc9536xl-10-pc44",
        "-str",
        "Verilog_sim",
        "sdf",
        "-str",
        "timing_report",
        "ON",
      ],
      inputs(compiled),
      0,
      { cwd },
    );
    compareArtifacts(fitted.native, fitted.wasm, `${prefix}part`, [
      "jed",
      "fit",
      "vo",
      "sdo",
    ]);
    const netlist = file(fitted.wasm, `${prefix}part.vo`).toString();
    assert.match(netlist, /\$sdf_annotate/);
    assert.match(
      file(fitted.wasm, `${prefix}part.fit`).toString(),
      /Timing model\s*:\s*XC9536XL, speed grade -10/i,
    );
    if (registered) {
      assert.match(netlist, /FUSECRAFT_PRELOAD 2 q/);
      assert.match(netlist, /task fusecraft\$preload/);
    }
  }
  console.log(
    "XC9500XL: JEDEC vectors, nested paths, speed override and timing artifacts match",
  );
}

async function compareParity() {
  async function compile(name, body) {
    const pair = await runPair(
      "cupl",
      ["-jm0", `${name}.pld`],
      [
        {
          path: `${name}.pld`,
          data: Buffer.from(
            `Name ${name}; Device g22v10;\n` +
              `Pin 1=clk; Pin 2=a; Pin 3=b; Pin 23=y;\n${body}\n`,
          ),
        },
      ],
    );
    compareArtifacts(pair.native, pair.wasm, name, ["jed"]);
    return pair;
  }
  const base = await compile("base", "y=a;");
  const standalone = Object.fromEntries(
    ["native", "wasm"].map((kind) => [
      kind,
      [
        ...base[kind].files.filter((entry) => entry.path === "base.jed"),
        {
          path: "base.si",
          data: Buffer.from("ORDER: P2,P23;\nVECTORS:\n0L\n1H\n"),
        },
      ],
    ]),
  );
  const simulated = await runPair("csim", ["-flnw", "base.jed"], standalone);
  compareArtifacts(simulated.native, simulated.wasm, "base", ["so", "wo"]);
  const redundant = await compile("redundant", "y=(a & b) # (a & !b);");
  const changed = await compile("changed", "y=a # b;");
  const register = await compile("register", "y.d=a;");
  const otherRegister = await compile("otherreg", "y.d=!a;");
  const maps = Object.fromEntries(
    ["native", "wasm"].map((kind) => [
      kind,
      [base, redundant, changed, register, otherRegister].flatMap((pair) =>
        pair[kind].files.filter((entry) => entry.path.endsWith(".jed")),
      ),
    ]),
  );
  const checks = [
    { args: ["base.jed", "redundant.jed"], status: 0, message: "Equivalent:" },
    {
      args: ["base.jed", "changed.jed"],
      status: 1,
      message: "Not equivalent:",
    },
    {
      args: ["--max-inputs", "1", "base.jed", "redundant.jed"],
      status: 2,
      message: "inconclusive:",
    },
    {
      args: ["register.jed", "register.jed"],
      status: 2,
      message: "use --sequential",
    },
    {
      args: ["--sequential", "register.jed", "register.jed"],
      status: 0,
      message: "Equivalent:",
    },
    {
      args: ["--sequential", "register.jed", "otherreg.jed"],
      status: 1,
      message: "Not equivalent:",
    },
    {
      args: [
        "--sequential",
        "--max-states",
        "1",
        "register.jed",
        "register.jed",
      ],
      status: 2,
      message: "inconclusive:",
    },
  ];
  for (const check of checks) {
    const pair = await runPair("jedcompare", check.args, maps, check.status);
    // Path names and diagnostic traces are deterministic for these proofs.
    for (const stream of ["stdout", "stderr"])
      assert.equal(
        pair.wasm[stream].join("\n").trim(),
        pair.native[stream].join("\n").trim(),
      );
    assert.ok(output(pair.wasm).includes(check.message));
    fixtures.get(pair.native).expected.diagnostics = [check.message];
    for (const [kind, result] of Object.entries(pair))
      assert.deepEqual(
        result.files
          .map((entry) => [entry.path, Buffer.from(entry.data)])
          .sort(([a], [b]) => a.localeCompare(b)),
        maps[kind]
          .map((entry) => [entry.path, Buffer.from(entry.data)])
          .sort(([a], [b]) => a.localeCompare(b)),
        "Equivalence must not alter project files",
      );
  }
  console.log(
    "Equivalence: equal, different and inconclusive results and sequential traces match",
  );
}

try {
  const cmake = await readFile(join(root, "CMakeLists.txt"), "utf8");
  const version = cmake.match(/project\(fusecraft\s+VERSION\s+([0-9.]+)/)?.[1];
  assert.ok(version, "Overall FuseCraft version is missing");
  for (const tool of ["cupl", "csim", "jedcompare"]) {
    const pair = await runPair(tool, ["--version"], []);
    fixtures.get(pair.native).expected.diagnostics = [
      `FuseCraft ${version} ${tool}`,
    ];
    for (const result of Object.values(pair)) {
      assert.equal(
        result.stdout.join("\n").trim(),
        `FuseCraft ${version} ${tool}`,
      );
    }
  }

  const counterFiles = await example("counter");
  let counterCompile;
  for (const [name, vectors] of [
    ["counter", 20],
    ["gates", 4],
  ]) {
    const source = name === "counter" ? counterFiles : await example(name);
    const compiled = await runPair("cupl", ["-jalxnm4", `${name}.pld`], source);
    compareArtifacts(compiled.native, compiled.wasm, name, [
      "abs",
      "doc",
      "jed",
      "lst",
    ]);
    const simulated = await runPair(
      "csim",
      ["-lnw", `${name}.pld`],
      inputs(compiled),
    );
    compareArtifacts(simulated.native, simulated.wasm, name);
    const waveform = file(simulated.wasm, `${name}.wo`).toString();
    assert.equal((waveform.match(/^#V /gm) ?? []).length, vectors);

    if (name === "counter") {
      counterCompile = compiled;
      assert.match(file(compiled.wasm, "counter.jed").toString(), /QF5892\b/);
      for (const row of [
        "#V 0001 00101LLLLL",
        "#V 0002 C1001LLLHL",
        "#V 0003 C1001LLHLL",
        "#V 0004 C0001LLHLL",
        "#V 0017 C1001HHHHH",
        "#V 0018 C1001LLLLL",
        "#V 0019 C0011HHHHL",
        "#V 0020 00000ZZZZL",
      ]) {
        assert.ok(
          waveform.split(/\r?\n/).includes(row),
          `Missing waveform row: ${row}`,
        );
      }
      // Remove the ABS file so JEDEC mode cannot accidentally use it.
      const jedFiles = Object.fromEntries(
        Object.entries(inputs(compiled)).map(([kind, files]) => [
          kind,
          files.filter((entry) => !/\.(abs|sim)$/.test(entry.path)),
        ]),
      );
      const jed = await runPair("csim", ["-flnw", "counter.jed"], jedFiles);
      compareArtifacts(jed.native, jed.wasm, name, ["so", "wo"]);
      compareArtifacts(simulated.wasm, jed.wasm, name, ["so", "wo"]);
    }
    console.log(`${name}: native/WASM artifacts and ${vectors} vectors match`);
  }

  const invalid = await runPair(
    "cupl",
    ["-a", "field.pld"],
    [
      {
        path: "field.pld",
        data: Buffer.from(
          "Name P; Device g22v10;\nPin 2 = a; Pin 3 = b; Pin 23 = y;\n" +
            "Pin 5 = Field;\nField f = [Field,b];\ny = f:3;\n",
        ),
      },
    ],
    1,
  );
  for (const result of Object.values(invalid)) {
    assert.match(output(result), /\[0007ca\] invalid syntax:/);
    assert.doesNotMatch(output(result), /\[1033ca\]/);
  }
  fixtures.get(invalid.native).expected.diagnostics = [
    "[0007ca] invalid syntax:",
  ];

  const mismatchFiles = Object.fromEntries(
    Object.entries(inputs(counterCompile)).map(([kind, files]) => [
      kind,
      files.map((entry) =>
        entry.path !== "counter.si"
          ? entry
          : {
              path: entry.path,
              data: Buffer.from(
                Buffer.from(entry.data).toString().replace('"0" L', '"1" L'),
              ),
            },
      ),
    ]),
  );
  const mismatch = await runPair(
    "csim",
    ["-lnw", "counter.pld"],
    mismatchFiles,
    1,
  );
  compareArtifacts(mismatch.native, mismatch.wasm, "counter");
  for (const result of Object.values(mismatch)) {
    assert.match(output(result), /\[0019sa\] user expected \(H\) for q0/);
  }
  fixtures.get(mismatch.native).expected.diagnostics = [
    "[0019sa] user expected (H) for q0",
  ];

  // Successful jobs after both failures must not inherit earlier global state.
  const recovered = await runPair(
    "cupl",
    ["-jalxnm4", "counter.pld"],
    counterFiles,
  );
  compareArtifacts(recovered.native, recovered.wasm, "counter", [
    "abs",
    "doc",
    "jed",
    "lst",
  ]);
  compareArtifacts(counterCompile.wasm, recovered.wasm, "counter", [
    "abs",
    "doc",
    "jed",
    "lst",
  ]);
  const simulated = await runPair(
    "csim",
    ["-lnw", "counter.pld"],
    inputs(recovered),
  );
  compareArtifacts(simulated.native, simulated.wasm, "counter");
  console.log(
    "Compiler/simulator errors, return codes and subsequent jobs match",
  );
  await atfParity();
  if (availableFitters.includes("xc95fit")) await xc95Parity();
  if (availableFitters.includes("machfitr")) await machParity();
  await hdlParity();
  await compareParity();
  if (process.argv[4]) {
    const destination = resolve(process.argv[4]);
    await mkdir(dirname(destination), { recursive: true });
    await writeFile(destination, JSON.stringify({ cases }, null, 2) + "\n");
  }
} finally {
  await rm(temporary, { recursive: true, force: true });
}
