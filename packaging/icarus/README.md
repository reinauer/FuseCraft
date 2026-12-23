# Icarus Verilog runtime

The timing simulator uses Icarus Verilog 13.0 as a separate command-line
program. The source revision and archive checksum are pinned in
`tools/icarus_source.py`. FuseCraft communicates with the compiler and simulator
through files and child processes.

Build the native runtime with:

```sh
python3 tools/build_icarus_native.py --jobs 4
```

The builder requires a C/C++ compiler, Make, Autoconf, Bison, Flex and Gperf.
On macOS it builds arm64 and x86_64 binaries for macOS 13; the architecture
selection can be narrowed with `--macos-architectures arm64`. On Linux,
install these dependencies through the distribution's package manager.

To build standalone Windows executables on a Unix builder with MinGW-w64:

```sh
python3 tools/build_icarus_native.py --target windows \
    --work build/icarus-windows --jobs 4
```

Cross-building on macOS additionally requires GNU sed (`brew install gnu-sed`).

The Windows executables use static compiler runtimes and ordinary Windows
system libraries. The builder rejects additional runtime DLL dependencies.
No Unix compatibility environment is required on the destination machine.

Pass the resulting installation prefix to CMake with
`-DFUSECRAFT_ICARUS_PREFIX=/absolute/path/to/install`. Its `bin` and `lib/ivl`
directories must remain together. Native macOS packages store these beneath
`FuseCraft.app/Contents/Resources/iverilog`, with relative links to signed
executables and modules in `Contents/Helpers`; other packages use
`share/fusecraft/iverilog`. The application supplies the relocated module
directory explicitly when invoking the simulator.

The runtime includes the compiler, preprocessor, VVP simulator, target
modules and VPI modules. Optional Readline and compressed waveform libraries
are disabled; VCD output and SDF annotation remain available. The native
builder applies `native.patch` to quote command arguments, include the macOS
executable-location declaration and retain the Windows executable suffix
when cross-compiling. This allows renamed application bundles and
installation paths containing spaces, apostrophes and dollar signs.

Every distribution includes a complete upstream source archive with the
build recipes, any applicable patches, upstream license texts and a source
manifest. The native prefix stores these in
`share/fusecraft/icarus-sources`. macOS packages move them to
`Contents/Resources/licenses/Icarus`; the release also supplies the same
archive beside the disk image. The browser build includes the corresponding
materials with its static files. Keep those materials with redistributed
binary builds.

## Browser build

The browser uses the same pinned sources, built with Emsdk 7.0.4. The build
requires Autoconf, Bison, Flex and Gperf in addition to the Emscripten SDK:

```sh
python3 tools/build_icarus_wasm.py --work build/icarus-wasm \
    --output build/icarus-wasm/dist \
    --emscripten /path/to/emsdk/upstream/emscripten
```

The WebAssembly CMake build generates these files automatically. To reuse a
prebuilt directory, configure with
`-DFUSECRAFT_ICARUS_WASM_DIR=/absolute/path/to/build/icarus-wasm/dist`.

The complete source archive, GPL and LGPL texts, build recipes and patches
travel with the browser assets. Upload those files together with the static
site when deploying or redistributing WebCUPL.
