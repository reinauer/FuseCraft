# SPDX-License-Identifier: BSD-2-Clause
"""Credentials for Apple's notary service: a keychain profile or an API key.

Locally a notarytool keychain profile is convenient; in CI the App Store
Connect API key (.p8 file, key ID and issuer ID) is used instead.
"""
import json
import os
import subprocess
import sys


def environment(name, default=None):
    """$FUSECRAFT_<name>, or until 4.0 its LinCUPL name $LINCUPL_<name> with a warning."""
    value = os.environ.get("FUSECRAFT_" + name)
    if value is None and "LINCUPL_" + name in os.environ:
        print(f"warning: LINCUPL_{name} is deprecated; set FUSECRAFT_{name} instead", file=sys.stderr)
        value = os.environ["LINCUPL_" + name]
    return default if value is None else value


def add_arguments(parser):
    parser.add_argument("--notary-profile", default=environment("NOTARY_PROFILE"),
                        help="notarytool keychain profile")
    parser.add_argument("--notary-key", default=environment("NOTARY_KEY"),
                        help="App Store Connect API key (.p8)")
    parser.add_argument("--notary-key-id", default=environment("NOTARY_KEY_ID"))
    parser.add_argument("--notary-issuer", default=environment("NOTARY_ISSUER"))


def credentials(args):
    """notarytool options, or None when no notarization was asked for."""
    key = (args.notary_key, args.notary_key_id, args.notary_issuer)
    if args.notary_profile and any(key):
        raise ValueError("Use either a notary profile or an API key, not both")
    if args.notary_profile:
        return ["--keychain-profile", args.notary_profile]
    if any(key):
        if not all(key):
            raise ValueError("An API key needs --notary-key, --notary-key-id and --notary-issuer")
        return ["--key", args.notary_key, "--key-id", args.notary_key_id, "--issuer", args.notary_issuer]
    return None


def submit(path, options):
    """Submit and wait; a rejected submission fails with Apple's log."""
    result = subprocess.run(["xcrun", "notarytool", "submit", str(path), *map(str, options),
                             "--wait", "--output-format", "json"], text=True, capture_output=True)
    print(result.stdout.strip())
    status = ""
    if result.returncode == 0:
        reply = json.loads(result.stdout)
        status = reply.get("status", "")
        if status == "Accepted":
            return
        subprocess.run(["xcrun", "notarytool", "log", reply.get("id", ""), *map(str, options)])
    raise RuntimeError(f"Notarization of {path} failed: {status or result.stderr.strip()}")
