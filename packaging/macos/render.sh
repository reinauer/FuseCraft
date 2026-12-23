#!/bin/sh
# SPDX-License-Identifier: BSD-2-Clause
# Regenerate committed Finder artwork. Requires librsvg and macOS tools.
set -eu
cd "$(dirname "$0")"
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
mkdir "$work/FuseCraft.iconset"
for size in 16 32 128 256 512; do
    rsvg-convert -w "$size" -h "$size" ../../src/gui/common/icons/fusecraft.svg \
        -o "$work/FuseCraft.iconset/icon_${size}x${size}.png"
    double=$((size * 2))
    rsvg-convert -w "$double" -h "$double" ../../src/gui/common/icons/fusecraft.svg \
        -o "$work/FuseCraft.iconset/icon_${size}x${size}@2x.png"
done
iconutil -c icns "$work/FuseCraft.iconset" -o FuseCraft.icns
rsvg-convert background.svg -o "$work/background.png"
rsvg-convert -w 1440 -h 960 background.svg -o background@2x.png
sips -s format tiff "$work/background.png" --out "$work/one.tiff" >/dev/null
sips -s format tiff -s dpiWidth 144 -s dpiHeight 144 background@2x.png --out "$work/two.tiff" >/dev/null
tiffutil -cathidpicheck "$work/one.tiff" "$work/two.tiff" -out background.tiff
