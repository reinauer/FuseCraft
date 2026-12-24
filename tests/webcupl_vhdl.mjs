// SPDX-License-Identifier: BSD-2-Clause
import assert from "node:assert/strict";
import test from "node:test";
import {
  defaultVerilogFiles,
  normalizeVerilogProject,
  readVerilogProject,
  synthesisScript,
  verilogArguments,
  isVhdl,
  isRtl,
  designStem,
} from "../src/webcupl/wasm/verilog_project.mjs";
import {
  preprocessVhdl,
  vhdlPortMetadata,
  wrapVhdlPorts,
} from "../src/webcupl/wasm/vhdl.mjs";
import { runVerilog } from "../src/webcupl/wasm/verilog.mjs";

const encode = (value) => new TextEncoder().encode(value);
const decode = (value) => new TextDecoder().decode(value);
const source = "folder with spaces/counter.vhd";
const files = defaultVerilogFiles(source).map(({ path, text }) => ({
  path,
  data: encode(text),
}));
const project = readVerilogProject(files, source);
const metadata =
  "FUSECRAFT_VHDL_PORTS\t1\nTOP\tcounter\n" +
  "PORT\tclk\tinput\tscalar\t0\t0\n" +
  "PORT\tcount\toutput\tvector\t3\t0\n";

test("VHDL projects retain portable settings and reject language mismatches", () => {
  assert.equal(isVhdl("Logic.VHDL"), true);
  assert.equal(isRtl(source), true);
  assert.equal(designStem(source), "folder with spaces/counter");
  assert.equal(project.vhdlStandard, "08");
  assert.equal(project.architecture, "rtl");
  assert.equal(project.workLibrary, "work");
  assert.ok(!("defines" in project));
  assert.match(
    synthesisScript(project, "input.v", "out.edf"),
    /hierarchy -check -top __fusecraft_vhdl_top/,
  );
  for (const value of [
    { sources: ["counter.vhd", "logic.v"] },
    { top: "invalid__name" },
    { architecture: "rtl_" },
    { workLibrary: "9lib" },
    { vhdlStandard: "19" },
    { architecture: null },
    { vhdlStandard: null },
    { workLibrary: null },
    { generics: null },
    { librarySources: null },
    { defines: { WIDTH: "4" } },
    { includeDirectories: ["."] },
    { generics: { WIDTH: "4", width: "5" } },
    { generics: { WIDTH: 4 } },
    { generics: { WIDTH: "4\n" } },
    { librarySources: [{ library: "common", path: "../pkg.vhd" }] },
    { librarySources: [{ library: "common", path: "pkg.v" }] },
    { librarySources: [{ library: "common", path: "pkg.vhd", extra: true }] },
    {
      librarySources: [
        { library: "common", path: "pkg.vhd" },
        { library: "COMMON", path: "pkg.vhd" },
      ],
    },
  ])
    assert.throws(() =>
      normalizeVerilogProject({ ...project, ...value }, "counter.vhd"),
    );
  assert.throws(
    () =>
      normalizeVerilogProject(
        { ...project, sources: ["counter.v"] },
        "counter.v",
      ),
    /Unknown Verilog project setting/,
  );
  const config = files.map((file) =>
    file.path.endsWith(".rtl.json")
      ? {
          ...file,
          data: encode(
            JSON.stringify({
              ...project,
              librarySources: [{ library: "common", path: "pkg.vhdl" }],
            }),
          ),
        }
      : file,
  );
  assert.throws(
    () => readVerilogProject(config, source),
    /Project file not found.*pkg.vhdl/,
  );
  for (const filename of ["9 logic!.vhd", "__counter__.vhdl", "!!!.vhd"])
    assert.doesNotThrow(() =>
      readVerilogProject(
        defaultVerilogFiles(filename).map(({ path, text }) => ({
          path,
          data: encode(text),
        })),
        filename,
      ),
    );
});

test("GHDL port metadata preserves bounds and one-element vector identity", () => {
  const ports =
    "FUSECRAFT_VHDL_PORTS\t1\nTOP\tmodule\n" +
    "PORT\tinput\tinput\tvector\t7\t9\n" +
    "PORT\tdown\toutput\tvector\t9\t7\n" +
    "PORT\tone\tinout\tvector\t7\t7\n" +
    "PORT\tflag\tinput\tscalar\t0\t0\n";
  assert.deepEqual(
    vhdlPortMetadata(encode(ports.replaceAll("\n", "\r\n"))),
    vhdlPortMetadata(encode(ports)),
  );
  const wrapper = decode(
    wrapVhdlPorts(encode("module module; endmodule\n"), encode(ports)),
  );
  assert.match(wrapper, /input \\input\[7\] /);
  assert.match(wrapper, /output \\down\[9\] /);
  assert.match(wrapper, /inout \\one\[7\] /);
  assert.match(wrapper, /input \\flag /);
  assert.match(wrapper, /\\module  __fusecraft_vhdl_design/);
  assert.match(wrapper, /\.\\one \(\\one\[7\] \)/);
  assert.match(
    wrapper,
    /\.\\input \(\{\\input\[7\] , \\input\[8\] , \\input\[9\] \}\)/,
  );
  assert.match(
    wrapper,
    /\.\\down \(\{\\down\[9\] , \\down\[8\] , \\down\[7\] \}\)/,
  );
  const extreme = ports.replace("\t7\t9\n", "\t2147483646\t2147483647\n");
  assert.match(
    decode(wrapVhdlPorts(encode("module module; endmodule"), encode(extreme))),
    /\\input\[2147483647\]/,
  );
  for (const bad of [
    ports.replace("PORT\tflag", "PORT\tinput"),
    ports.replace("\t9\t7\n", "\t2147483648\t7\n"),
    ports.replace("\tscalar\t0\t0", "\tscalar\t1\t0"),
    ports.replace("\t7\t9\n", "\t7e0\t9\n"),
    ports.replace("\tmodule", "\tinvalid__entity"),
    ports.replace("PORT\tflag\tinput", "PORT\tflag\tbuffer"),
    ports.replace("FUSECRAFT_VHDL_PORTS\t1", "FUSECRAFT_VHDL_PORTS\t2"),
    ports.slice(0, -1),
    ports.replace("\t7\t9\n", "\t0\t65536\n"),
  ])
    assert.throws(() => vhdlPortMetadata(encode(bad)));
  assert.throws(() => vhdlPortMetadata(new Uint8Array([255])));
  assert.throws(() => wrapVhdlPorts(undefined, encode(ports)));
});

test("the VHDL wrapper connects to the netlist's spelling of names", () => {
  const ports =
    "FUSECRAFT_VHDL_PORTS\t1\nTOP\tmixed_top\n" +
    "PORT\ta\tinput\tvector\t1\t0\n" +
    "PORT\tdata_out\toutput\tscalar\t0\t0\n" +
    "PORT\tinput\tinput\tscalar\t0\t0\n";
  const netlist =
    "module mixed_top_sub (input x, output y);\nendmodule\n" +
    'module Mixed_Top\n  ((* LOC="P1, P2" *) input  [1:0] A,\n' +
    "   (* LOC=\"P3\" *) output Data_Out,\n   input  \\input );\nendmodule\n";
  const wrapper = decode(wrapVhdlPorts(encode(netlist), encode(ports)));
  assert.match(wrapper, /\\Mixed_Top  __fusecraft_vhdl_design/);
  assert.match(wrapper, /\.\\A \(\{\\a\[1\] , \\a\[0\] \}\)/);
  assert.match(wrapper, /\.\\Data_Out \(\\data_out \)/);
  assert.match(wrapper, /\.\\input \(\\input \)/);
  assert.match(wrapper, /output \\data_out /);
});

test("VHDL synthesis orders dependencies and passes generics without shell parsing", async () => {
  const settings = normalizeVerilogProject(
    {
      ...project,
      top: "Counter",
      architecture: "RTL",
      workLibrary: "Design",
      sources: ["counter.vhd", "helper.vhdl"],
      generics: { WIDTH: "4", TITLE: '"a b"' },
      librarySources: [
        { library: "Common", path: "support files/pkg.vhd" },
        { library: "Components", path: "gate.vhd" },
      ],
    },
    "counter.vhd",
  );
  const result = await preprocessVhdl(
    files,
    source,
    settings,
    undefined,
    async (job) => {
      assert.equal(job.cwd, "folder with spaces");
      assert.equal(job.files, files);
      assert.deepEqual(job.args, [
        "--synth",
        "--std=08",
        "--work=design",
        "--out=verilog",
        "-o=/fusecraft-vhdl.v",
        "--fusecraft-ports=/fusecraft-vhdl.ports",
        "-gWIDTH=4",
        '-gTITLE="a b"',
        "--work=common",
        "/project/folder with spaces/support files/pkg.vhd",
        "--work=components",
        "/project/folder with spaces/gate.vhd",
        "--work=design",
        "/project/folder with spaces/helper.vhdl",
        "/project/folder with spaces/counter.vhd",
        "-e",
        "counter",
        "rtl",
      ]);
      return {
        status: 0,
        stdout: ["synthesized"],
        stderr: [],
        files: [
          {
            path: "/fusecraft-vhdl.v",
            data: encode("module counter; endmodule"),
          },
          { path: "/fusecraft-vhdl.ports", data: encode(metadata) },
        ],
      };
    },
  );
  assert.equal(result.status, 0);
  assert.match(decode(result.data), /__fusecraft_vhdl_top/);
  assert.deepEqual(result.stdout, ["synthesized"]);
  assert.deepEqual(verilogArguments(settings, "counter.vhd"), [
    "--top",
    "Counter",
    "--pins",
    "counter.pins",
    "--source",
    "helper.vhdl",
    "--vhdl-standard",
    "08",
    "--work-library",
    "Design",
    "--architecture",
    "RTL",
    "--generic",
    "WIDTH=4",
    "--generic",
    'TITLE="a b"',
    "--library-source",
    "Common=support files/pkg.vhd",
    "--library-source",
    "Components=gate.vhd",
    "g22v10",
  ]);
});

test("VHDL uses the existing EDIF compiler pipeline and keeps private files out of projects", async () => {
  const result = await runVerilog(
    { source, cwd: "folder with spaces", files, args: ["-jalxn"] },
    {
      runGhdl: async () => ({
        status: 0,
        stdout: [],
        stderr: [],
        files: [
          {
            path: "/fusecraft-vhdl.v",
            data: encode("module counter; endmodule"),
          },
          { path: "/fusecraft-vhdl.ports", data: encode(metadata) },
        ],
      }),
      runYosys: async (args, input) => {
        assert.match(decode(input["__fusecraft_rtl.v"]), /output \\count\[3\] /);
        assert.match(args.at(-1), /synth -top __fusecraft_vhdl_top/);
        return { "__fusecraft_rtl.edf": encode("(edif counter)") };
      },
      runTool: async (job) => {
        assert.deepEqual(job.args, [
          "-jalxn",
          "--edif",
          "counter.edf",
          "--pins",
          "counter.pins",
          "g22v10",
          "./counter.vhd",
        ]);
        assert.equal(job.files.length, files.length + 1);
        assert.ok(job.files.every((file) => !file.path.startsWith("/")));
        return { status: 0, stdout: [], stderr: [], files: job.files };
      },
    },
  );
  assert.equal(result.status, 0);
});

test("VHDL synthesis and metadata failures stop before mapping", async () => {
  let mapped = 0;
  const dependencies = {
    runYosys: async () => {
      mapped++;
    },
    runTool: async () => {
      mapped++;
    },
  };
  const job = { source, files, args: [] };
  const failed = await runVerilog(job, {
    ...dependencies,
    runGhdl: async () => ({
      status: 1,
      stdout: [],
      stderr: ["counter.vhd:5:3: unknown name"],
    }),
  });
  assert.equal(failed.status, 1);
  assert.equal(failed.files, files);
  await assert.rejects(
    runVerilog(job, {
      ...dependencies,
      runGhdl: async () => ({
        status: 0,
        stdout: [],
        stderr: [],
        files: [
          {
            path: "/fusecraft-vhdl.v",
            data: encode("module counter; endmodule"),
          },
          { path: "/fusecraft-vhdl.ports", data: encode("malformed") },
        ],
      }),
    }),
    /metadata/,
  );
  assert.equal(mapped, 0);
});
