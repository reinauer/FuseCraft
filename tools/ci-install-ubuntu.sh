#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Ubuntu 24.04 runners also register vendor feeds unrelated to these builds.
set -euo pipefail

sources=/etc/apt/sources.list.d/ubuntu.sources
if [[ ! -s $sources ]]; then
    echo "Missing Ubuntu package sources: $sources" >&2
    exit 1
fi

apt=(apt-get -o "Dir::Etc::sourcelist=$sources" -o Dir::Etc::sourceparts=-)
"${apt[@]}" update --no-list-cleanup
"${apt[@]}" install -y "$@"
