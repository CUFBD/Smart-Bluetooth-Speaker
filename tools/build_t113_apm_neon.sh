#!/bin/bash
# Build an optional Cortex-A7 APM library set without changing the scalar SDK.
set -euo pipefail
cd "$(dirname "$0")/../external_libs/webrtc_apm"
export PATH="$HOME/.local/bin:$PATH"
export STAGING_DIR="${STAGING_DIR:-/home/book/Desktop/toolchain-sunxi-glibc-gcc-830/toolchain/bin}"
dest="${1:-$PWD/../../build/apm_neon}"
if [ ! -f "$dest/build.ninja" ]; then
    meson setup "$dest" --cross-file t113.cross --default-library=static \
       --buildtype=release -Dneon=enabled -Dcpp_args=-mcpu=cortex-a7 \
       -Dc_args=-mcpu=cortex-a7 --wrap-mode=nodownload
fi
ninja -j"${JOBS:-4}" -C "$dest"
grep -q 'DWEBRTC_HAS_NEON' "$dest/build.ninja"
test -s "$dest/webrtc/modules/audio_processing/libwebrtc-audio-processing-2.a"
mkdir -p t113_neon_libs
install_dir="$PWD/t113_neon_libs"
# Thin archives refer to adjacent .o files. Materialize them before relocation.
ar_tool="$STAGING_DIR/arm-openwrt-linux-gnueabi-ar"
(cd "$dest"
while IFS= read -r lib; do
    target="$install_dir/$lib"
    mkdir -p "$(dirname "$target")"
    if [ "$(head -c 7 "$lib")" = '!<thin>' ]; then
        printf 'create %s\naddlib %s\nsave\nend\n' "$target.new" "$lib" | "$ar_tool" -M
    else
        cp "$lib" "$target.new"
    fi
    mv "$target.new" "$target"
done < <(find webrtc subprojects -name '*.a' -type f)
)
touch "$install_dir/.ready"
