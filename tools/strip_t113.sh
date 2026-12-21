#!/usr/bin/env bash
# Keep the last unstripped ELF on the host, including on no-op incremental builds.
set -eu
strip=${1:?usage: strip_t113.sh path-to-strip executable [strip-options...]}
elf=${2:?missing executable}
shift 2
reader=${strip%strip}readelf
if ! command -v "$reader" >/dev/null; then
    reader=readelf
fi
export LC_ALL=C
sections=$("$reader" -SW "$elf")
if ! grep -Eq '[[:space:]]\.(symtab|debug_info)[[:space:]]' <<< "$sections"; then
    echo "Already stripped: $elf (leaving any existing .debug untouched)"
    exit 0
fi

# Do not replace a good backup with a partial copy if the host runs out of space.
tmp=$(mktemp "${elf}.debug.XXXXXX")
trap 'rm -f -- "$tmp"' EXIT
cp -- "$elf" "$tmp"
mv -f -- "$tmp" "$elf.debug"
"$strip" "$@" "$elf"
