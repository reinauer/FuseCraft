#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Exercise a signed sandbox app with one native folder selection."""
import argparse
import os
from pathlib import Path
import plistlib
import subprocess
import tempfile


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("app", type=Path)
    parser.add_argument("--architecture", choices=("arm64", "x86_64"))
    parser.add_argument("--file-only", action="store_true",
                        help="Test document opening and exact-file access without a folder picker")
    args = parser.parse_args()
    app = args.app.resolve()
    info = plistlib.loads((app / "Contents/Info.plist").read_bytes())
    if info.get("FuseCraftDistributionChannel") != "sandbox":
        parser.error("Use a local --distribution sandbox package")
    env = dict(os.environ)
    for key in tuple(env):
        if key.startswith(("QT_", "DYLD_", "FUSECRAFT_", "LINCUPL_")) or key in (
                "LIBCUPL", "FITTERDIR", "QTDIR", "CFFIXED_USER_HOME"):
            env.pop(key)
    env["PATH"] = "/usr/bin:/bin:/usr/sbin:/sbin"
    command = [str(app / "Contents/MacOS/fusecraft")]
    if args.architecture:
        command = ["/usr/bin/arch", "-" + args.architecture] + command
    # /private/tmp is outside the application's private sandbox container.
    with tempfile.TemporaryDirectory(prefix="FuseCraft sandbox ", dir="/private/tmp") as temporary:
        if not args.file_only:
            project = Path(temporary) / "Project"
            for folder in (project, Path(str(project) + "-unrelated")):
                folder.mkdir()
                (folder / "permission-probe").write_text("FuseCraft sandbox probe\n")
            print(f"In the Open Project Folder dialog, choose:\n{project}", flush=True)
            for mode in ("--sandbox-workflow", "--sandbox-restore"):
                subprocess.run(command + [mode, str(project)], env=env, check=True, timeout=150)
            for name in ("workflow.jed", "workflow.wo", "workflow.png", "nested.jed",
                         "nested-timing.vcd", "nested-restored-timing.vcd",
                         "xc-timing.vcd", "xc-restored-timing.vcd"):
                if (project / name).stat().st_size == 0:
                    raise AssertionError(f"Empty workflow artifact: {name}")

        # A helper inherits its parent's existing grants, so a child of the
        # folder workflow cannot prove file-only access. Launch another main
        # app with a normal macOS document-open event and isolated test settings.
        single = Path(temporary) / "Single File"
        single.mkdir()
        selected = single / "selected.si"
        selected.write_text("ORDER: a, b, y;\nVECTORS:\n00 L\n11 H\n")
        (single / "permission-probe").write_text("FuseCraft sibling access probe\n")
        output, errors = Path(temporary) / "stdout", Path(temporary) / "stderr"
        launch = ["/usr/bin/open", "-n", "-W", "-a", str(app),
                  "--stdout", str(output), "--stderr", str(errors)]
        if args.architecture:
            launch += ["--arch", args.architecture]
        launch += [str(selected), "--args", "--sandbox-file-workflow"]
        subprocess.run(launch, env=env, check=True, timeout=150)
        log = output.read_text() + errors.read_text()
        print(log, end="", flush=True)
        # open reports launch success, not the application's exit status.
        if "[FAIL]" in log or "[PASS] The waveform editor saves the selected file without gaining sibling access" not in log:
            raise AssertionError("The exact-file workflow did not finish successfully")
        subprocess.run(command + ["--sandbox-file-restore", str(selected)],
                       env=env, check=True, timeout=150)
    print("Sandbox access and persistent bookmarks pass")


if __name__ == "__main__":
    main()
