// SPDX-License-Identifier: BSD-2-Clause
// The editor's ABEL-HDL and PALASM highlighting: the word lists match the
// compiler's front ends and the desktop highlighter, and Monaco's own
// Monarch lexer gives each token the expected class.
import test from "node:test";
import assert from "node:assert/strict";
import { readFileSync } from "node:fs";
import { fileURLToPath } from "node:url";
import {
  abelDirectives,
  abelExtensions,
  abelKeywords,
  abelSections,
  editorLanguages,
  languageForPath,
  palasmExtensions,
  palasmHeaders,
  palasmKeywords,
  palasmSimulation,
} from "../src/webcupl/frontend/src/editor_languages.ts";

const root = fileURLToPath(new URL("../", import.meta.url));
// A Windows checkout may turn the line ends into CRLF.
const source = (path: string) =>
  readFileSync(root + path, "utf8").replace(/\r\n/g, "\n");
// A URL, not a path: on Windows import() takes no drive-letter paths.
const monarch = new URL(
  "../src/webcupl/frontend/node_modules/monaco-editor/esm/vs/editor/standalone/common/monarch/",
  import.meta.url,
);
const { compile } = await import(new URL("monarchCompile.js", monarch).href);
const { MonarchTokenizer } = await import(
  new URL("monarchLexer.js", monarch).href
);

const sorted = (words: Iterable<string>) =>
  [...new Set([...words].map((w) => w.toLowerCase()))].sort();
const quoted = (text: string) =>
  [...text.matchAll(/"([^"]*)"/g)].map((m) => m[1]);
function block(text: string, start: string): string {
  const at = text.indexOf(start);
  assert.ok(at >= 0, `missing ${start}`);
  return text.slice(at + start.length, text.indexOf("}", at + start.length));
}
// A word list of the desktop highlighter (src/gui/common/cupl_highlighter.cpp)
const desktop = (name: string) =>
  sorted(
    quoted(
      block(
        source("src/gui/common/cupl_highlighter.cpp"),
        `WordSet &${name}() {`,
      ),
    ),
  );

test("ABEL-HDL words are those of the front end and the desktop highlighter", () => {
  const lexer = source("src/cupl/abel_lex.c");
  assert.deepEqual(
    sorted([...abelSections, ...abelKeywords]),
    sorted(quoted(block(lexer, "k_keywords[AK_COUNT] = {"))),
  );
  // the words that directive() and text_directive() compare with
  const directives = [
    ...lexer
      .slice(
        lexer.indexOf(
          "static int text_directive(abel_lexer *lx, const char *word)\n{",
        ),
      )
      .matchAll(/strcmp\(word, "([a-z]+)"\)/g),
  ].map((m) => m[1]);
  assert.deepEqual(sorted(abelDirectives), sorted(directives));
  const extensions = quoted(
    block(source("src/cupl/abel_logic.c"), "k_ext_names[AX_COUNT] = {"),
  );
  assert.deepEqual(
    sorted(abelExtensions),
    sorted([...extensions.filter(Boolean), "c", "ck"]),
  );
  assert.deepEqual(sorted(abelSections), desktop("abelSections"));
  assert.deepEqual(sorted(abelKeywords), desktop("abelKeywords"));
  assert.deepEqual(sorted(abelDirectives), desktop("abelDirectives"));
  assert.deepEqual(sorted(abelExtensions), desktop("abelExtensions"));
});

test("PALASM words are those of the front end and the desktop highlighter", () => {
  const palasm = source("src/cupl/palasm.c");
  assert.deepEqual(
    sorted(palasmHeaders),
    sorted([...quoted(block(palasm, "k_header_keys[6] = {")), "authors"]),
  );
  // The SIMULATION words, those shared with the equations among the keywords
  const simulation = sorted([
    ...quoted(block(palasm, "k_commands[] = {")),
    ...quoted(block(palasm, "k_unsupported[] = {")),
  ]);
  assert.deepEqual(
    sorted(palasmSimulation),
    simulation.filter((word) => !palasmKeywords.includes(word)),
  );
  const extensions = [
    ...palasm.matchAll(/strcmp\(ext->text, "([A-Z]+)"\)/g),
  ].map((m) => m[1]);
  assert.deepEqual(sorted(palasmExtensions), sorted(extensions));
  // Every word the equations, sections and declarations compare with.
  const words = new Set(palasmKeywords);
  for (const word of [
    ...palasm.matchAll(
      /(?:is_word\([^,]*, |expect_word\(p, |strcmp\(key, |strcmp\(t->text, |strcmp\(d->text, )"([A-Z_]+)"/g,
    ),
  ].map((m) => m[1].toLowerCase()))
    assert.ok(
      words.has(word) ||
        ["vcc", "gnd"].includes(word) ||
        palasmExtensions.includes(word) ||
        palasmHeaders.includes(word),
      word,
    );
  for (const word of quoted(block(palasm, "k_storage[] = {")))
    assert.ok(words.has(word.toLowerCase()), word);
  assert.deepEqual(sorted(palasmHeaders), desktop("palasmHeaders"));
  assert.deepEqual(sorted(palasmKeywords), desktop("palasmKeywords"));
  assert.deepEqual(sorted(palasmSimulation), desktop("palasmSimulation"));
  assert.deepEqual(sorted(palasmExtensions), desktop("palasmExtensions"));
});

test("files open in the language of their extension", () => {
  assert.equal(languageForPath("logic/counter.abl"), "abel");
  assert.equal(languageForPath("COUNTER.ABL"), "abel");
  assert.equal(languageForPath("decoder.PDS"), "palasm");
  assert.equal(languageForPath("gates.pld"), "cupl");
  assert.equal(languageForPath("top.sv"), "verilog");
  assert.equal(languageForPath("notes.txt"), "plaintext");
});

// The class of each token, by Monaco's Monarch lexer, line by line with
// the state carried over.
function tokenize(id: string, text: string): Map<string, string>[] {
  const language = editorLanguages.find((l) => l.id === id);
  assert.ok(language);
  const lexer = compile(id, language.tokens);
  const services = {
    requestRichLanguageFeatures() {},
    isRegisteredLanguageId: () => false,
    languageIdCodec: { encodeLanguageId: () => 0 },
  };
  const configuration = {
    getValue: () => 20000,
    onDidChangeConfiguration: () => ({ dispose() {} }),
  };
  const theme = { getColorTheme: () => ({ tokenTheme: { match: () => 0 } }) };
  const tokenizer = new MonarchTokenizer(
    services,
    theme,
    id,
    lexer,
    configuration,
  );
  let state = tokenizer.getInitialState();
  return text.split("\n").map((line) => {
    const result = tokenizer.tokenize(line, true, state);
    state = result.endState;
    const tokens = new Map<string, string>();
    result.tokens.forEach((t: { offset: number; type: string }, i: number) => {
      const end =
        i + 1 < result.tokens.length
          ? result.tokens[i + 1].offset
          : line.length;
      const word = line.slice(t.offset, end).trim();
      if (word && !tokens.has(word))
        tokens.set(word, t.type.replace(`.${id}`, ""));
    });
    return tokens;
  });
}

function expect(
  lines: Map<string, string>[],
  expected: [number, string, string][],
) {
  for (const [line, token, type] of expected)
    assert.equal(
      lines[line].get(token),
      type,
      `line ${line} '${token}': ${JSON.stringify([...lines[line]])}`,
    );
}

test("ABEL-HDL comments, strings, directives, special constants and extensions", () => {
  const lines = tokenize(
    "abel",
    [
      'MODULE counter "a comment with module inside" x',
      "title 'Counter with istype';",
      "@radix 16;",
      "clk, q0 pin 1, 15 istype 'reg'; // node here",
      "q0.clk = clk; q0 := !q0 $ ^b1 # .X.;",
      "q0.OE = ?en; END counter",
    ].join("\n"),
  );
  expect(lines, [
    [0, "MODULE", "keyword"],
    [0, "counter", "identifier"],
    [0, '"a comment with module inside"', "comment"],
    [0, "x", "identifier"],
    [1, "title", "keyword"],
    [1, "'Counter with istype'", "string"],
    [2, "@radix", "keyword.directive"],
    [2, "16", "number"],
    [3, "pin", "keyword"],
    [3, "istype", "keyword"],
    [3, "'reg'", "string"],
    [3, "// node here", "comment"],
    [4, ".clk", "type"],
    [4, ":=", "operator"],
    [4, "!", "operator"],
    [4, "^b1", "number"],
    [4, ".X.", "number"],
    [5, ".OE", "type"],
    [5, "?en", "keyword.directive"],
    [5, "END", "keyword"],
  ]);
});

test("PALASM title block, sections, simulation commands and the description", () => {
  const lines = tokenize(
    "palasm",
    [
      "TITLE decoder with EQUATIONS in its title",
      "CHIP decoder PAL16R4 ; the device",
      "CLK A /B NC GND VCC",
      "EQUATIONS",
      "DATE.TRST = A * /B + C :+: #b1 ; IF in a comment",
      "IF (A) THEN BEGIN Q1 = B END",
      "SIMULATION",
      "SETF A /B TRACE_ON DATE",
      "DESCRIPTION",
      "Free text with PIN",
    ].join("\n"),
  );
  expect(lines, [
    [0, "TITLE", "keyword.header"],
    [0, "decoder with EQUATIONS in its title", ""],
    [1, "CHIP", "keyword"],
    [1, "PAL16R4", "identifier"],
    [1, "; the device", "comment"],
    [2, "NC", "keyword"],
    [2, "GND", "number"],
    [2, "/", "operator"],
    [3, "EQUATIONS", "keyword"],
    [4, "DATE", "identifier"],
    [4, ".TRST", "type"],
    [4, ":+:", "operator"],
    [4, "#b1", "number"],
    [4, "; IF in a comment", "comment"],
    [5, "IF", "keyword"],
    [5, "END", "keyword"],
    [6, "SIMULATION", "keyword"],
    [7, "SETF", "keyword"],
    [7, "TRACE_ON", "keyword"],
    [7, "DATE", "identifier"],
    [8, "DESCRIPTION", "keyword"],
    [9, "Free text with PIN", "comment"],
  ]);
});
