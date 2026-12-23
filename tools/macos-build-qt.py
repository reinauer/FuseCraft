#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Build a pinned, private Qt runtime for the macOS release baseline."""
import argparse
import difflib
import hashlib
import json
import os
from pathlib import Path
import subprocess
import tarfile

ROOT = Path(__file__).resolve().parents[1]
CONFIG = json.loads((ROOT / "cmake/macos-qt.json").read_text())


def run(*args, **kwargs):
    subprocess.run([str(arg) for arg in args], check=True, **kwargs)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--prefix", type=Path, default=ROOT / "build/macos-qt/install")
    parser.add_argument("--work", type=Path, default=ROOT / "build/macos-qt")
    parser.add_argument("--jobs", type=int, default=min(os.cpu_count() or 4, 8))
    args = parser.parse_args()
    if os.uname().sysname != "Darwin":
        parser.error("Qt release builds require macOS")
    work, prefix = args.work.resolve(), args.prefix.resolve()
    work.mkdir(parents=True, exist_ok=True)
    version = CONFIG["version"]
    name = f"qtbase-everywhere-src-{version}"
    archive = work / f"{name}.tar.xz"
    url = f"https://download.qt.io/archive/qt/{'.'.join(version.split('.')[:2])}/{version}/submodules/{archive.name}"
    if not archive.exists():
        temporary = archive.with_suffix(".download")
        run("curl", "--fail", "--location", "--retry", "3", "--output", temporary, url)
        temporary.replace(archive)
    if hashlib.sha256(archive.read_bytes()).hexdigest() != CONFIG["sha256"]:
        raise SystemExit(f"Qt source checksum mismatch: {archive}")
    source = work / name
    if not source.exists():
        with tarfile.open(archive) as stream:
            stream.extractall(work, filter="data")
    # Newer Clang requires the ACLE declaration for the ARM yield intrinsic.
    header = source / "src/corelib/thread/qyieldcpu.h"
    text = header.read_text()
    include = "#include <QtCore/qtconfigmacros.h>"
    if "<arm_acle.h>" not in text:
        if include not in text:
            raise SystemExit("Qt yield header changed; review the compiler compatibility adjustment")
        header.write_text(text.replace(include, include +
            "\n#if defined(__aarch64__) || defined(__arm__)\n#include <arm_acle.h>\n#endif"))
    build = work / "compile"
    env = os.environ.copy()
    env["MACOSX_DEPLOYMENT_TARGET"] = CONFIG["deployment_target"]
    # Keep optional package discovery out of Homebrew and the user's Qt setup.
    env.pop("CMAKE_PREFIX_PATH", None)
    env.pop("PKG_CONFIG_PATH", None)
    env["PKG_CONFIG_LIBDIR"] = str(work / "no-pkgconfig")
    # Qt's universal architecture feature checks leave forced cache values
    # behind; configure afresh while retaining already compiled objects.
    run("cmake", "--fresh", "-S", source, "-B", build, "-G", "Ninja",
        "-DCMAKE_BUILD_TYPE=Release", f"-DCMAKE_INSTALL_PREFIX={prefix}",
        f"-DCMAKE_OSX_DEPLOYMENT_TARGET={CONFIG['deployment_target']}",
        f"-DCMAKE_OSX_ARCHITECTURES={';'.join(CONFIG['architectures'])}",
        "-DCMAKE_IGNORE_PREFIX_PATH=/opt/homebrew;/usr/local",
        "-DQT_BUILD_TESTS=OFF", "-DQT_BUILD_EXAMPLES=OFF",
        "-DFEATURE_appstore_compliant=ON",
        "-DQT_BUILD_BENCHMARKS=OFF", "-DFEATURE_sql=OFF",
        "-DFEATURE_opengl=OFF", "-DFEATURE_dbus=OFF", "-DFEATURE_icu=OFF",
        "-DFEATURE_glib=OFF", "-DFEATURE_openssl=OFF", "-DFEATURE_gssapi=OFF",
        "-DFEATURE_system_zlib=OFF", "-DFEATURE_system_pcre2=OFF",
        "-DFEATURE_system_doubleconversion=OFF", "-DFEATURE_system_freetype=OFF",
        "-DFEATURE_system_harfbuzz=OFF", "-DFEATURE_system_png=OFF",
        "-DFEATURE_system_jpeg=OFF", env=env)
    run("cmake", "--build", build, "--parallel", args.jobs, env=env)
    run("cmake", "--install", build, env=env)
    metadata = dict(CONFIG, source_url=url)
    (prefix / "fusecraft-qt.json").write_text(json.dumps(metadata, indent=2) + "\n")
    run("python3", ROOT / "cmake/qt-notices.py", source, prefix / "licenses")
    # Ship the matching source and the complete adjustment/build recipe.
    source_delivery = prefix / "licenses/source"
    source_delivery.mkdir(exist_ok=True)
    import shutil
    shutil.copy2(archive, source_delivery / archive.name)
    shutil.copy2(__file__, source_delivery / "macos-build-qt.py")
    shutil.copy2(ROOT / "cmake/macos-qt.json", source_delivery / "macos-qt.json")
    with tarfile.open(archive) as stream:
        relative = "src/corelib/thread/qyieldcpu.h"
        original = stream.extractfile(f"{name}/{relative}").read().decode()
    patch = "".join(difflib.unified_diff(original.splitlines(True), header.read_text().splitlines(True),
                                       fromfile="a/" + relative, tofile="b/" + relative))
    (source_delivery / "clang-acle.patch").write_text(patch)
    print(f"Qt release prefix: {prefix}")


if __name__ == "__main__":
    main()
