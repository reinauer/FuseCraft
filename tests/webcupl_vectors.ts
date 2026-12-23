// SPDX-License-Identifier: BSD-2-Clause
import assert from "node:assert/strict";
import { spawnSync } from "node:child_process";
import { mkdtemp, readFile, rm, writeFile } from "node:fs/promises";
import { tmpdir } from "node:os";
import { dirname, join, resolve } from "node:path";
import test from "node:test";
import { fileURLToPath } from "node:url";
import {
  appendVector,
  changeVectorCell,
  deleteVector,
  moveVector,
  parseVectorDocument,
  vectorStates,
} from "../src/webcupl/frontend/src/vector_document.ts";

const root = fileURLToPath(new URL("../", import.meta.url));
const simple = (body: string, header = "ORDER: a, b;") =>
  `${header}\nVECTORS:\n${body}`;
const values = (text: string, source = "") =>
  parseVectorDocument(text, source).rows.map((row) =>
    row.cells.map((cell) => cell.states).join(""),
  );

test("bundled counter keeps its field, messages and repeat as physical rows", async () => {
  const text = await readFile(
    join(root, "doc/help/examples/counter.si"),
    "utf8",
  );
  const source = await readFile(
    join(root, "doc/help/examples/counter.pld"),
    "utf8",
  );
  const document = parseVectorDocument(text, source);
  assert.equal(document.rows.length, 9);
  assert.equal(document.steps, 20);
  assert.deepEqual(
    document.columns.slice(5, 9).map((column) => column.name),
    ["q3", "q2", "q1", "q0"],
  );
  assert.equal(document.rows[4].repeat, 12);
  assert.equal(document.rows[5].step, 17);
  assert.deepEqual(document.rows[0].messages, ["Reset, then count from 0"]);
  assert.equal(document.rows[0].cells[5].states, "LLLL");
  assert.equal(document.rows.at(-1)!.cells[5].states, "ZZZZ");
  assert.equal(document.text, text);
});

test("cell changes preserve every byte outside the selected source range", () => {
  const text =
    "Name keep_case;\r\n/* ORDER: ignored; VECTORS: ignored */\r\nORDER: !a, %4, b;\r\nVECTORS:\r\n /*before*/ 0\tL /* π comment */\r\n1 H\r\n";
  const document = parseVectorDocument(text);
  const cell = document.rows[0].cells[1];
  const changed = changeVectorCell(document, 0, 1, "H");
  assert.equal(changed, text.slice(0, cell.start) + "H" + text.slice(cell.end));
  assert.deepEqual(values(changed), ["0H", "1H"]);
  assert.equal(parseVectorDocument(changed).rows[0].line, 5);
});

test("all simulator state tokens remain distinct and preserve case until edited", () => {
  for (const state of vectorStates) {
    const document = parseVectorDocument(simple(`${state.toLowerCase()} 0\n`));
    assert.equal(document.rows[0].cells[0].states, state);
    assert.equal(
      changeVectorCell(document, 0, 0, state),
      simple(`${state} 0\n`),
    );
  }
});

test("hex, octal, decimal and binary bus literals retain input/output quote meaning", () => {
  for (const [base, raw] of [
    ["hex", "A5"],
    ["octal", "245"],
    ["decimal", "165"],
    ["binary", "10100101"],
  ]) {
    const text = `FIELD data = [d7..0]; BASE: ${base}; ORDER: data;\nVECTORS:\n'${raw}'\n"${raw}"\n`;
    assert.deepEqual(values(text), ["10100101", "HLHLLHLH"]);
  }
});

test("quoted literals span scalar ORDER columns, while FIELD sets their exact width", () => {
  assert.deepEqual(values('ORDER: d3..0;\nVECTORS:\n"F"\n'), ["HHHH"]);
  assert.deepEqual(
    values('FIELD three = [d2..0]; ORDER: three;\nVECTORS:\n"7"\n'),
    ["HHH"],
  );
  assert.deepEqual(values("BASE: decimal; ORDER: d7..0;\nVECTORS:\n'15'\n"), [
    "00001111",
  ]);
  assert.throws(
    () =>
      parseVectorDocument(
        'FIELD three = [d2..0]; ORDER: three;\nVECTORS:\n"F"\n',
      ),
    /does not fit/,
  );
  assert.throws(
    () =>
      parseVectorDocument(
        'FIELD four = [d3..0]; ORDER: four;\nVECTORS:\n0 "1"\n',
      ),
    /extends past ORDER/,
  );
});

test("field masks broadcast consistently and reject misleading mixed digits", () => {
  for (const state of ["H", "L", "Z", "X", "P", "K", "N", "*", "R"])
    assert.deepEqual(
      values(`FIELD f = [d7..0]; ORDER: f;\nVECTORS:\n"${state}"\n`),
      [state.repeat(8)],
    );
  assert.deepEqual(values('ORDER: d7..0;\nVECTORS:\n"ZZ"\n'), ["ZZZZZZZZ"]);
  for (const value of ["X0", "HZ", "0X", "0xF", "1_0"])
    assert.throws(
      () =>
        parseVectorDocument(
          `FIELD f = [d7..0]; ORDER: f;\nVECTORS:\n"${value}"\n`,
        ),
      /quoted state|digits/,
    );
  // C is a hexadecimal digit inside quotes, and a clock outside them.
  assert.deepEqual(values('ORDER: d3..0;\nVECTORS:\n"C"\nCCCC\n'), [
    "HHLL",
    "CCCC",
  ]);
  // No 0b prefix exists in the simulator: B is a hex digit in this base.
  assert.deepEqual(values('FIELD f = [d7..0]; ORDER: f;\nVECTORS:\n"0b1"\n'), [
    "HLHHLLLH",
  ]);
});

test("bus edits cannot accidentally change row width or consume another signal", () => {
  const document = parseVectorDocument(
    'FIELD f = [d3..0]; ORDER: f, clk;\nVECTORS:\n"0" C\n',
  );
  assert.deepEqual(values(changeVectorCell(document, 0, 0, '"A"')), ["HLHLC"]);
  assert.deepEqual(values(changeVectorCell(document, 0, 0, "HLLH")), ["HLLHC"]);
  assert.throws(() => changeVectorCell(document, 0, 0, "H"), /exactly 4/);
  assert.throws(() => changeVectorCell(document, 0, 1, '"F"'), /exactly 1/);
  assert.throws(() => changeVectorCell(document, 0, 1, "Q"), /exactly 1/);
  assert.throws(() => changeVectorCell(document, 0, 1, ""), /exactly 1/);
});

test("row reordering and deletion move attached messages, comments and repeat together", () => {
  const first =
    '/* first */\r\n$MSG "first";\r\n$REPEAT 3;\r\n0 L /* inline */\r\n';
  const second = '\r\n$MSG "second";\r\n1 H';
  const header = "ORDER: a,b;\r\nVECTORS:\r\n";
  const document = parseVectorDocument(header + first + second);
  const moved = moveVector(document, 1, -1);
  assert.equal(moved, header + second + "\r\n" + first);
  const rows = parseVectorDocument(moved).rows;
  assert.deepEqual(
    rows.map((row) => row.repeat),
    [1, 3],
  );
  assert.deepEqual(
    rows.map((row) => row.messages),
    [["second"], ["first"]],
  );
  assert.equal(deleteVector(document, 0), header + second);
  assert.equal(deleteVector(document, 1), header + first);
  assert.throws(() => moveVector(document, 0, -1), /cannot move/);
});

test("new rows preserve trailing notes, use current line endings and start at X", () => {
  const text = 'ORDER: a,b;\r\nVECTORS:\r\n0 L\r\n$MSG "done";\r\n/* tail */';
  assert.equal(
    appendVector(parseVectorDocument(text)),
    text.replace("0 L\r\n", "0 L\r\nX X\r\n"),
  );
  assert.equal(
    appendVector(parseVectorDocument("ORDER: a,b;\nVECTORS:")),
    "ORDER: a,b;\nVECTORS:\nX X\n",
  );
  assert.equal(
    appendVector(parseVectorDocument(simple("0 L"))),
    simple("0 L\nX X\n"),
  );
  const empty = deleteVector(parseVectorDocument(simple("0 L\n")), 0);
  assert.equal(parseVectorDocument(empty).rows.length, 0);
  assert.deepEqual(values(appendVector(parseVectorDocument(empty))), ["XX"]);
});

test("unsupported or incomplete syntax is rejected without a partial editable model", () => {
  for (const [text, expected] of [
    [simple("$FOR i = 0..3:\n0 L\n$ENDF;\n"), /directives/],
    [simple("$REPEAT 2;\n"), /no following/],
    [simple("$REPEAT 0;\n0 L\n"), /between 1/],
    [simple("$REPEAT 2;\n$REPEAT 3;\n0 L\n"), /one \$REPEAT/],
    [simple("0\n"), /needs 2/],
    [simple("0 L H\n"), /Too many/],
    [simple("0 L\nORDER: a,b;\nVECTORS:\n1 H\n"), /one ORDER/],
    [simple("0 L /* never closed"), /not closed/],
    ["ORDER: a,b\nVECTORS:\n0 L\n", /semicolon/],
    ["ORDER: a,b;\nVECTORS: 0 L\n", /first vector/],
    ["BASE: bananas; ORDER: a,b;\nVECTORS:\n0 L\n", /header construct/],
    ["ORDER: q03..00;\nVECTORS:\n0000\n", /zero-padded/],
    [
      "FIELD a = [x,y]; FIELD b = [a,z]; ORDER: b;\nVECTORS:\n000\n",
      /Nested FIELD/,
    ],
    ['ORDER: "heading",a;\nVECTORS:\n0\n', /Unsupported/],
  ] as const)
    assert.throws(() => parseVectorDocument(text), expected, text);
});

test("wide uniform fields work, numeric overflow and excessive ranges are explicit", () => {
  assert.equal(
    values('FIELD wide = [d63..0]; ORDER: wide;\nVECTORS:\n"Z"\n')[0].length,
    64,
  );
  assert.throws(
    () =>
      parseVectorDocument(
        'FIELD wide = [d63..0]; ORDER: wide;\nVECTORS:\n"100000000"\n',
      ),
    /32 bits/,
  );
  assert.throws(
    () => parseVectorDocument("ORDER: d9999999..0;\nVECTORS:\n0\n"),
    /512/,
  );
});

test(
  "edited and reordered vectors retain native compiler/simulator interpretation",
  { skip: !process.argv[2] },
  async () => {
    const binary = resolve(process.argv[2]);
    const library = join(dirname(binary), "share/fusecraft");
    const directory = await mkdtemp(join(tmpdir(), "webcupl-vectors-"));
    try {
      const source =
        "Name bits; Device g22v10;\nPin [2..9] = [d7..0]; Pin 23 = y;\nfield bus = [d7..0]; y = d0;\n";
      await writeFile(join(directory, "bits.pld"), source);
      const run = (tool: string, args: string[]) => {
        const result = spawnSync(join(binary, tool), args, {
          cwd: directory,
          encoding: "utf8",
          timeout: 15000,
          env: { ...process.env, FUSECRAFT_SHARE: library },
        });
        assert.ifError(result.error);
        assert.equal(result.status, 0, result.stdout + result.stderr);
      };
      run("cupl", ["-jalxnm4", "bits.pld"]);
      for (const [base, literal] of [
        ["hex", "A5"],
        ["octal", "245"],
        ["decimal", "165"],
        ["binary", "10100101"],
      ]) {
        const original = `Name bits; BASE: ${base}; ORDER: bus, y;\nVECTORS:\n$MSG "before";\n$REPEAT 2;\n'${literal}' H\n'0' L\n`;
        let document = parseVectorDocument(original, source);
        const changed = changeVectorCell(document, 1, 0, "'1'");
        document = parseVectorDocument(
          changeVectorCell(parseVectorDocument(changed, source), 1, 1, "H"),
          source,
        );
        const moved = moveVector(document, 1, -1);
        const expected = parseVectorDocument(moved, source).rows.flatMap(
          (row) =>
            Array.from({ length: row.repeat }, () =>
              row.cells.map((cell) => cell.states).join(""),
            ),
        );
        await writeFile(join(directory, "bits.si"), moved);
        run("csim", ["-lnw", "bits.pld"]);
        const waveform = await readFile(join(directory, "bits.wo"), "utf8");
        assert.deepEqual(
          [...waveform.matchAll(/^#V\s+\d+\s+(\S+)/gm)].map(
            (match) => match[1],
          ),
          expected,
          base,
        );
      }
    } finally {
      await rm(directory, { recursive: true, force: true });
    }
  },
);
