#!/usr/bin/env bash
# Damon V. Caskey
# 2026-11-29
# Compile production entity property APIs without game startup or renderer state.
set -euo pipefail

test_root=$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)
cd "$test_root"
test_build_dir=${OPENBOR_TEST_BUILD_DIR:-$(mktemp -d "${TMPDIR:-/tmp}/openbor-entity-property.XXXXXX")}
mkdir -p "$test_build_dir"
test_compiler=${CC:-cc}
test_flags=(-std=gnu99 -O1 -D_DEFAULT_SOURCE -DPP_TEST -DSDL=1 -DLINUX=1
    -ffunction-sections -fdata-sections -Iengine -Iengine/sdl -Iengine/source
    -Iengine/source/gamelib -Iengine/source/gfxlib -Iengine/source/openborscript
    -Iengine/source/pnglib -Iengine/source/preprocessorlib -Iengine/source/ramlib
    -Iengine/source/randlib -Iengine/source/scriptlib -Iengine/source/webmlib
    -Iengine/source/webmlib/halloc -Iengine/source/webmlib/nestegg)
test_links=(-Wl,--gc-sections -Wl,--wrap=checkAlloc -lm)

if [[ -n ${OPENBOR_TEST_CFLAGS:-} ]]; then
    read -r -a test_extra_flags <<< "$OPENBOR_TEST_CFLAGS"
    test_flags+=("${test_extra_flags[@]}")
fi
if [[ -n ${OPENBOR_TEST_LDFLAGS:-} ]]; then
    read -r -a test_extra_links <<< "$OPENBOR_TEST_LDFLAGS"
    test_links+=("${test_extra_links[@]}")
fi
if [[ -n ${OPENBOR_TEST_SDL_CFLAGS:-} ]]; then
    read -r -a test_sdl_flags <<< "$OPENBOR_TEST_SDL_CFLAGS"
elif command -v sdl2-config >/dev/null 2>&1; then
    read -r -a test_sdl_flags <<< "$(sdl2-config --cflags)"
elif command -v pkg-config >/dev/null 2>&1 && pkg-config --exists sdl2; then
    read -r -a test_sdl_flags <<< "$(pkg-config --cflags sdl2)"
else
    printf 'SDL2 headers are required to compile production script APIs.\n' >&2
    exit 1
fi
test_flags+=("${test_sdl_flags[@]}" "-I$test_build_dir" -UNDEBUG)

if [[ ! -f engine/version.h ]]; then
    mkdir -p "$test_build_dir/include"
    cat > "$test_build_dir/include/version.h" <<'VERSION_HEADER'
/* Standalone script test only; generated game builds use engine/version.h. */
#ifndef VERSION_H
#define VERSION_H
#define VERSION_NAME "OpenBOR"
#define VERSION_MAJOR "4"
#define VERSION_MINOR "0"
#define VERSION_BUILD "0"
#define VERSION_BUILD_INT 0
#define VERSION_COMMIT "entity-property-test"
#define VERSION "entity-property-test"
#endif
VERSION_HEADER
    test_flags+=("-I$test_build_dir/include")
fi

# Exercise the production list lookup as well as mapped property producers.
python3 - "$test_build_dir/entity_producer_native_hooks.inc" <<'PY'
import pathlib, re, sys
source = pathlib.Path('engine/openborscript.c').read_text()
match = re.search(r'(?m)^HRESULT openbor_getentity\([^;{}]*\)\s*\{', source)
if not match: raise SystemExit('Missing production getentity definition')
tokens = re.compile(r'"(?:\\.|[^"\\])*"|\'(?:\\.|[^\'\\])*\'|/\*[\s\S]*?\*/|//[^\n]*|[{}]')
depth = 0
for token in tokens.finditer(source, match.end() - 1):
    if token.group() == '{': depth += 1
    elif token.group() == '}':
        depth -= 1
        if depth == 0:
            line = source.count('\n', 0, match.start()) + 1
            pathlib.Path(sys.argv[1]).write_text(
                f'#line {line} "engine/openborscript.c"\n'
                + source[match.start():token.end()] + '\n')
            break
else:
    raise SystemExit('Unterminated production getentity definition')
PY

"$test_compiler" "${test_flags[@]}" \
    tests/test_entity_property_script.c engine/source/openborscript/entity.c \
    engine/source/gamelib/entity_pool.c engine/source/openborscript/varlist_checkpoint.c \
    engine/source/openborscript/binding.c \
    engine/source/openborscript/common_property.c engine/source/utils.c \
    engine/source/openborscript/varlist_registry.c engine/source/scriptlib/ScriptVariant.c engine/source/scriptlib/NumericText.c engine/source/scriptlib/ScriptDecimal.c engine/source/scriptlib/NativeFloat.c engine/source/scriptlib/ScriptVariantInteger.c \
    engine/source/scriptlib/List.c "${test_links[@]}" \
    -o "$test_build_dir/test_entity_property_script"

test_log="$test_build_dir/test_entity_property_script.log"
if "$test_build_dir/test_entity_property_script" > "$test_log" 2>&1; then
    tail -n 1 "$test_log"
else
    test_status=$?
    cat "$test_log"
    exit "$test_status"
fi
