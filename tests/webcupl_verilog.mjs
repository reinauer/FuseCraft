// SPDX-License-Identifier: BSD-2-Clause
import assert from "node:assert/strict";
import test from "node:test";
import {
  defaultVerilogFiles,
  normalizeVerilogProject,
  readVerilogProject,
  synthesisScript,
} from "../src/webcupl/wasm/verilog_project.mjs";
import { runVerilog } from "../src/webcupl/wasm/verilog.mjs";
const encode = (text) => new TextEncoder().encode(text);
const files = defaultVerilogFiles("folder with spaces/counter.v").map(
  ({ path, text }) => ({ path, data: encode(text) }),
);
const project = readVerilogProject(files, "folder with spaces/counter.v");

test("portable Verilog projects validate their files and refuse host paths", () => {
  assert.equal(project.top, "counter");
  assert.equal(project.device, "g22v10");
  for (const path of [
    "../outside.v",
    "/outside.v",
    "C:/outside.v",
    "nested\\outside.v",
  ])
    assert.throws(
      () =>
        normalizeVerilogProject(
          { ...project, sources: ["counter.v", path] },
          "counter.v",
        ),
      /relative project path/,
    );
  assert.throws(
    () =>
      normalizeVerilogProject(
        { ...project, top: "counter; shell bad" },
        "counter.v",
      ),
    /top module/,
  );
  assert.throws(
    () => normalizeVerilogProject({ ...project, unknown: true }, "counter.v"),
    /Unknown/,
  );
  assert.throws(
    () =>
      readVerilogProject(
        files.filter((file) => !file.path.endsWith(".pins")),
        "folder with spaces/counter.v",
      ),
    /not found/,
  );
  assert.equal(
    normalizeVerilogProject(
      {
        ...project,
        includeDirectories: [".", "headers with spaces"],
        defines: { LABEL: '"hello world"' },
      },
      "counter.v",
    ).defines.LABEL,
    '"hello world"',
  );
  const script = synthesisScript(
    project,
    "prepared.v",
    "folder with spaces/counter.edf",
  );
  assert.match(script, /hierarchy -check -top counter/);
  assert.match(script, /check -noinit -assert/);
  assert.match(script, /delete t:\$scopeinfo/);
  assert.match(
    script,
    /write_edif -attrprop -pvector bra "folder with spaces\/counter.edf"/,
  );
  assert.doesNotMatch(script, /abc -g|setundef/);
});

test("synthesis hands its EDIF to the existing compiler without publishing private intermediates", async () => {
  let invoked = false;
  const result = await runVerilog(
    {
      source: "folder with spaces/counter.v",
      cwd: "folder with spaces",
      files,
      args: ["-jalxn"],
      library: encode("library"),
    },
    {
      preprocessVerilog: async () => ({
        status: 0,
        stdout: [],
        stderr: [],
        data: encode("expanded"),
      }),
      runYosys: async (args, input, options) => {
        assert.equal(
          input["folder with spaces"]["counter.v"].length,
          files[0].data.length,
        );
        assert.equal(
          new TextDecoder().decode(input["__fusecraft_rtl.v"]),
          "expanded",
        );
        return {};
      },
      runTool: async () => {
        invoked = true;
      },
    },
  ).catch((error) => error);
  // A malformed/missing synthesized netlist must never reach the compiler.
  assert.equal(invoked, false);
  assert.ok(result instanceof Error);
  assert.match(result.message, /no EDIF netlist/);

  const compiled = await runVerilog(
    {
      source: "folder with spaces/counter.v",
      cwd: "folder with spaces",
      files,
      args: ["-jalxn"],
    },
    {
      preprocessVerilog: async () => ({
        status: 0,
        stdout: [],
        stderr: [],
        data: encode("expanded"),
      }),
      runYosys: async (args, input, options) => {
        assert.equal(
          new TextDecoder().decode(input["__fusecraft_rtl.v"]),
          "expanded",
        );
        assert.ok(args.includes("Exporting x-bit"));
        options.stdout(encode("synthesis complete\n"));
        assert.match(
          args.at(-1),
          /write_edif -attrprop -pvector bra "__fusecraft_rtl.edf"/,
        );
        return { "__fusecraft_rtl.edf": "(edif counter)" };
      },
      runTool: async (job) => {
        assert.equal(job.tool, "cupl");
        assert.deepEqual(job.args, [
          "-jalxn",
          "--edif",
          "counter.edf",
          "--pins",
          "counter.pins",
          "g22v10",
          "./counter.v",
        ]);
        assert.equal(job.files.length, files.length + 1);
        assert.ok(!job.files.some((file) => file.path === "__fusecraft_rtl.v"));
        assert.ok(!job.files.some((file) => file.path === "__fusecraft_rtl.edf"));
        return {
          status: 0,
          stdout: ["compiled"],
          stderr: [],
          files: job.files,
        };
      },
    },
  );
  assert.deepEqual(compiled.stdout, ["synthesis complete", "compiled"]);
});

test("temporary synthesis paths avoid files and directories and preserve quoted artifact names", async () => {
  const source = 'folder with "quotes"/logic "part".v';
  const edif = source.replace(/\.v$/, ".edf");
  const projectFiles = [
    ...defaultVerilogFiles(source).map(({ path, text }) => ({
      path,
      data: encode(text),
    })),
    { path: "__fusecraft_rtl.v", data: encode("keep input file") },
    { path: "___fusecraft_rtl.v/leaf.v", data: encode("keep input directory") },
    {
      path: "__fusecraft_rtl.edf/keep.txt",
      data: encode("keep output directory"),
    },
    { path: "___fusecraft_rtl.edf", data: encode("keep output file") },
    { path: edif, data: encode("old netlist") },
  ];
  const compiled = await runVerilog(
    { source, cwd: 'folder with "quotes"', files: projectFiles, args: ["-ja"] },
    {
      preprocessVerilog: async () => ({
        status: 0,
        stdout: [],
        stderr: [],
        data: encode("expanded"),
      }),
      runYosys: async (args, input) => {
        const script = args.at(-1);
        assert.match(script, /read_verilog "____fusecraft_rtl.v"/);
        assert.match(
          script,
          /write_edif -attrprop -pvector bra "____fusecraft_rtl.edf"/,
        );
        assert.doesNotMatch(script, /folder|quotes/);
        assert.equal(
          new TextDecoder().decode(input["____fusecraft_rtl.v"]),
          "expanded",
        );
        assert.equal(
          input["__fusecraft_rtl.v"],
          projectFiles.find((file) => file.path === "__fusecraft_rtl.v").data,
        );
        assert.equal(
          input["___fusecraft_rtl.v"]["leaf.v"],
          projectFiles.find((file) => file.path === "___fusecraft_rtl.v/leaf.v").data,
        );
        return { "____fusecraft_rtl.edf": encode("new netlist") };
      },
      runTool: async (job) => {
        assert.deepEqual(job.args, [
          "-ja",
          "--edif",
          'logic "part".edf',
          "--pins",
          'logic "part".pins',
          "g22v10",
          './logic "part".v',
        ]);
        assert.equal(job.files.length, projectFiles.length);
        assert.deepEqual(
          job.files.filter((file) => file.path !== edif),
          projectFiles.filter((file) => file.path !== edif),
        );
        assert.equal(
          new TextDecoder().decode(
            job.files.find((file) => file.path === edif).data,
          ),
          "new netlist",
        );
        assert.ok(
          !job.files.some((file) => /^____fusecraft_rtl\./.test(file.path)),
        );
        return { status: 0, stdout: [], stderr: [], files: job.files };
      },
    },
  );
  assert.equal(compiled.status, 0);
});

test("preprocessing or synthesis failures never invoke the compiler", async () => {
  let calls = 0;
  const dependencies = {
    runTool: async () => {
      calls++;
    },
    runYosys: async () => {
      throw { code: 3 };
    },
    preprocessVerilog: async () => ({
      status: 1,
      stdout: [],
      stderr: ["missing include"],
    }),
  };
  const job = { source: "folder with spaces/counter.v", files, args: [] };
  assert.equal((await runVerilog(job, dependencies)).status, 1);
  dependencies.preprocessVerilog = async () => ({
    status: 0,
    stdout: [],
    stderr: [],
    data: encode("expanded"),
  });
  assert.equal((await runVerilog(job, dependencies)).status, 3);
  assert.equal(calls, 0);
});
