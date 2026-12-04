#!/usr/bin/env bash
set -euo pipefail
test_root=$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)
cd "$test_root"
test_build_dir=${OPENBOR_TEST_BUILD_DIR:-$(mktemp -d "${TMPDIR:-/tmp}/openbor-meshmap-runtime.XXXXXX")}
mkdir -p "$test_build_dir"
test_compiler=${CC:-cc}
test_flags=(-std=gnu99 -O2 -Wall -Werror -D_DEFAULT_SOURCE -DPP_TEST -DSDL=1 -DLINUX=1
    -ffunction-sections -fdata-sections
    -Iengine -Iengine/sdl -Iengine/source -Iengine/source/gamelib -Iengine/source/gfxlib
    -Iengine/source/openborscript -Iengine/source/pnglib -Iengine/source/preprocessorlib
    -Iengine/source/ramlib -Iengine/source/randlib -Iengine/source/scriptlib
    -Iengine/source/webmlib -UNDEBUG)
test_links=(-Wl,--gc-sections -lm)
if [[ -n ${OPENBOR_TEST_CFLAGS:-} ]]; then
    read -r -a test_extra_flags <<< "$OPENBOR_TEST_CFLAGS"
    test_flags+=("${test_extra_flags[@]}")
fi
if [[ -n ${OPENBOR_TEST_LDFLAGS:-} ]]; then
    read -r -a test_extra_links <<< "$OPENBOR_TEST_LDFLAGS"
    test_links+=("${test_extra_links[@]}")
fi
# Match the production simulation contract after any caller-supplied flags.
test_flags+=(-fno-fast-math -ffp-contract=off -frounding-math -ftrapping-math)
if [[ -n ${OPENBOR_TEST_SDL_CFLAGS:-} ]]; then
    read -r -a test_sdl_flags <<< "$OPENBOR_TEST_SDL_CFLAGS"
else
    read -r -a test_sdl_flags <<< "$(pkg-config --cflags sdl2)"
fi
test_flags+=("${test_sdl_flags[@]}")
if [[ ! -f engine/version.h ]]; then
    mkdir -p "$test_build_dir/include"
    cat > "$test_build_dir/include/version.h" <<'VERSION_HEADER'
#define VERSION_NAME "OpenBOR"
#define VERSION_MAJOR "4"
#define VERSION_MINOR "0"
#define VERSION_BUILD "0"
#define VERSION_BUILD_INT 0
#define VERSION_COMMIT "meshmap-runtime-test"
#define VERSION "meshmap-runtime-test"
VERSION_HEADER
    test_flags+=("-I$test_build_dir/include")
fi

"$test_compiler" "${test_flags[@]}" tests/test_meshmap_event_runtime.c \
    engine/source/gamelib/entity_pool.c engine/source/gamelib/meshmap.c \
    engine/source/gamelib/meshmap_events.c engine/source/gamelib/meshmap_events_runtime.c \
    engine/source/gamelib/meshmap_entity.c \
    engine/source/openborscript/varlist_registry.c engine/source/scriptlib/ScriptVariant.c engine/source/scriptlib/NumericText.c engine/source/scriptlib/ScriptDecimal.c engine/source/scriptlib/ScriptVariantInteger.c \
    engine/source/scriptlib/List.c "${test_links[@]}" -o "$test_build_dir/test_meshmap_event_runtime"
"$test_build_dir/test_meshmap_event_runtime"
