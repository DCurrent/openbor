#!/usr/bin/env bash
# Damon V. Caskey
# 2026-11-29
# Check RGB/RGBA/indexed PNG decoding, alpha trim and storage without GL.
set -euo pipefail
test_root=$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)
cd "$test_root"
test_build_dir=${OPENBOR_TEST_BUILD_DIR:-$(mktemp -d "${TMPDIR:-/tmp}/openbor-rgb-sprite-assets.XXXXXX")}
mkdir -p "$test_build_dir"
test_compiler=${CC:-cc}
test_flags=(-std=c99 -O2 -Wall -Werror -D_DEFAULT_SOURCE -DPP_TEST -UNDEBUG
    -Dstricmp=strcasecmp -include strings.h -ffunction-sections -fdata-sections
    -Iengine -Iengine/source -Iengine/source/gamelib -Iengine/source/pnglib)
if [[ -n ${OPENBOR_TEST_CFLAGS:-} ]]; then
    read -r -a test_extra_flags <<< "$OPENBOR_TEST_CFLAGS"
    test_flags+=("${test_extra_flags[@]}")
fi
if [[ -n ${OPENBOR_TEST_PNG_CFLAGS:-} && -n ${OPENBOR_TEST_PNG_LIBS:-} ]]; then
    read -r -a test_png_flags <<< "$OPENBOR_TEST_PNG_CFLAGS"
    read -r -a test_png_libs <<< "$OPENBOR_TEST_PNG_LIBS"
else
    read -r -a test_png_flags <<< "$(pkg-config --cflags libpng)"
    read -r -a test_png_libs <<< "$(pkg-config --libs libpng)"
fi
test_link_flags=(-Wl,--gc-sections -lm -lz)
if [[ -n ${OPENBOR_TEST_LDFLAGS:-} ]]; then
    read -r -a test_extra_link <<< "$OPENBOR_TEST_LDFLAGS"
    test_link_flags+=("${test_extra_link[@]}")
fi
# Both channel layouts preserve authored RGB and explicit native PNG alpha;
# plain RGB and indexed artwork retain their established opacity semantics.
for test_reverse in 0 1; do
    "$test_compiler" "${test_flags[@]}" "${test_png_flags[@]}" -DREVERSE_COLOR="$test_reverse" \
        tests/test_rgb_sprite_assets.c engine/source/gamelib/loadimg.c \
        engine/source/gamelib/bitmap.c engine/source/gamelib/sprite.c \
        engine/source/gamelib/screen.c engine/source/gamelib/pixelformat.c \
        "${test_png_libs[@]}" "${test_link_flags[@]}" \
        -o "$test_build_dir/test_rgb_sprite_assets_$test_reverse"
    "$test_build_dir/test_rgb_sprite_assets_$test_reverse" "$test_build_dir"
done
