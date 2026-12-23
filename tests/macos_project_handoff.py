#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Reject malformed helper handoffs before opening any project files."""
import base64
import os
import plistlib
import subprocess
import sys

binary = sys.argv[1]
def run(payload):
    env = dict(os.environ)
    env.pop("FUSECRAFT_PROJECT_ACCESS", None)
    if payload is not None:
        env["FUSECRAFT_PROJECT_ACCESS"] = payload
    return subprocess.run([binary, "--version"], env=env, capture_output=True, timeout=10)

def encoded(value):
    return base64.b64encode(plistlib.dumps(value)).decode()

for payload in (None, encoded([])):
    result = run(payload)
    assert result.returncode == 0, result.stderr
for payload in ("!not-base64!", encoded({}), encoded(["not bookmark data"]),
                encoded([b"invalid bookmark"]), encoded([b""] * 65)):
    result = run(payload)
    assert result.returncode == 78, (result.returncode, result.stderr)
    assert b"could not restore project folder access" in result.stderr
print("Malformed helper handoffs rejected; empty handoffs accepted")
