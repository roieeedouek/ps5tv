#!/usr/bin/env bash
# PS5Tv - Builds the PC tools: the preview, the list fetcher and the unit tests.
# SPDX-License-Identifier: GPL-3.0-or-later
#
# Needs clang, ninja, Mesa's EGL and GL, and development files of FFmpeg 7+,
# libcurl and zlib that pkg-config finds.

set -euo pipefail
root=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)
source "$root/tools/ninja-build.sh"
cxx=$(command -v "${HOST_CXX:-clang++}")
build="$root/build/host-app"
ninja_begin "$build/build.ninja"
read -r -a flags <<< "$(pkg-config --cflags libcurl libavformat libavcodec libavutil libswresample libswscale) ${HOST_FLAGS:-}"
read -r -a libs <<< "$(pkg-config --libs libcurl libavformat libavcodec libavutil libswresample libswscale) ${HOST_FLAGS:-}"
rpath=$(pkg-config --variable=libdir libavformat)

shared=()
while IFS= read -r -d '' source; do
    shared+=("$source")
done < <(find "$root/src" -type f -name '*.cpp' ! -path "$root/src/platform/*" ! -name main.cpp -print0 | sort -z)
shared+=("$root/host/platform_host.cpp")

compile() {
    local source=$1 relative=${1#"$root/"}
    object="$build/obj/${relative//\//_}.o"
    ninja_inputs=("$source" "$cxx")
    ninja_edge CXX "$object" "${compiler_cache[@]}" "$cxx" -std=c++20 -O2 -g -Wall -Wextra \
        -DGL_GLEXT_PROTOTYPES=1 -I"$root/src" "${flags[@]}" -MD -MF "$object.d" -c "$source" -o "$object"
}
objects=()
for source in "${shared[@]}"; do
    compile "$source"
    objects+=("$object")
done
for program in preview fetch_catalog tests; do
    compile "$root/host/$program.cpp"
    ninja_inputs=("$object" "${objects[@]}")
    ninja_edge LINK "$build/$program" "$cxx" "$object" "${objects[@]}" "${libs[@]}" \
        -L/usr/lib/x86_64-linux-gnu -Wl,-rpath,"$rpath" -lz -lEGL -lGL -lm -pthread -o "$build/$program"
done
if ! ninja_run > "$build/build.log" 2>&1; then
    grep -E 'error|undefined|FAILED' -A5 "$build/build.log" | head -90 >&2
    exit 1
fi
grep -E 'warning' -A4 "$build/build.log" | head -60 >&2 || true
