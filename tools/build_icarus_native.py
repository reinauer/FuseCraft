#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Build the pinned, relocatable Icarus command-line tools and source bundle."""

from __future__ import annotations

import argparse
import json
import os
from pathlib import Path
import platform
import re
import shutil
import subprocess
import sys
import tempfile

from icarus_source import COMMIT, VERSION, ROOT, bundle_sources, fetch_source


def run(*args, cwd=None, env=None, capture=False):
    print("+", " ".join(str(arg) for arg in args), flush=True)
    result = subprocess.run([str(arg) for arg in args], cwd=cwd, env=env,
                            check=True, text=True, stdout=subprocess.PIPE if capture else None)
    return result.stdout if capture else None


def native_environment(args):
    env = os.environ.copy()
    # Homebrew's current parser generators take precedence over macOS's
    # older SDK tools. Linux builders use their normal package-manager tools.
    paths = [str(Path(prefix) / "opt" / package / "bin")
             for prefix in ("/opt/homebrew", "/usr/local")
             for package in ("bison", "flex")
             if (Path(prefix) / "opt" / package / "bin").is_dir()]
    if args.target == "windows" and platform.system() == "Darwin":
        paths = [str(Path(prefix) / "opt/gnu-sed/libexec/gnubin")
                 for prefix in ("/opt/homebrew", "/usr/local")
                 if (Path(prefix) / "opt/gnu-sed/libexec/gnubin").is_dir()] + paths
    env["PATH"] = os.pathsep.join(paths + [env.get("PATH", "")])
    for name in ("autoconf", "gperf", "flex", "bison", "make"):
        if not shutil.which(name, path=env["PATH"]):
            raise RuntimeError(f"Missing build tool: {name}")
    # VCD and SDF do not need these optional interactive/compressed formats.
    # Keep the shipped runtime independent of package-manager libraries.
    for key in ("termcap_tputs", "readline_readline", "readline_add_history",
                "history_add_history", "z_gzwrite", "bz2_main", "bz2_BZ2_bzdopen"):
        env[f"ac_cv_lib_{key}"] = "no"
    for key in ("readline_readline_h", "readline_history_h"):
        env[f"ac_cv_header_{key}"] = "no"
    env["CFLAGS"] = "-O2"
    env["CXXFLAGS"] = "-O2"
    env["LDFLAGS"] = ""
    if args.target == "windows":
        env.update(CC=f"{args.host}-gcc", CXX=f"{args.host}-g++",
                   AR=f"{args.host}-ar", RANLIB=f"{args.host}-ranlib",
                   STRIP=f"{args.host}-strip", WINDRES=f"{args.host}-windres")
        env["LDFLAGS"] = "-static -static-libgcc -static-libstdc++"
    elif platform.system() == "Darwin":
        flags = " ".join(f"-arch {arch}" for arch in args.macos_architectures)
        flags += f" -mmacosx-version-min={args.macos_deployment_target}"
        env["CC"], env["CXX"] = "clang", "clang++"
        env["CFLAGS"] += " " + flags
        env["CXXFLAGS"] += " " + flags
        env["LDFLAGS"] = flags
        env["MACOSX_DEPLOYMENT_TARGET"] = args.macos_deployment_target
    return env


def verify_dependencies(prefix, args):
    if args.target == "windows":
        system_dlls = {"kernel32.dll", "msvcrt.dll", "advapi32.dll", "user32.dll",
                       "ws2_32.dll", "shell32.dll", "ole32.dll", "bcrypt.dll",
                       "ntdll.dll", "ucrtbase.dll"}
        bundled = {path.name.lower() for path in prefix.rglob("*")
                   if path.is_file() and path.suffix.lower() in (".exe", ".dll")}
        for path in prefix.rglob("*"):
            if not path.is_file() or path.read_bytes()[:2] != b"MZ":
                continue
            details = run(f"{args.host}-objdump", "-p", path, capture=True)
            imports = {line.split("DLL Name:", 1)[1].strip().lower()
                       for line in details.splitlines() if "DLL Name:" in line}
            unexpected = {name for name in imports
                          if (name not in system_dlls and name not in bundled and
                              not name.startswith("api-ms-win-")) or
                          name.startswith(("msys-", "cygwin"))}
            if unexpected:
                raise RuntimeError(f"External Windows runtime dependencies in {path}: {unexpected}")
    elif platform.system() == "Darwin":
        for path in prefix.rglob("*"):
            if not path.is_file() or path.read_bytes()[:4] not in (
                    b"\xcf\xfa\xed\xfe", b"\xfe\xed\xfa\xcf", b"\xca\xfe\xba\xbe",
                    b"\xbe\xba\xfe\xca", b"\xca\xfe\xba\xbf"):
                continue
            arches = set(run("lipo", "-archs", path, capture=True).split())
            if not set(args.macos_architectures).issubset(arches):
                raise RuntimeError(f"Missing macOS architecture in {path}: {arches}")
            commands = run("otool", "-l", path, capture=True)
            minimums = re.findall(r"\bminos (\d+(?:\.\d+)*)", commands)
            minimums += re.findall(r"cmd LC_VERSION_MIN_MACOSX\n\s*cmdsize \d+\n\s*version (\S+)", commands)
            version = lambda text: tuple((list(map(int, text.split("."))) + [0, 0])[:3])
            if len(minimums) != len(arches) or any(version(v) > version(args.macos_deployment_target) for v in minimums):
                raise RuntimeError(f"Invalid macOS deployment versions in {path}: {minimums}")
            for line in run("otool", "-L", path, capture=True).splitlines():
                if line.startswith("\t") and not line.strip().startswith(("/usr/lib/", "/System/Library/")):
                    raise RuntimeError(f"External macOS runtime dependency in {path}: {line.strip()}")


def smoke_test(prefix):
    # Relocate into a path with spaces and run a real VCD-producing design.
    with tempfile.TemporaryDirectory(prefix="fusecraft icarus ") as directory:
        root = Path(directory)
        runtime = root / "relocated runtime's $tools"
        shutil.copytree(prefix / "bin", runtime / "bin")
        shutil.copytree(prefix / "lib", runtime / "lib")
        source = root / "smoke.v"
        library = root / "library files"
        library.mkdir()
        (library / "delayed_gate.v").write_text('''`timescale 1ns/1ps
module delayed_gate(input a, output y);
  assign #2 y = ~a;
endmodule
''')
        source.write_text('''`timescale 1ns/1ps
module smoke;
  reg a = 0;
  wire y;
  delayed_gate gate(a, y);
  initial begin
    $dumpfile("smoke.vcd"); $dumpvars(0, smoke);
    #3; if (y !== 1) $fatal(1, "initial propagation");
    a = 1;
    #1; if (y !== 1) $fatal(1, "delay omitted");
    #2; if (y !== 0) $fatal(1, "delayed transition");
    $finish;
  end
endmodule
''')
        suffix = ".exe" if (runtime / "bin/iverilog.exe").is_file() else ""
        expanded = root / "expanded's $source.v"
        netlist = root / "netlist's $dump.txt"
        run(runtime / ("bin/iverilog" + suffix), "-g2012", "-E", "-o", expanded, source, cwd=root)
        if "module smoke" not in expanded.read_text():
            raise RuntimeError("The relocated preprocessor lost its output path")
        run(runtime / ("bin/iverilog" + suffix), "-g2012", "-gspecify", "-N", netlist,
            "-y", library, "-o", root / "smoke.vvp", source, cwd=root)
        if not netlist.is_file():
            raise RuntimeError("The relocated compiler lost its netlist dump path")
        run(runtime / ("bin/vvp" + suffix), "-M", runtime / "lib/ivl", root / "smoke.vvp", cwd=root)
        if not (root / "smoke.vcd").is_file():
            raise RuntimeError("The relocated Icarus runtime produced no VCD file")


def compiler_notices(prefix, args):
    if args.target != "windows":
        return
    destination = prefix / "share/fusecraft/icarus-sources/licenses/compiler-runtime"
    destination.mkdir(parents=True, exist_ok=True)
    compiler = Path(shutil.which(f"{args.host}-gcc")).resolve()
    toolchain_license = compiler.parents[1] / "COPYING"
    if toolchain_license.is_file():
        shutil.copy2(toolchain_license, destination / "mingw-w64-COPYING")
    for package in ("mingw-w64*", "gcc-mingw-w64*"):
        for directory in Path("/usr/share/doc").glob(package):
            notice = directory / "copyright"
            if notice.is_file():
                shutil.copy2(notice, destination / (directory.name + "-copyright"))
    for name in ("GPL-2", "GPL-3", "LGPL-2.1", "LGPL-3"):
        notice = Path("/usr/share/common-licenses") / name
        if notice.is_file():
            shutil.copy2(notice, destination / name)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--work", type=Path, default=ROOT / "build/icarus-native")
    parser.add_argument("--prefix", type=Path)
    parser.add_argument("--test-prefix", type=Path,
                        help="test an existing installed runtime without rebuilding it")
    parser.add_argument("--target", choices=("native", "windows"), default="native")
    parser.add_argument("--host", default="x86_64-w64-mingw32")
    parser.add_argument("--jobs", type=int, default=min(4, os.cpu_count() or 1))
    parser.add_argument("--macos-architectures", nargs="+", choices=("arm64", "x86_64"),
                        default=["arm64", "x86_64"])
    parser.add_argument("--macos-deployment-target", default="13.0")
    args = parser.parse_args()
    if args.test_prefix:
        smoke_test(args.test_prefix.resolve())
        return
    if args.jobs < 1:
        parser.error("--jobs must be positive")
    work = args.work.resolve()
    prefix = (args.prefix or work / "install").resolve()
    source = fetch_source(work / "download")
    build_source = work / "source"
    shutil.copytree(source, build_source, dirs_exist_ok=True)
    native_patch = ROOT / "packaging/icarus/native.patch"
    patch_args = ["patch", "-p1", "-i", str(native_patch)]
    run(*patch_args, cwd=build_source)
    build = work / "build"
    build.mkdir(parents=True, exist_ok=True)
    env = native_environment(args)
    if args.target == "windows":
        host_cc = work / "host-cc.py"
        host_cc.write_text(f"#!{sys.executable}\n" +
            "import subprocess, sys\n" +
            f"compiler = {os.environ.get('CC_FOR_BUILD', 'cc')!r}\n" +
            "flags = [x for x in sys.argv[1:] if x not in "
            "('-static', '-static-libgcc', '-static-libstdc++')]\n" +
            "sys.exit(subprocess.call([compiler, *flags]))\n")
        host_cc.chmod(0o755)
        env["CC_FOR_BUILD"] = str(host_cc)
    run("sh", "autoconf.sh", cwd=build_source, env=env)
    options = ["--prefix=/fusecraft-iverilog"]
    if args.target == "windows":
        options.append(f"--host={args.host}")
    run(build_source / "configure", *options, cwd=build, env=env)
    run("make", f"-j{args.jobs}", cwd=build, env=env)
    stage = work / "stage"
    run("make", "install", f"DESTDIR={stage}", cwd=build, env=env)
    shutil.copytree(stage / "fusecraft-iverilog", prefix, dirs_exist_ok=True)
    for required in ("bin/iverilog", "bin/vvp", "lib/ivl/ivl", "lib/ivl/ivlpp"):
        suffix = ".exe" if args.target == "windows" else ""
        if not (prefix / (required + suffix)).is_file():
            raise RuntimeError(f"Missing Icarus tool: {required}{suffix}")
    bundle_sources(source, prefix / "share/fusecraft/icarus-sources", [Path(__file__)], [native_patch])
    compiler_notices(prefix, args)
    (prefix / "fusecraft-icarus.json").write_text(json.dumps({
        "version": VERSION, "commit": COMMIT, "target": args.target,
        "macos_deployment_target": args.macos_deployment_target,
        "macos_architectures": args.macos_architectures,
        "optional_compression_and_readline": False,
    }, indent=2) + "\n")
    verify_dependencies(prefix, args)
    if args.target == "native":
        smoke_test(prefix)
    print(f"Built Icarus Verilog {VERSION}: {prefix}")


if __name__ == "__main__":
    main()
