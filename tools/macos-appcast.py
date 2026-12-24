#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Sign a release DMG for Sparkle and write the update feed (appcast.xml).

The feed holds one item, the release itself; the app reads it from the
latest GitHub release. The EdDSA signature is made with Sparkle's
sign_update and checked against packaging/macos/sparkle-public-key.txt
before the feed is written, so a wrong key fails the release instead of
every later update.
"""
import argparse
import base64
from email.utils import formatdate
import hashlib
from pathlib import Path
import plistlib
import re
import subprocess
import tempfile
from xml.sax.saxutils import escape, quoteattr

ROOT = Path(__file__).resolve().parents[1]
PUBLIC_KEY = ROOT / "packaging/macos/sparkle-public-key.txt"

# Ed25519 signature verification (RFC 8032, section 5.1.7), so that the check
# needs neither OpenSSL 3 nor extra Python packages: macOS ships LibreSSL,
# which has no Ed25519. Speed does not matter for one signature.
_P = 2**255 - 19
_L = 2**252 + 27742317777372353535851937790883648493
_D = -121665 * pow(121666, _P - 2, _P) % _P
_SQRT_M1 = pow(2, (_P - 1) // 4, _P)


def _recover_x(y, sign):
    if y >= _P:
        return None
    x2 = (y * y - 1) * pow(_D * y * y + 1, _P - 2, _P) % _P
    if x2 == 0:
        return None if sign else 0
    x = pow(x2, (_P + 3) // 8, _P)
    if (x * x - x2) % _P:
        x = x * _SQRT_M1 % _P
    if (x * x - x2) % _P:
        return None
    return _P - x if (x & 1) != sign else x


def _point(x, y):
    return (x, y, 1, x * y % _P)


def _add(a, b):
    p1 = (a[1] - a[0]) * (b[1] - b[0]) % _P
    p2 = (a[1] + a[0]) * (b[1] + b[0]) % _P
    p3 = 2 * a[3] * b[3] * _D % _P
    p4 = 2 * a[2] * b[2] % _P
    e, f, g, h = p2 - p1, p4 - p3, p4 + p3, p2 + p1
    return (e * f % _P, g * h % _P, f * g % _P, e * h % _P)


def _multiply(scalar, point):
    result = (0, 1, 1, 0)
    while scalar:
        if scalar & 1:
            result = _add(result, point)
        point = _add(point, point)
        scalar >>= 1
    return result


def _decompress(data):
    y = int.from_bytes(data, "little")
    sign, y = y >> 255, y & ((1 << 255) - 1)
    x = _recover_x(y, sign)
    return None if x is None else _point(x, y)


def _same(a, b):
    return (a[0] * b[2] - b[0] * a[2]) % _P == 0 and (a[1] * b[2] - b[1] * a[2]) % _P == 0


_BASE_Y = 4 * pow(5, _P - 2, _P) % _P
_BASE = _point(_recover_x(_BASE_Y, 0), _BASE_Y)


def ed25519_verify(public, message, signature):
    if len(public) != 32 or len(signature) != 64:
        return False
    key, r = _decompress(public), _decompress(signature[:32])
    s = int.from_bytes(signature[32:], "little")
    if key is None or r is None or s >= _L:
        return False
    h = int.from_bytes(hashlib.sha512(signature[:32] + public + message).digest(), "little") % _L
    return _same(_multiply(s, _BASE), _add(r, _multiply(h, key)))


def app_info(dmg):
    """Info.plist of the FuseCraft.app inside the disk image."""
    with tempfile.TemporaryDirectory(prefix="fusecraft-appcast-") as temporary:
        mount = Path(temporary) / "mount"
        subprocess.run(["hdiutil", "attach", "-readonly", "-noautoopen", "-nobrowse",
                        "-mountpoint", str(mount), str(dmg)], check=True, stdout=subprocess.DEVNULL)
        try:
            return plistlib.loads((mount / "FuseCraft.app/Contents/Info.plist").read_bytes())
        finally:
            subprocess.run(["hdiutil", "detach", str(mount)], check=False, stdout=subprocess.DEVNULL)


def sign(sign_update, key_file, dmg):
    reply = subprocess.run([str(sign_update), "--ed-key-file", str(key_file), str(dmg)],
                           check=True, text=True, capture_output=True).stdout
    signature = re.search(r'sparkle:edSignature="([^"]+)"', reply)
    length = re.search(r'length="(\d+)"', reply)
    if not signature or not length:
        raise RuntimeError(f"Unexpected sign_update output: {reply.strip()}")
    return signature.group(1), int(length.group(1))


def check_signature(dmg, signature):
    key = base64.b64decode(PUBLIC_KEY.read_text().strip())
    if len(key) != 32:
        raise RuntimeError(f"{PUBLIC_KEY} is not an Ed25519 public key")
    if not ed25519_verify(key, dmg.read_bytes(), base64.b64decode(signature)):
        raise RuntimeError(f"The update signature does not match the app's public key ({PUBLIC_KEY.name})")


def appcast(info, url, notes, signature, length):
    version, short = info["CFBundleVersion"], info["CFBundleShortVersionString"]
    return f"""<?xml version="1.0" encoding="utf-8"?>
<rss version="2.0" xmlns:sparkle="http://www.andymatuschak.org/xml-namespaces/sparkle">
  <channel>
    <title>FuseCraft</title>
    <link>https://github.com/reinauer/FuseCraft</link>
    <description>FuseCraft updates</description>
    <language>en</language>
    <item>
      <title>FuseCraft {escape(short)}</title>
      <pubDate>{formatdate(usegmt=True)}</pubDate>
      <sparkle:version>{escape(version)}</sparkle:version>
      <sparkle:shortVersionString>{escape(short)}</sparkle:shortVersionString>
      <sparkle:minimumSystemVersion>{escape(info["LSMinimumSystemVersion"])}</sparkle:minimumSystemVersion>
      <sparkle:fullReleaseNotesLink>{escape(notes)}</sparkle:fullReleaseNotesLink>
      <enclosure url={quoteattr(url)} length="{length}" type="application/octet-stream"
                 sparkle:edSignature={quoteattr(signature)}/>
    </item>
  </channel>
</rss>
"""


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("dmg", type=Path)
    parser.add_argument("output", type=Path)
    parser.add_argument("--url", required=True, help="Download URL of the DMG in the release")
    parser.add_argument("--notes", required=True, help="Release page shown as the release notes")
    parser.add_argument("--sign-update", type=Path, required=True, help="Sparkle's bin/sign_update")
    parser.add_argument("--ed-key-file", type=Path, required=True, help="EdDSA private key, base64")
    args = parser.parse_args()
    info = app_info(args.dmg)
    if not info.get("SUFeedURL") or not info.get("SUPublicEDKey"):
        raise SystemExit("The app in this DMG has no Sparkle feed or key")
    if info["SUPublicEDKey"] != PUBLIC_KEY.read_text().strip():
        raise SystemExit("The app's SUPublicEDKey differs from packaging/macos/sparkle-public-key.txt")
    signature, length = sign(args.sign_update, args.ed_key_file, args.dmg)
    check_signature(args.dmg, signature)
    args.output.write_text(appcast(info, args.url, args.notes, signature, length))
    print(f"{args.output}: FuseCraft {info['CFBundleShortVersionString']}, {length} bytes, signature checked")


if __name__ == "__main__":
    main()
