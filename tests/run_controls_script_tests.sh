#!/usr/bin/env bash
# Damon V. Caskey
# 2026-11-29
# Exercise production player input APIs and per-player script dispatch.
set -euo pipefail

test_root=$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)
cd "$test_root"
test_build_dir=${OPENBOR_TEST_BUILD_DIR:-$(mktemp -d "${TMPDIR:-/tmp}/openbor-controls-script.XXXXXX")}
mkdir -p "$test_build_dir"
test_compiler=${CC:-cc}
test_flags=(-std=gnu99 -O1 -D_DEFAULT_SOURCE -DPP_TEST -DSDL=1 -DLINUX=1
    -ffunction-sections -fdata-sections -Iengine -Iengine/sdl -Iengine/source
    -Iengine/source/gamelib -Iengine/source/gfxlib -Iengine/source/openborscript
    -Iengine/source/pnglib -Iengine/source/preprocessorlib -Iengine/source/ramlib
    -Iengine/source/randlib -Iengine/source/scriptlib -Iengine/source/webmlib
    -Iengine/source/webmlib/halloc -Iengine/source/webmlib/nestegg)
if [[ -n ${OPENBOR_TEST_CFLAGS:-} ]]; then
    read -r -a test_extra_flags <<< "$OPENBOR_TEST_CFLAGS"
    test_flags+=("${test_extra_flags[@]}")
fi
if [[ -n ${OPENBOR_TEST_SDL_CFLAGS:-} ]]; then
    read -r -a test_sdl_flags <<< "$OPENBOR_TEST_SDL_CFLAGS"
elif command -v sdl2-config >/dev/null 2>&1; then
    read -r -a test_sdl_flags <<< "$(sdl2-config --cflags)"
else
    read -r -a test_sdl_flags <<< "$(pkg-config --cflags sdl2)"
fi
test_flags+=("${test_sdl_flags[@]}" -I"$test_build_dir" -UNDEBUG)
if [[ ! -f engine/version.h ]]; then
    mkdir -p "$test_build_dir/include"
    cat > "$test_build_dir/include/version.h" <<'VERSION_HEADER'
#define VERSION_NAME "OpenBOR"
#define VERSION_MAJOR "4"
#define VERSION_MINOR "0"
#define VERSION_BUILD "0"
#define VERSION_BUILD_INT 0
#define VERSION_COMMIT "controls-script-test"
#define VERSION "controls-script-test"
VERSION_HEADER
    test_flags+=("-I$test_build_dir/include")
fi

# Extract the exact dispatch and native opportunity helpers from the engine.
python3 - "$test_build_dir/controls_input_dispatch.inc" <<'PY'
import pathlib, re, sys
source = pathlib.Path('engine/openbor.c').read_text()
tokens = re.compile(r'"(?:\\.|[^"\\])*"|\'(?:\\.|[^\'\\])*\'|/\*[\s\S]*?\*/|//[^\n]*|[{}]')
parts = []
for name in ('check_in_screen', 'player_input_gameplay_active',
             'player_native_input_finish', 'player_native_input_fence',
             'player_native_input_sync_entity', 'player_native_input_charge_start',
             'player_native_input_charge_ready',
             'execute_input_scripts', 'player_input_cancel_native',
             'player_input_refresh_native', 'player_input_commit_native',
             'is_frozen', 'player_input_tick_context_valid', 'inputrefresh_native'):
    matches = list(re.finditer(r'(?m)^(?:static )?(?:float|int|void) ' + re.escape(name) + r'\([^;{}]*\)\s*\{', source))
    if len(matches) != 1:
        raise SystemExit(f'Expected exactly one production definition of {name}')
    match = matches[0]
    depth = 0
    for token in tokens.finditer(source, match.end() - 1):
        if token.group() == '{': depth += 1
        elif token.group() == '}':
            depth -= 1
            if depth == 0:
                line = source.count('\n', 0, match.start()) + 1
                parts.append(f'#line {line} "engine/openbor.c"\n' + source[match.start():token.end()] + '\n')
                break
    else:
        raise SystemExit(f'Unterminated production definition of {name}')
pathlib.Path(sys.argv[1]).write_text('\n'.join(parts))
PY

"$test_compiler" "${test_flags[@]}" tests/test_controls_script.c \
    engine/openborscript.c engine/source/openborscript/constants.c \
    engine/source/gamelib/entity_pool.c engine/source/openborscript/varlist_registry.c engine/source/scriptlib/ScriptVariant.c engine/source/scriptlib/NumericText.c engine/source/scriptlib/ScriptDecimal.c engine/source/scriptlib/NativeFloat.c engine/source/scriptlib/ScriptVariantInteger.c \
    engine/source/utils.c -Wl,--gc-sections -Wl,--wrap=checkAlloc -lm \
    -o "$test_build_dir/test_controls_script"

test_log="$test_build_dir/test_controls_script.log"
if "$test_build_dir/test_controls_script" "$@" > "$test_log" 2>&1; then
    tail -n 1 "$test_log"
else
    test_status=$?
    cat "$test_log"
    exit "$test_status"
fi
