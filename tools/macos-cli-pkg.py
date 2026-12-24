#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Build or verify the macOS installer package of the FuseCraft command-line tools.

The package installs the command-line programs, the device library and the
documentation under /usr/local/fusecraft, and adds /usr/local/fusecraft/bin to
the PATH of new Terminal sessions through /etc/paths.d/fusecraft. The GUI
programs are left out: on macOS they come in the application.

An empty file /usr/local/fusecraft/version/<version> names the installed
version. The sandboxed App Store app may not read files or run programs
there, but it may test whether a path exists, so this lets it tell whether
the tools match it. The preinstall script removes the marker of an earlier
version, which an upgrade would otherwise leave behind, and the installation
of a package from before 3.0 (LinCUPL), which used /usr/local/lincupl and
/etc/paths.d/lincupl: the Installer does not delete the files of an earlier
version.
"""
import argparse
import importlib.util
import os
from pathlib import Path
import re
import shutil
import subprocess
import tempfile
from xml.sax.saxutils import escape

import macos_notary

ROOT = Path(__file__).resolve().parents[1]
SPEC = importlib.util.spec_from_file_location("macos_package", ROOT / "tools/macos-package.py")
package = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(package)

IDENTIFIER = "org.lincupl.cli"
PREFIX = "usr/local/fusecraft"
PATHS_ENTRY = "etc/paths.d/fusecraft"
VERSION_MARKERS = f"{PREFIX}/version"
# Where the package installed before 3.0, under the same identifier
LEGACY_PREFIX = "usr/local/lincupl"
LEGACY_PATHS_ENTRY = "etc/paths.d/lincupl"
PREINSTALL = """#!/bin/sh
target="${3%/}"
# The payload brings the marker of this version; drop an earlier one.
/bin/rm -rf "$target/usr/local/fusecraft/version"
# Before 3.0 the package installed /usr/local/lincupl and
# /etc/paths.d/lincupl, which the Installer leaves behind.  Remove them
# only as that package laid them out: a directory with its version marker
# directory and bin/cupl, and a PATH entry that names its bin directory.
old="$target/usr/local/lincupl"
if [ -d "$old" ] && [ ! -L "$old" ] && [ -d "$old/version" ] && [ -f "$old/bin/cupl" ]; then
    /bin/rm -rf "$old"
fi
entry="$target/etc/paths.d/lincupl"
if [ -f "$entry" ] && [ ! -L "$entry" ] && [ "$(/bin/cat "$entry")" = "/usr/local/lincupl/bin" ]; then
    /bin/rm -f "$entry"
fi
exit 0
"""
GUI = ("fusecraft",)
TOOLS = tuple(tool for tool in package.TOOLS if tool not in GUI)
SYSTEM_LIBRARIES = ("/usr/lib/", "/System/Library/")


def run(*args, capture=False):
    return package.run(*args, capture=capture)


def minimum_system(path):
    commands = run("otool", "-l", path, capture=True)
    found = re.findall(r"\bminos (\d+(?:\.\d+)*)", commands)
    found += re.findall(r"cmd LC_VERSION_MIN_MACOSX\n\s*cmdsize \d+\n\s*version (\S+)", commands)
    return found


def check_binary(path):
    """A universal program for the release baseline that needs only system libraries."""
    wanted = set(package.CONFIG["architectures"])
    architectures = set(run("lipo", "-archs", path, capture=True).split())
    if architectures != wanted:
        raise ValueError(f"{path.name}: architectures {sorted(architectures)}, expected {sorted(wanted)}")
    baseline = package.version_tuple(package.CONFIG["deployment_target"])
    minimums = minimum_system(path)
    if not minimums or any(package.version_tuple(value) > baseline for value in minimums):
        raise ValueError(f"{path.name}: minimum macOS {minimums}, expected at most "
                         f"{package.CONFIG['deployment_target']}")
    for dependency in package.dependencies(path):
        if not dependency.startswith(SYSTEM_LIBRARIES):
            raise ValueError(f"{path.name}: links {dependency}, outside the system libraries")


def check_payload(root, version=None):
    """The installed layout, as the package lays it out under /."""
    prefix = root / PREFIX
    markers = sorted(path.name for path in (root / VERSION_MARKERS).iterdir())
    if len(markers) != 1 or not re.fullmatch(r"\d+\.\d+\.\d+", markers[0]) or (version and markers != [version]):
        raise ValueError(f"Version markers in the package: {markers}, expected [{version or 'x.y.z'}]")
    if (root / VERSION_MARKERS / markers[0]).stat().st_size != 0:
        raise ValueError("The version marker must be empty")
    names = sorted(path.name for path in (prefix / "bin").iterdir())
    if names != sorted(TOOLS):
        raise ValueError(f"Programs in the package: {names}, expected {sorted(TOOLS)}")
    for tool in TOOLS:
        check_binary(prefix / "bin" / tool)
    for path in package.macho_files(prefix / "share/fusecraft"):
        check_binary(path)
    if not (prefix / "share/fusecraft/fusecraft.dl").is_file():
        raise ValueError("The package has no device library")
    if (prefix / "share/fusecraft/help").exists():
        raise ValueError("The package carries the GUI help")
    vendor = package.vendor_data.find(prefix)
    if vendor:
        raise ValueError(f"WinCUPL files in the package: {vendor}")
    if (root / PATHS_ENTRY).read_text() != f"/{PREFIX}/bin\n":
        raise ValueError(f"/{PATHS_ENTRY} must name /{PREFIX}/bin")
    for legacy in (LEGACY_PREFIX, LEGACY_PATHS_ENTRY):
        if (root / legacy).exists():
            raise ValueError(f"The package installs /{legacy}, the location before 3.0")
    # Every program must start (a missing library ends it with a signal).
    env = {"PATH": "/usr/bin:/bin", "HOME": str(root)}
    for tool in TOOLS:
        result = subprocess.run([str(prefix / "bin" / tool)], env=env, text=True, stdin=subprocess.DEVNULL,
                                capture_output=True, timeout=30)
        if result.returncode < 0:
            raise ValueError(f"{tool} does not start: signal {-result.returncode} {result.stderr.strip()}")


def stage(build, root, version):
    """Install the build, then keep the command-line part of it."""
    with tempfile.TemporaryDirectory(prefix="fusecraft-cli-install-") as temporary:
        installed = Path(temporary)
        run("cmake", "--install", build, "--prefix", installed)
        prefix = root / PREFIX
        (prefix / "bin").mkdir(parents=True)
        for tool in TOOLS:
            shutil.copy2(installed / "bin" / tool, prefix / "bin" / tool)
        shutil.copytree(installed / "share", prefix / "share",
                        ignore=lambda directory, names: ["help", "licenses"] if Path(directory).name == "fusecraft" else [])
    for name in ("README.md", "LICENSE"):
        shutil.copy2(ROOT / name, root / PREFIX / "share/doc/fusecraft" / name)
    licenses = root / PREFIX / "share/doc/fusecraft/licenses"
    licenses.mkdir()
    shutil.copy2(ROOT / "third_party/espresso/COPYRIGHT", licenses / "espresso-COPYRIGHT.txt")
    shutil.copy2(ROOT / "third_party/openmachxl/LICENSE", licenses / "openmachxl-LICENSE.txt")
    shutil.copy2(ROOT / "third_party/prjcombine/LICENSE-0BSD.txt", licenses / "prjcombine-LICENSE.txt")
    shutil.copy2(ROOT / "third_party/re4k/LICENSE-MIT.txt", licenses / "re4k-LICENSE.txt")
    (root / PATHS_ENTRY).parent.mkdir(parents=True)
    (root / PATHS_ENTRY).write_text(f"/{PREFIX}/bin\n")
    (root / VERSION_MARKERS).mkdir()
    (root / VERSION_MARKERS / version).touch()


def distribution(version):
    architectures = ",".join(package.CONFIG["architectures"])
    return f"""<?xml version="1.0" encoding="utf-8"?>
<installer-gui-script minSpecVersion="2">
    <title>FuseCraft Command-Line Tools {escape(version)}</title>
    <options customize="never" require-scripts="false" hostArchitectures="{architectures}"/>
    <domains enable_localSystem="true"/>
    <allowed-os-versions><os-version min="{escape(package.CONFIG['deployment_target'])}"/></allowed-os-versions>
    <choices-outline><line choice="default"><line choice="{IDENTIFIER}"/></line></choices-outline>
    <choice id="default"/>
    <choice id="{IDENTIFIER}" visible="false"><pkg-ref id="{IDENTIFIER}"/></choice>
    <pkg-ref id="{IDENTIFIER}" version="{escape(version)}" onConclusion="none">component.pkg</pkg-ref>
</installer-gui-script>
"""


def build_package(args):
    version = package.build_version(args.build, args.version)
    signing = ["--force", "--sign", args.identity]
    if args.identity != "-":
        signing += ["--options", "runtime", "--timestamp"]
    with tempfile.TemporaryDirectory(prefix="fusecraft-cli-pkg-") as temporary:
        work = Path(temporary)
        root = work / "root"
        stage(args.build, root, version)
        for tool in TOOLS:
            run("codesign", *signing, "--identifier", f"{IDENTIFIER}.{tool}", root / PREFIX / "bin" / tool)
        for path in package.macho_files(root / PREFIX / "share/fusecraft"):
            relative = path.relative_to(root / PREFIX).as_posix().replace("/", ".")
            run("codesign", *signing, "--identifier", f"{IDENTIFIER}.runtime.{relative}", path)
        check_payload(root, version)
        scripts = work / "scripts"
        scripts.mkdir()
        (scripts / "preinstall").write_text(PREINSTALL)
        (scripts / "preinstall").chmod(0o755)
        run("pkgbuild", "--root", root, "--scripts", scripts, "--identifier", IDENTIFIER,
            "--version", version, "--install-location", "/", "--ownership", "recommended",
            work / "component.pkg")
        (work / "distribution.xml").write_text(distribution(version))
        args.output.parent.mkdir(parents=True, exist_ok=True)
        product = ["productbuild", "--distribution", work / "distribution.xml",
                   "--package-path", work]
        if args.installer_identity:
            product += ["--sign", args.installer_identity, "--timestamp"]
        run(*product, args.output.resolve())
    if args.installer_identity:
        run("pkgutil", "--check-signature", args.output)
    if args.notary:
        macos_notary.submit(args.output, args.notary)
        run("xcrun", "stapler", "staple", args.output)
    verify_package(args.output)
    print(args.output)


def verify_package(path):
    with tempfile.TemporaryDirectory(prefix="fusecraft-cli-verify-") as temporary:
        expanded = Path(temporary) / "expanded"
        run("pkgutil", "--expand-full", path, expanded)
        payload = expanded / "component.pkg/Payload"
        check_payload(payload)
        if (expanded / "component.pkg/Scripts/preinstall").read_text() != PREINSTALL:
            raise ValueError("The package does not remove the version markers of earlier installs")
    print(f"Verified {path}: {len(TOOLS)} universal programs, macOS {package.CONFIG['deployment_target']}")


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--build", type=Path, default=ROOT / "build/macos")
    parser.add_argument("--output", type=Path, default=ROOT / "build/FuseCraft-command-line-tools.pkg")
    parser.add_argument("--version", help="Release version; must match the configured build (the default)")
    parser.add_argument("--identity", default=package.environment("CODESIGN_IDENTITY", "-"),
                        help="Developer ID Application identity for the programs (default: ad-hoc)")
    parser.add_argument("--installer-identity", default=package.environment("INSTALLER_IDENTITY"),
                        help="Developer ID Installer identity for the package (default: unsigned)")
    macos_notary.add_arguments(parser)
    parser.add_argument("--verify", type=Path, help="Only verify an existing package")
    args = parser.parse_args()
    if args.verify:
        verify_package(args.verify)
        return
    try:
        args.notary = macos_notary.credentials(args)
    except ValueError as error:
        parser.error(str(error))
    if args.notary and (args.identity == "-" or not args.installer_identity):
        # Apple notarizes only signed packages; the programs are still signed.
        print("Not notarizing: the package needs Developer ID Application and Installer identities")
        args.notary = None
    build_package(args)


if __name__ == "__main__":
    main()
