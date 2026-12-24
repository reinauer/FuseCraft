#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Assemble and sign the native FuseCraft application and its private runtime."""
import argparse
from datetime import datetime, timezone
import hashlib
import json
import os
from pathlib import Path
import plistlib
import re
import shutil
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "tools"))
import vendor_data  # noqa: E402
CONFIG = json.loads((ROOT / "cmake/macos-qt.json").read_text())
TOOLS = ("fusecraft", "cupl", "csim", "cbld", "backpin", "cfitr",
         "jedinspect", "jededit", "jedcompare", "jedsim", "jed2atf", "jed2pld", "jed2svf", "fit1502", "fit1504", "fit1508",
         "xc95fit", "max7fit", "machfitr")
MAGIC = {bytes.fromhex(value) for value in
         ("feedface", "feedfacf", "cefaedfe", "cffaedfe", "cafebabe", "bebafeca", "cafebabf", "bfbafeca")}
ENTITLEMENTS = ROOT / "packaging/macos"
STORE_AUTHORITIES = ("Apple Distribution:", "3rd Party Mac Developer Application:")
SPARKLE = "Sparkle.framework"
SPARKLE_LIBRARY = "@rpath/Sparkle.framework/Versions/B/Sparkle"
SPARKLE_PUBLIC_KEY = ROOT / "packaging/macos/sparkle-public-key.txt"
UPDATE_FEED = "https://github.com/reinauer/FuseCraft/releases/latest/download/appcast.xml"
# What the app takes from the build's share/fusecraft (tests/package_contents.py
# lists where each comes from).
SHARED_DATA = ("fusecraft.dl", "fusecraft.cat", "verilog", "help")


def environment(name, default=None):
    """$FUSECRAFT_<name>, or until 4.0 its LinCUPL name $LINCUPL_<name> with a warning."""
    value = os.environ.get("FUSECRAFT_" + name)
    if value is None and "LINCUPL_" + name in os.environ:
        print(f"warning: LINCUPL_{name} is deprecated; set FUSECRAFT_{name} instead", file=sys.stderr)
        value = os.environ["LINCUPL_" + name]
    return default if value is None else value



def build_version(build, requested=None):
    cache = (build / "CMakeCache.txt").read_text()
    match = re.search(r"^CMAKE_PROJECT_VERSION:STATIC=(\d+\.\d+\.\d+)$", cache, re.MULTILINE)
    if not match:
        raise ValueError("The build must contain a three-component project version")
    version = match.group(1)
    if requested is not None and requested != version:
        raise ValueError("The package version must match the configured application version")
    return version


def validate_version(version, build_number, previous=None):
    if not re.fullmatch(r"\d+\.\d+\.\d+", version):
        raise ValueError("The release version must have three numeric components")
    if not re.fullmatch(r"[1-9]\d{0,3}(?:\.\d{1,2}){0,2}", build_number):
        raise ValueError("The build number must be positive, with at most 4.2.2 digits")
    if previous is not None:
        validate_version(version, previous)
        if version_tuple(build_number) <= version_tuple(previous):
            raise ValueError("The build number must be newer than --previous-build-number")


def identity_details(identity, installer=False):
    command = ["security", "find-identity", "-v"]
    if not installer:
        command += ["-p", "codesigning"]
    identities = re.findall(r'\b([0-9A-Fa-f]{40}) "([^"\n]+)"', run(*command, capture=True))
    matches = [(digest.upper(), name) for digest, name in identities
               if identity == name or identity.upper() == digest.upper()]
    if len(matches) != 1:
        raise ValueError("Select one valid signing identity by its full name or SHA-1 fingerprint")
    return matches[0]


def read_profile(path):
    return plistlib.loads(run("security", "cms", "-D", "-i", path, capture=True).encode())


def profile_entitlements(profile, bundle_id, team_id, certificate, distribution, now=None):
    """Reject a profile for a different app, signer, team or distribution path."""
    now = now or datetime.now(timezone.utc)
    expires = profile.get("ExpirationDate")
    if not isinstance(expires, datetime) or expires.replace(tzinfo=timezone.utc) <= now:
        raise ValueError("The provisioning profile has expired or has no expiration date")
    if profile.get("Platform") != ["OSX"]:
        raise ValueError("A macOS provisioning profile is required")
    if team_id not in profile.get("TeamIdentifier", []):
        raise ValueError("The provisioning profile belongs to a different team")
    allowed = profile.get("Entitlements", {})
    app_id = allowed.get("com.apple.application-identifier")
    prefixes = profile.get("ApplicationIdentifierPrefix", [])
    if app_id not in [f"{prefix}.{bundle_id}" for prefix in prefixes]:
        raise ValueError("The provisioning profile must match the explicit bundle identifier")
    if allowed.get("com.apple.developer.team-identifier") != team_id:
        raise ValueError("The profile's team entitlement does not match --team-id")
    fingerprints = {hashlib.sha1(cert).hexdigest().upper()
                    for cert in profile.get("DeveloperCertificates", [])}
    if certificate.upper() not in fingerprints:
        raise ValueError("The signing certificate is not authorized by this provisioning profile")
    if distribution == "app-store":
        if (profile.get("ProvisionedDevices") is not None or profile.get("ProvisionsAllDevices")
                or allowed.get("com.apple.security.get-task-allow")
                or allowed.get("get-task-allow")):
            raise ValueError("An App Store distribution profile is required")
    entitlements = plistlib.loads((ENTITLEMENTS / "application.entitlements").read_bytes())
    entitlements["com.apple.application-identifier"] = app_id
    entitlements["com.apple.developer.team-identifier"] = team_id
    if allowed.get("beta-reports-active") is True:
        entitlements["beta-reports-active"] = True
    return entitlements


def signing_settings(args, build, metadata):
    if not re.fullmatch(r"[A-Za-z0-9-]+(?:\.[A-Za-z0-9-]+)+", args.bundle_id):
        raise ValueError("Use an explicit reverse-DNS bundle identifier")
    validate_version(args.version, args.build_number or args.version, args.previous_build_number)
    sandboxed = args.distribution != "direct"
    if not sandboxed:
        if args.profile or args.pkg or args.team_id:
            raise ValueError("Profile, team and installer options require a sandbox distribution")
        return None, None
    if metadata.get("appstore_compliant") is not True:
        raise ValueError("Rebuild Qt with App Store compliance enabled")
    cache = (build / "CMakeCache.txt").read_text()
    if not re.search(r"^FUSECRAFT_APP_STORE:BOOL=ON$", cache, re.MULTILINE):
        raise ValueError("Configure this build with -DFUSECRAFT_APP_STORE=ON")
    if args.distribution == "app-store" and (not args.build_number or not args.profile or not args.team_id):
        raise ValueError("App Store packaging requires --build-number, --profile and --team-id")
    if args.pkg and args.distribution != "app-store":
        raise ValueError("An upload package requires --distribution app-store")
    entitlements = plistlib.loads((ENTITLEMENTS / "application.entitlements").read_bytes())
    certificate = None
    if args.identity == "-":
        if args.distribution == "app-store" or args.profile or args.team_id:
            raise ValueError("This configuration requires an Apple signing identity")
    else:
        certificate, authority = identity_details(args.identity)
        if args.distribution == "app-store" and not authority.startswith(STORE_AUTHORITIES):
            raise ValueError("App Store builds require an Apple Distribution signing identity")
        if args.team_id and not authority.endswith(f"({args.team_id})"):
            raise ValueError("The signing identity belongs to a different team")
    if args.profile:
        if not args.team_id:
            raise ValueError("Specify --team-id with --profile")
        entitlements = profile_entitlements(read_profile(args.profile), args.bundle_id,
                                            args.team_id, certificate, args.distribution)
    if args.pkg:
        if args.pkg.exists():
            raise ValueError("The output installer package already exists")
        if not args.installer_identity:
            raise ValueError("Specify --installer-identity to sign the upload package")
        _, authority = identity_details(args.installer_identity, installer=True)
        if not authority.startswith("3rd Party Mac Developer Installer:") or not authority.endswith(f"({args.team_id})"):
            raise ValueError("The installer needs a Mac Installer Distribution identity from the same team")
    return entitlements, certificate


def run(*args, capture=False, **kwargs):
    result = subprocess.run([str(arg) for arg in args], check=True, text=True,
                            stdout=subprocess.PIPE if capture else None, **kwargs)
    return result.stdout if capture else None


def macho_files(root):
    for path in sorted(root.rglob("*")):
        if path.is_file() and not path.is_symlink():
            with path.open("rb") as stream:
                is_macho = stream.read(4) in MAGIC
            if is_macho:
                yield path


def dependencies(path):
    text = run("otool", "-L", path, capture=True)
    return set(line.strip().split(" (", 1)[0] for line in text.splitlines()
               if line.startswith("\t"))


def rpaths(path, architecture=None):
    selection = ("-arch", architecture) if architecture else ()
    return set(re.findall(r"cmd LC_RPATH\n.*?\n\s*path (.*?) \(offset",
                          run("otool", *selection, "-l", path, capture=True)))


def architecture_rpaths(path):
    architectures = run("lipo", "-archs", path, capture=True).split()
    if not architectures:
        raise RuntimeError(f"Cannot determine Mach-O architectures: {path}")
    return {architecture: rpaths(path, architecture) for architecture in architectures}


def replace_rpaths(path, current, wanted):
    for value in sorted(current):
        if value != wanted:
            run("install_name_tool", "-delete_rpath", value, path)
    # System-only helpers need no additional load commands. Some modules
    # have no header space for an unused framework search path.
    if wanted and wanted not in current:
        run("install_name_tool", "-add_rpath", wanted, path)


def update_framework_rpaths(path, uses_frameworks):
    wanted = "@executable_path/../Frameworks" if uses_frameworks else None
    slices = architecture_rpaths(path)
    current = next(iter(slices.values()))
    if all(paths == current for paths in slices.values()):
        replace_rpaths(path, current, wanted)
        return
    # install_name_tool applies every option to every slice. Different build
    # prefixes therefore need separate edits, including a wanted path that
    # already exists in only one architecture.
    mode = path.stat().st_mode & 0o7777
    with tempfile.TemporaryDirectory(prefix=".lincupl-rpaths-", dir=path.parent) as temporary:
        directory = Path(temporary)
        binaries = []
        for architecture, paths in slices.items():
            binary = directory / architecture
            run("lipo", path, "-thin", architecture, "-output", binary)
            replace_rpaths(binary, paths, wanted)
            binaries.append(binary)
        replacement = directory / "universal"
        run("lipo", "-create", *binaries, "-output", replacement)
        replacement.chmod(mode)
        os.replace(replacement, path)


def version_tuple(value):
    return tuple((list(map(int, value.split("."))) + [0, 0])[:3])


def signed_entitlements(path):
    value = run("codesign", "--display", "--entitlements", "-", "--xml", path, capture=True)
    return plistlib.loads(value.encode()) if value.strip() else {}


def signature_details(path):
    result = subprocess.run(["codesign", "--display", "--verbose=4", str(path)],
                            check=True, text=True, capture_output=True)
    return dict(re.findall(r"^([A-Za-z]+)=(.*)$", result.stderr, re.MULTILINE))


def helper_identifier(contents, path, bundle_id):
    if path.parent == contents / "MacOS":
        return f"{bundle_id}.{path.name}"
    if path.parent == contents / "Helpers" and path.name in (
            "icarus-iverilog", "icarus-vvp", "icarus-ivl", "icarus-ivlpp", "icarus-vhdlpp"):
        return f"{bundle_id}.icarus.{path.name.removeprefix('icarus-')}"
    if path.parent == contents / "Helpers/yosys/bin" and path.name in ("yosys", "yosys-abc"):
        return f"{bundle_id}.synthesis.{path.name}"
    if path == contents / "Helpers/ghdl/bin/ghdl":
        return f"{bundle_id}.synthesis.ghdl"
    return None


def verify_sandbox(app, info, binaries):
    mode = info.get("FuseCraftDistributionChannel", "direct")
    if mode == "direct":
        return
    if mode not in ("sandbox", "app-store"):
        raise ValueError("Unknown bundle distribution channel")
    contents = app / "Contents"
    helper = plistlib.loads((ENTITLEMENTS / "helper.entitlements").read_bytes())
    expected = plistlib.loads((ENTITLEMENTS / "application.entitlements").read_bytes())
    signature = signature_details(app)
    if signature.get("Identifier") != info["CFBundleIdentifier"]:
        raise ValueError("The signed app identifier differs from Info.plist")
    profile = contents / "embedded.provisionprofile"
    if mode == "app-store" and not profile.is_file():
        raise ValueError("The App Store bundle has no provisioning profile")
    if profile.is_file():
        with tempfile.TemporaryDirectory(prefix="fusecraft-certificate-") as temporary:
            prefix = Path(temporary) / "certificate"
            run("codesign", "--display", f"--extract-certificates={prefix}", app)
            certificate = hashlib.sha1(Path(str(prefix) + "0").read_bytes()).hexdigest()
        expected = profile_entitlements(read_profile(profile), info["CFBundleIdentifier"],
                                        signature.get("TeamIdentifier"), certificate, mode)
    if mode == "app-store":
        result = subprocess.run(["codesign", "--display", "--verbose=4", str(app)],
                                check=True, text=True, capture_output=True)
        authorities = re.findall(r"^Authority=(.*)$", result.stderr, re.MULTILINE)
        if not authorities or not authorities[0].startswith(STORE_AUTHORITIES):
            raise ValueError("The bundle does not have an App Store distribution signature")
    if signed_entitlements(app) != expected:
        raise ValueError("The app signature has unexpected or missing sandbox entitlements")
    for path in binaries:
        if path == contents / "MacOS/fusecraft":
            continue
        identifier = helper_identifier(contents, path, info["CFBundleIdentifier"])
        is_helper = identifier is not None
        if signed_entitlements(path) != (helper if is_helper else {}):
            raise ValueError(f"Unexpected or missing entitlements: {path}")
        details = signature_details(path)
        if details.get("TeamIdentifier") != signature.get("TeamIdentifier"):
            raise ValueError(f"A nested executable was signed by a different team: {path}")
        if is_helper and details.get("Identifier") != identifier:
            raise ValueError(f"Unexpected helper signing identifier: {path}")
    print(f"Verified {mode} entitlements and nested signatures")


def verify(app):
    """Check every architecture, including the frameworks and Qt plugins."""
    contents = app / "Contents"
    info = plistlib.loads((contents / "Info.plist").read_bytes())
    target = version_tuple(info["LSMinimumSystemVersion"])
    expected_arches = set(CONFIG["architectures"])
    binaries = list(macho_files(contents))
    if not binaries:
        raise RuntimeError("No Mach-O executables found")
    for path in binaries:
        arches = set(run("lipo", "-archs", path, capture=True).split())
        if not expected_arches.issubset(arches):
            raise RuntimeError(f"Missing architectures in {path}: {expected_arches - arches}")
        commands = run("otool", "-l", path, capture=True)
        minimums = re.findall(r"\bminos (\d+(?:\.\d+)*)", commands)
        minimums += re.findall(r"cmd LC_VERSION_MIN_MACOSX\n\s*cmdsize \d+\n\s*version (\S+)", commands)
        if len(minimums) != len(arches) or any(version_tuple(v) > target for v in minimums):
            raise RuntimeError(f"Invalid macOS deployment versions in {path}: {minimums}")
        for dependency in dependencies(path):
            if dependency.startswith(("/usr/lib/", "/System/Library/")):
                continue
            if dependency.startswith("@rpath/"):
                resolved = contents / "Frameworks" / dependency[len("@rpath/"):]
            elif dependency.startswith("@loader_path/"):
                resolved = path.parent / dependency[len("@loader_path/"):]
            elif dependency.startswith("@executable_path/"):
                resolved = contents / "MacOS" / dependency[len("@executable_path/"):]
            else:
                raise RuntimeError(f"External dependency in {path}: {dependency}")
            if not resolved.exists() or not resolved.resolve().is_relative_to(contents.resolve()):
                raise RuntimeError(f"Dependency leaves the bundle or is missing: {resolved}")
        for value in rpaths(path):
            if not value.startswith(("@loader_path/", "@executable_path/")):
                raise RuntimeError(f"External runtime search path in {path}: {value}")
    for tool in TOOLS:
        if not os.access(contents / "MacOS" / tool, os.X_OK):
            raise RuntimeError(f"Missing executable: {tool}")
    for tool in ("bin/iverilog", "bin/vvp", "lib/ivl/ivl", "lib/ivl/ivlpp"):
        if not os.access(contents / "Resources/iverilog" / tool, os.X_OK):
            raise RuntimeError(f"Missing bundled timing simulator: {tool}")
    if not os.access(contents / "Resources/share/fusecraft/ghdl/bin/ghdl", os.X_OK):
        raise RuntimeError("Missing bundled VHDL synthesis runtime")
    for resource in ("FuseCraft.icns", "share/fusecraft/fusecraft.dl", "share/fusecraft/fusecraft.cat",
                     "share/fusecraft/help/index.html",
                     "share/fusecraft/verilog/atf150x_cells.v", "share/fusecraft/verilog/xc95xl_cells.v",
                     "share/fusecraft/verilog/lc4k_cells.v",
                     "share/fusecraft/verilog/fusecraft_timing_checks.v",
                     "licenses/Qt/SOURCE.md", "licenses/Qt/LICENSES/LGPL-3.0-only.txt",
                     "licenses/Qt/LICENSES/GPL-3.0-only.txt", "licenses/Qt/source/clang-acle.patch",
                     "licenses/Qt/source/tools/macos-build-qt.py", "licenses/Qt/source/cmake/macos-qt.json",
                     "licenses/Qt/source/cmake/qt-notices.py",
                     "licenses/Icarus/iverilog-v13_0-sources.tar.gz",
                     "share/fusecraft/ghdl/lincupl-ghdl.json",
                     "licenses/GHDL/ghdl-6.1.0-sources.tar.gz", "licenses/GHDL/LICENSES.txt",
                     "licenses/Icarus/source-manifest.json", "licenses/Icarus/licenses/COPYING",
                     "licenses/Yosys/LICENSES.txt", "licenses/Yosys/source-manifest.json",
                     "licenses/GHDL/source-manifest.json", "licenses/GHDL/COPYING.RUNTIME",
                     "LICENSE", "espresso-COPYRIGHT.txt", "openmachxl-LICENSE.txt", "prjcombine-LICENSE.txt",
                     "re4k-LICENSE.txt"):
        if not (contents / "Resources" / resource).is_file():
            raise RuntimeError(f"Missing resource: {resource}")
    vendor = vendor_data.find(contents)
    if vendor:
        raise RuntimeError(f"WinCUPL files in the application: {vendor}")
    installer = contents / "Resources/install-command-line-tools.sh"
    if info.get("FuseCraftDistributionChannel") == "direct" and not os.access(installer, os.X_OK):
        raise RuntimeError("The direct-download app has no command-line installer")
    if info.get("FuseCraftDistributionChannel") in ("sandbox", "app-store") and installer.exists():
        raise RuntimeError("A sandboxed app must not install standalone command-line helpers")
    if (contents / "Frameworks" / SPARKLE).exists():
        if info.get("FuseCraftDistributionChannel") != "direct":
            raise RuntimeError("Only the direct-download app may carry Sparkle")
        if not info.get("SUFeedURL", "").startswith("https://") or not info.get("SUPublicEDKey"):
            raise RuntimeError("Sparkle needs an https SUFeedURL and SUPublicEDKey in Info.plist")
        if (contents / "Frameworks" / SPARKLE / "Versions/B/XPCServices").exists():
            raise RuntimeError("The direct-download app must not carry Sparkle's XPC services")
        if not (contents / "Resources/licenses/Sparkle/LICENSE.txt").is_file():
            raise RuntimeError("Missing resource: licenses/Sparkle/LICENSE.txt")
    run("codesign", "--verify", "--deep", "--strict", app)
    verify_sandbox(app, info, binaries)
    print(f"Verified {len(binaries)} Mach-O files: universal, macOS {info['LSMinimumSystemVersion']}, self-contained")


def command_line_installer(resources):
    source = ROOT / "packaging/macos/install-command-line-tools.sh"
    installer = resources / source.name
    installer.write_text(source.read_text().replace("@FUSECRAFT_TOOLS@", " ".join(TOOLS)))
    installer.chmod(0o755)


def qt_licenses(prefix, destination):
    """Include notices and a complete rebuild recipe without the Qt archive."""
    licenses = prefix / "licenses"
    recipe = licenses / "source"
    metadata = json.loads((prefix / "lincupl-qt.json").read_text())
    for name in ("clang-acle.patch", "macos-build-qt.py", "macos-qt.json"):
        if not (recipe / name).is_file():
            raise RuntimeError(f"The private Qt prefix is missing its build recipe: {name}")
    text = (ROOT / "packaging/macos/qt-source.md.in").read_text()
    for key in ("version", "source_url", "sha256"):
        text = text.replace("@QT_" + key.upper() + "@", metadata[key])
    shutil.copytree(licenses, destination,
                    ignore=lambda path, names: ["source"] if Path(path) == licenses else [])
    source = destination / "source"
    (source / "tools").mkdir(parents=True)
    (source / "cmake").mkdir()
    shutil.copy2(recipe / "clang-acle.patch", source)
    shutil.copy2(recipe / "macos-build-qt.py", source / "tools")
    shutil.copy2(recipe / "macos-qt.json", source / "cmake")
    shutil.copy2(ROOT / "cmake/qt-notices.py", source / "cmake")
    shutil.copy2(prefix / "lincupl-qt.json", destination / "build.json")
    (destination / "SOURCE.md").write_text(text)


def copy_icarus_runtime(prefix, destination, helpers):
    # Keep the compiler-development tools and universal static archives out
    # of the application. Only the runtime modules need relocation/signing.
    binaries = destination / "bin"
    binaries.mkdir(parents=True, exist_ok=True)
    for name in ("iverilog", "vvp"):
        shutil.copy2(prefix / "bin" / name, binaries / name)
    shutil.copytree(prefix / "lib/ivl", destination / "lib/ivl")
    # Code directories must contain code, not target configuration or data.
    # Keep a flat set of signed helpers and expose the upstream runtime
    # layout through relative links in Resources.
    helpers.mkdir(parents=True, exist_ok=True)
    for path in macho_files(destination):
        target = helpers / f"icarus-{path.name}"
        if target.exists():
            raise RuntimeError(f"Duplicate bundled timing module: {path.name}")
        path.rename(target)
        path.symlink_to(os.path.relpath(target, path.parent))


def copy_yosys_runtime(prefix, destination, helpers):
    """Preserve Yosys' executable-relative data lookup after signing."""
    binaries = helpers / "yosys/bin"
    binaries.mkdir(parents=True, exist_ok=True)
    (destination / "bin").mkdir(parents=True, exist_ok=True)
    names = ["yosys"]
    if (prefix / "bin/yosys-abc").is_file():
        names.append("yosys-abc")
    for name in names:
        target = binaries / name
        shutil.copy2(prefix / "bin" / name, target)
        path = destination / "bin" / name
        path.symlink_to(os.path.relpath(target, path.parent))
    data = destination / "share/yosys"
    shutil.copytree(prefix / "share/yosys", data)
    # Resolving the executable symlink must still find ../share/yosys;
    # resources remain outside the nested code directories.
    search = binaries.parent / "share/yosys"
    search.parent.mkdir(parents=True, exist_ok=True)
    search.symlink_to(os.path.relpath(data, search.parent), target_is_directory=True)
    shutil.copy2(prefix / "lincupl-yosys.json", destination)


def copy_ghdl_runtime(prefix, destination, helpers):
    """Keep the analysis libraries relative to both executable entry paths."""
    binaries = helpers / "ghdl/bin"
    binaries.mkdir(parents=True, exist_ok=True)
    (destination / "bin").mkdir(parents=True, exist_ok=True)
    target = binaries / "ghdl"
    shutil.copy2(prefix / "bin/ghdl", target)
    link = destination / "bin/ghdl"
    link.symlink_to(os.path.relpath(target, link.parent))
    libraries = destination / "lib"
    shutil.copytree(prefix / "lib", libraries)
    # GHDL can resolve the program symlink before locating its libraries.
    search = binaries.parent / "lib"
    search.symlink_to(os.path.relpath(libraries, search.parent), target_is_directory=True)
    shutil.copy2(prefix / "lincupl-ghdl.json", destination)


def bundle(args):
    build, prefix, destination = args.build.resolve(), args.qt.resolve(), args.output.resolve()
    args.version = build_version(build, args.version)
    metadata = json.loads((prefix / "lincupl-qt.json").read_text())
    if any(metadata.get(key) != value for key, value in CONFIG.items()):
        raise RuntimeError("Qt prefix does not match cmake/macos-qt.json; rebuild it")
    entitlements, certificate = signing_settings(args, build, metadata)
    app = destination / "FuseCraft.app"
    if app.exists():
        raise RuntimeError(f"Output already exists; choose a new output directory: {app}")
    contents = app / "Contents"
    binaries, resources = contents / "MacOS", contents / "Resources"
    frameworks, plugins = contents / "Frameworks", contents / "PlugIns"
    for directory in (binaries, resources, frameworks, plugins):
        directory.mkdir(parents=True, exist_ok=True)
    for name in TOOLS:
        shutil.copy2(build / "bin" / name, binaries / name)
    # Only FuseCraft's own data: the build's share/fusecraft also holds the
    # WinCUPL files wincupl-extract-data stages for the tests. Icarus, Yosys
    # and GHDL are copied below from their prefixes.
    shared = build / "share/fusecraft"
    (resources / "share/fusecraft").mkdir(parents=True)
    for name in SHARED_DATA:
        if (shared / name).is_dir():
            shutil.copytree(shared / name, resources / "share/fusecraft" / name)
        elif (shared / name).is_file():
            shutil.copy2(shared / name, resources / "share/fusecraft" / name)
    icarus = args.icarus.resolve()
    icarus_metadata = json.loads((icarus / "lincupl-icarus.json").read_text())
    if (icarus_metadata.get("target") != "native" or
            version_tuple(icarus_metadata.get("macos_deployment_target", "99")) >
            version_tuple(CONFIG["deployment_target"])):
        raise RuntimeError("Rebuild the bundled timing simulator for the macOS release baseline")
    runtime = resources / "iverilog"
    copy_icarus_runtime(icarus, runtime, contents / "Helpers")
    shutil.copytree(icarus / "share/lincupl/icarus-sources", resources / "licenses/Icarus")
    shutil.copy2(icarus / "lincupl-icarus.json", runtime)
    yosys = args.yosys.resolve()
    yosys_metadata = json.loads((yosys / "lincupl-yosys.json").read_text())
    if (yosys_metadata.get("target") != "Darwin" or
            version_tuple(yosys_metadata.get("macos_deployment_target", "99")) >
            version_tuple(CONFIG["deployment_target"])):
        raise RuntimeError("Rebuild the bundled synthesis tools for the macOS release baseline")
    synthesis = resources / "share/fusecraft/yosys"
    copy_yosys_runtime(yosys, synthesis, contents / "Helpers")
    notices = resources / "licenses/Yosys"
    shutil.copytree(yosys / "sources", notices)
    (synthesis / "sources").symlink_to(os.path.relpath(notices, synthesis), target_is_directory=True)
    ghdl = args.ghdl.resolve()
    ghdl_metadata = json.loads((ghdl / "lincupl-ghdl.json").read_text())
    if (ghdl_metadata.get("target") != "Darwin" or
            version_tuple(ghdl_metadata.get("macos_deployment_target", "99")) >
            version_tuple(CONFIG["deployment_target"])):
        raise RuntimeError("Rebuild the bundled VHDL runtime for the macOS release baseline")
    vhdl_runtime = resources / "share/fusecraft/ghdl"
    copy_ghdl_runtime(ghdl, vhdl_runtime, contents / "Helpers")
    vhdl_notices = resources / "licenses/GHDL"
    shutil.copytree(ghdl / "sources", vhdl_notices)
    (vhdl_runtime / "sources").symlink_to(os.path.relpath(vhdl_notices, vhdl_runtime), target_is_directory=True)
    shutil.copy2(ROOT / "packaging/macos/FuseCraft.icns", resources)
    shutil.copy2(ROOT / "LICENSE", resources / "LICENSE")
    shutil.copy2(ROOT / "third_party/espresso/COPYRIGHT", resources / "espresso-COPYRIGHT.txt")
    shutil.copy2(ROOT / "third_party/openmachxl/LICENSE", resources / "openmachxl-LICENSE.txt")
    shutil.copy2(ROOT / "third_party/prjcombine/LICENSE-0BSD.txt", resources / "prjcombine-LICENSE.txt")
    shutil.copy2(ROOT / "third_party/re4k/LICENSE-MIT.txt", resources / "re4k-LICENSE.txt")
    qt_licenses(prefix, resources / "licenses/Qt")
    shutil.copy2(ROOT / "doc/macos.md", resources / "MACOS.md")
    if args.distribution == "direct":
        command_line_installer(resources)
    # The companion simulator and compiler tools use this same runtime.
    (contents / "Resources/qt.conf").write_text("[Paths]\nPlugins = PlugIns\n")
    for category, names in {"platforms": ("qcocoa", "qoffscreen"),
                            "styles": ("qmacstyle",),
                            "imageformats": ("qgif", "qico", "qjpeg",)}.items():
        for name in names:
            source = prefix / "plugins" / category / f"lib{name}.dylib"
            if not source.is_file():
                raise RuntimeError(f"Missing Qt plugin: {source}")
            target = plugins / category / source.name
            target.parent.mkdir(exist_ok=True)
            shutil.copy2(source, target)
    # In-app updates: a build linked with Sparkle gets the framework, without
    # its headers and without the XPC services, which only sandboxed apps use.
    sparkle = SPARKLE_LIBRARY in dependencies(binaries / "fusecraft")
    if sparkle:
        if args.distribution != "direct":
            raise ValueError("Only the direct-download app updates itself; rebuild without Sparkle")
        if not args.sparkle or not (args.sparkle / "Versions/B/Sparkle").is_file():
            raise ValueError("This build links Sparkle; pass --sparkle PATH/Sparkle.framework")
        # The release archive has its license beside the framework.
        sparkle_license = args.sparkle.parent / "LICENSE"
        if not sparkle_license.is_file():
            raise ValueError(f"Sparkle's license is missing: {sparkle_license} "
                             "(extract LICENSE from the Sparkle release archive)")
        (resources / "licenses/Sparkle").mkdir(parents=True)
        shutil.copy2(sparkle_license, resources / "licenses/Sparkle/LICENSE.txt")
        shutil.copytree(args.sparkle, frameworks / SPARKLE, symlinks=True,
                        ignore=shutil.ignore_patterns("Headers", "PrivateHeaders", "Modules",
                                                      "XPCServices", "_CodeSignature"))
    # Sparkle is used as shipped; only the app's own code and Qt are relinked.
    queue = [path for path in macho_files(contents) if not path.is_relative_to(frameworks / SPARKLE)]
    visited = set()
    while queue:
        path = queue.pop()
        if path in visited:
            continue
        visited.add(path)
        uses_frameworks = False
        for dependency in dependencies(path):
            if dependency.startswith(("/usr/lib/", "/System/Library/")):
                continue
            uses_frameworks = True
            if dependency.startswith("@rpath/"):
                relative = Path(dependency[len("@rpath/"):])
            elif dependency.startswith(str(prefix / "lib") + "/"):
                relative = Path(dependency).relative_to(prefix / "lib")
            else:
                raise RuntimeError(f"Unexpected runtime dependency in {path}: {dependency}")
            target = frameworks / relative
            if not target.exists():
                if relative.parts[0].endswith(".framework"):
                    shutil.copytree(prefix / "lib" / relative.parts[0], frameworks / relative.parts[0],
                                    symlinks=True, ignore=shutil.ignore_patterns(
                                        "Headers", "PrivateHeaders", "Modules", "*.prl", "_CodeSignature"))
                    queue.extend(macho_files(frameworks / relative.parts[0]))
                else:
                    shutil.copy2(prefix / "lib" / relative, target)
                    queue.append(target)
            replacement = "@rpath/" + relative.as_posix()
            if dependency != replacement:
                run("install_name_tool", "-change", dependency, replacement, path)
        if path.is_relative_to(frameworks):
            run("install_name_tool", "-id", "@rpath/" + path.relative_to(frameworks).as_posix(), path)
        update_framework_rpaths(path, uses_frameworks)
    info = {
        "CFBundleName": "FuseCraft", "CFBundleDisplayName": "FuseCraft",
        "CFBundleIdentifier": args.bundle_id, "CFBundleExecutable": "fusecraft",
        "CFBundlePackageType": "APPL", "CFBundleIconFile": "FuseCraft.icns",
        "CFBundleShortVersionString": args.version,
        "CFBundleVersion": args.build_number or args.version,
        "LSMinimumSystemVersion": CONFIG["deployment_target"],
        "LSApplicationCategoryType": "public.app-category.developer-tools",
        "NSHighResolutionCapable": True,
        "NSHumanReadableCopyright": "Copyright 2026 FuseCraft team",
        "FuseCraftDistributionChannel": args.distribution,
        **({"ITSAppUsesNonExemptEncryption": False} if args.distribution == "app-store" else {}),
        **({"SUFeedURL": args.update_feed,
            "SUPublicEDKey": SPARKLE_PUBLIC_KEY.read_text().strip()} if sparkle else {}),
        "CFBundleDocumentTypes": [
            {"CFBundleTypeName": "CUPL source",
             "CFBundleTypeRole": "Editor", "LSHandlerRank": "Alternate",
             "CFBundleTypeExtensions": ["pld", "dev", "jed", "abs"]},
            # Test vectors open in the editor (Run > Waveform Editor shows
            # them as waveforms); a .wo file opens in the waveform editor.
            {"CFBundleTypeName": "CUPL simulation input",
             "CFBundleTypeRole": "Editor", "LSHandlerRank": "Alternate",
             "CFBundleTypeExtensions": ["si"]},
            {"CFBundleTypeName": "CUPL simulation output",
             "CFBundleTypeRole": "Viewer", "LSHandlerRank": "Alternate",
             "CFBundleTypeExtensions": ["so", "wo"]},
            {"CFBundleTypeName": "ABEL-HDL source",
             "CFBundleTypeRole": "Editor", "LSHandlerRank": "Alternate",
             "CFBundleTypeExtensions": ["abl"]},
            {"CFBundleTypeName": "PALASM source",
             "CFBundleTypeRole": "Editor", "LSHandlerRank": "Alternate",
             "CFBundleTypeExtensions": ["pds"]},
            {"CFBundleTypeName": "Verilog source",
             "CFBundleTypeRole": "Editor", "LSHandlerRank": "Alternate",
             "CFBundleTypeExtensions": ["v", "sv"]},
            {"CFBundleTypeName": "VHDL source",
             "CFBundleTypeRole": "Editor", "LSHandlerRank": "Alternate",
             "CFBundleTypeExtensions": ["vhd", "vhdl"]}],
    }
    (contents / "Info.plist").write_bytes(plistlib.dumps(info))
    if args.profile:
        shutil.copy2(args.profile, contents / "embedded.provisionprofile")
    signing = ["--force", "--sign", certificate or args.identity]
    if args.identity != "-":
        signing += ["--options", "runtime", "--timestamp"]
    with tempfile.TemporaryDirectory(prefix="fusecraft-signing-") as temporary:
        app_entitlements = Path(temporary) / "application.entitlements"
        if entitlements:
            app_entitlements.write_bytes(plistlib.dumps(entitlements))
        for path in macho_files(contents):
            # Sign nested code before the enclosing app; libraries have no entitlements.
            if path == binaries / "fusecraft":
                continue
            options = []
            identifier = helper_identifier(contents, path, args.bundle_id)
            if entitlements and identifier:
                options = ["--identifier", identifier,
                           "--entitlements", ENTITLEMENTS / "helper.entitlements"]
            run("codesign", *signing, *options, path)
        if sparkle:
            # A nested app is sealed as a bundle before its framework.
            run("codesign", *signing, frameworks / SPARKLE / "Versions/B/Updater.app")
        for framework in sorted(frameworks.glob("*.framework")):
            run("codesign", *signing, framework)
        options = ["--entitlements", app_entitlements] if entitlements else []
        run("codesign", *signing, *options, app)
    verify(app)
    if args.pkg:
        args.pkg.parent.mkdir(parents=True, exist_ok=True)
        run("productbuild", "--sign", args.installer_identity, "--component", app,
            "/Applications", args.pkg)
        run("pkgutil", "--check-signature", args.pkg)
        print(f"App Store upload package: {args.pkg}")
    print(app)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--build", type=Path, default=ROOT / "build/macos")
    parser.add_argument("--qt", type=Path, default=ROOT / "build/macos-qt/install")
    parser.add_argument("--icarus", type=Path, default=ROOT / "build/icarus-native/install")
    parser.add_argument("--yosys", type=Path, default=ROOT / "build/yosys-native/install")
    parser.add_argument("--ghdl", type=Path, default=ROOT / "build/ghdl-native/install")
    parser.add_argument("--output", type=Path, default=ROOT / "build/package")
    parser.add_argument("--version", help="Release version; must match the configured build (the default)")
    parser.add_argument("--build-number", help="CFBundleVersion, increment for each uploaded build")
    parser.add_argument("--previous-build-number", help="Reject non-increasing build numbers")
    parser.add_argument("--bundle-id", default="org.lincupl.LinCUPL")
    parser.add_argument("--distribution", choices=("direct", "sandbox", "app-store"), default="direct")
    parser.add_argument("--identity", default=environment("CODESIGN_IDENTITY", "-"))
    parser.add_argument("--team-id", default=environment("TEAM_ID"))
    parser.add_argument("--profile", type=Path, help="Apple-signed macOS provisioning profile")
    parser.add_argument("--pkg", type=Path, help="Create a signed App Store upload package")
    parser.add_argument("--installer-identity", default=environment("INSTALLER_IDENTITY"))
    parser.add_argument("--verify", type=Path)
    parser.add_argument("--sparkle", type=Path, default=environment("SPARKLE_FRAMEWORK"),
                        help="Sparkle.framework to embed when the build links it")
    parser.add_argument("--update-feed", default=UPDATE_FEED, help="Sparkle appcast URL (SUFeedURL)")
    args = parser.parse_args()
    if sys.platform != "darwin":
        parser.error("macOS packaging requires macOS")
    if args.verify:
        verify(args.verify.resolve())
    else:
        bundle(args)


if __name__ == "__main__":
    main()
