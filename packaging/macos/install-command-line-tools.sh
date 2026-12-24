#!/bin/sh
# SPDX-License-Identifier: BSD-2-Clause
# Link the tools from an installed direct-download app into a user directory.
set -eu

fail()
{
    printf '%s\n' "$*" >&2
    exit 1
}

case "${1:-}" in
    -h|--help)
        printf 'Usage: %s [directory]\nDefault: $HOME/.local/bin\n' "$0"
        exit 0
        ;;
esac
[ "$#" -le 1 ] || fail 'Specify at most one installation directory.'

resources=$(CDPATH= cd -P "$(dirname "$0")" && pwd -P)
contents=${resources%/*}
channel=$(/usr/libexec/PlistBuddy -c 'Print :FuseCraftDistributionChannel' \
    "$contents/Info.plist" 2>/dev/null) || fail 'Run the installer from FuseCraft.app/Contents/Resources.'
[ "$channel" = direct ] || fail 'Terminal tools require the direct-download app. Sandboxed helpers cannot run independently.'

destination=${1-${HOME:?HOME must be set}/.local/bin}
[ -n "$destination" ] || fail 'The installation directory must not be empty.'
case "$destination" in
    /*) ;;
    *) destination=$PWD/$destination ;;
esac
if [ -e "$destination" ] || [ -L "$destination" ]; then
    [ -d "$destination" ] || fail "Not a directory: $destination"
fi

tools='@FUSECRAFT_TOOLS@'

correct_link()
{
    [ -L "$destination/$1" ] || return 1
    linked=$(readlink "$destination/$1") || return 1
    case "$linked" in
        /*) ;;
        *) linked=$destination/$linked ;;
    esac
    linked_dir=$(CDPATH= cd -P "$(dirname "$linked")" 2>/dev/null && pwd -P) || return 1
    [ "$linked_dir/$(basename "$linked")" = "$contents/MacOS/$1" ]
}

# Check the complete set before changing anything in the destination.
for tool in $tools; do
    [ -f "$contents/MacOS/$tool" ] && [ -x "$contents/MacOS/$tool" ] ||
        fail "Missing executable in the app: $tool"
    if [ -e "$destination/$tool" ] || [ -L "$destination/$tool" ]; then
        correct_link "$tool" || fail "Existing path left untouched: $destination/$tool"
    fi
done

mkdir -p "$destination"
destination=$(CDPATH= cd -P "$destination" && pwd -P)
# The waveform editor, once the separate program linsim, is part of the
# application now, and the application, once lincupl, is fusecraft: remove
# the links to them that an earlier version made, and only those.
for former in linsim lincupl; do
    if [ ! -e "$contents/MacOS/$former" ] && correct_link "$former"; then
        rm -f "$destination/$former"
    fi
done
for tool in $tools; do
    if ! correct_link "$tool"; then
        # Passing the directory prevents an existing tool directory from being
        # treated as a new installation destination. Never replace an entry.
        ln -s "$contents/MacOS/$tool" "$destination/"
    fi
done
printf 'Installed FuseCraft command links in %s\n' "$destination"
case ":${PATH:-}:" in
    *":$destination:"*) ;;
    *) printf 'Add this directory to PATH in your shell configuration: %s\n' "$destination" ;;
esac
