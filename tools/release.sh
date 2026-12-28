#!/usr/bin/env bash
# PS5Tv - Packs the built app the way it is published on GitHub.
# SPDX-License-Identifier: GPL-3.0-or-later
#
# usage: tools/release.sh <version>      (make release VERSION=1.0.0)
#
# Writes to dist/release/<version>/:
#   PPSA97810-title.zip   the title folder alone
#   ps5tv-<version>.zip   the title folder, README, pictures and licences
#   SHA256SUMS.txt        checksums of both

set -euo pipefail
root=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)
version=${1:?usage: tools/release.sh <version>}
[[ $version =~ ^[0-9]+\.[0-9]+\.[0-9]+$ ]] || { echo "version must look like 1.0.0" >&2; exit 2; }
grep -q "\"$version\"" "$root/src/tv/version.hpp" || { echo "src/tv/version.hpp has another version" >&2; exit 2; }
title=$(python3 -c 'import json,sys; print(json.load(open(sys.argv[1]))["titleId"])' "$root/sce_sys/param.json")
[[ -f $root/dist/$title.zip ]] || { echo "build the app first (make app)" >&2; exit 2; }
out="$root/dist/release/$version"
[[ ! -e $out ]] || { echo "$out already exists" >&2; exit 2; }
mkdir -p "$out"
cp "$root/dist/$title.zip" "$out/$title-title.zip"

stage=$(mktemp -d)
trap 'rm -rf -- "$stage"' EXIT
top="$stage/ps5tv-$version"
mkdir -p "$top/docs" "$top/assets"
cp -r "$root/dist/$title" "$top/$title"
cp "$root/README.md" "$root/LICENSE" "$root/THIRD_PARTY_NOTICES.md" "$top/"
cp -r "$root/docs/images" "$top/docs/images"
cp "$root/assets/icon.svg" "$top/assets/"
(cd "$stage" && python3 -m zipfile -c "$out/ps5tv-$version.zip" "ps5tv-$version")
python3 "$root/tools/zip-open-modes.py" "$out/ps5tv-$version.zip"

cd "$out"
sha256sum "ps5tv-$version.zip" "$title-title.zip" > SHA256SUMS.txt
sha256sum -c SHA256SUMS.txt
