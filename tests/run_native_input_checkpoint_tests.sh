#!/usr/bin/env bash
# Damon V. Caskey
# 2026-12-01
# Exercise engine-native checkpoints with the production applied input backend.
set -euo pipefail
test_root=$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)
cd "$test_root"
test_build_dir=${OPENBOR_TEST_BUILD_DIR:-$(mktemp -d "${TMPDIR:-/tmp}/openbor-native-checkpoint.XXXXXX")}
mkdir -p "$test_build_dir/include"
test_compiler=${CC:-cc}
test_flags=(-std=gnu99 -O1 -g -Wall -Werror -D_DEFAULT_SOURCE -DPP_TEST -DSDL=1 -DLINUX=1
    -ffunction-sections -fdata-sections -Iengine -Iengine/sdl -Iengine/source
    -Iengine/source/gamelib -Iengine/source/gfxlib -Iengine/source/openborscript
    -Iengine/source/pnglib -Iengine/source/preprocessorlib -Iengine/source/ramlib
    -Iengine/source/randlib -Iengine/source/scriptlib -Iengine/source/webmlib
    -I"$test_build_dir" -UNDEBUG)
test_links=(-Wl,--gc-sections -Wl,--wrap=malloc -Wl,--wrap=calloc -Wl,--wrap=realloc -lm)
if [[ -n ${OPENBOR_TEST_CFLAGS:-} ]]; then
    read -r -a test_extra_flags <<< "$OPENBOR_TEST_CFLAGS"
    test_flags+=("${test_extra_flags[@]}")
fi
# Match the production native floating-point execution contract.
test_flags+=(-fno-fast-math -ffp-contract=off -frounding-math -ftrapping-math)
if [[ -n ${OPENBOR_TEST_LDFLAGS:-} ]]; then
    read -r -a test_extra_links <<< "$OPENBOR_TEST_LDFLAGS"
    test_links+=("${test_extra_links[@]}")
fi
if [[ -n ${OPENBOR_TEST_SDL_CFLAGS:-} ]]; then
    read -r -a test_sdl_flags <<< "$OPENBOR_TEST_SDL_CFLAGS"
    read -r -a test_sdl_libs <<< "$OPENBOR_TEST_SDL_LIBS"
elif command -v sdl2-config >/dev/null 2>&1; then
    read -r -a test_sdl_flags <<< "$(sdl2-config --cflags)"
    read -r -a test_sdl_libs <<< "$(sdl2-config --libs)"
else
    read -r -a test_sdl_flags <<< "$(pkg-config --cflags sdl2)"
    read -r -a test_sdl_libs <<< "$(pkg-config --libs sdl2)"
fi
test_flags+=("${test_sdl_flags[@]}")
if [[ ! -f engine/version.h ]]; then
    cat > "$test_build_dir/include/version.h" <<'HEADER'
#define VERSION_NAME "OpenBOR"
#define VERSION_MAJOR "4"
#define VERSION_MINOR "0"
#define VERSION_BUILD "0"
#define VERSION_BUILD_INT 0
#define VERSION_COMMIT "native-input-checkpoint-test"
#define VERSION "native-input-checkpoint-test"
HEADER
    test_flags+=("-I$test_build_dir/include")
fi

# Copy the actual engine functions, retaining source line information. The
# fixture supplies world/script services, while input mapping, event queues,
# command history, and both checkpoint layers are production code.
test_flags+=(-include engine/source/native_numeric.h)
python3 - "$test_build_dir/native_input_checkpoint.inc" <<'PY'
import pathlib, re, sys
source = pathlib.Path('engine/openbor.c').read_text()
tokens = re.compile(r'"(?:\\.|[^"\\])*"|\'(?:\\.|[^\'\\])*\'|/\*[\s\S]*?\*/|//[^\n]*|[{}]')
parts = []
def function(name):
    matches = list(re.finditer(r'(?m)^(?:static )?(?:void|int|uint64_t|key_mask_t) ' + re.escape(name) + r'\([^;{}]*\)\s*\{', source))
    if len(matches) != 1:
        raise SystemExit(f'Expected one production definition of {name}, found {len(matches)}')
    match = matches[0]
    depth = 0
    for token in tokens.finditer(source, match.end() - 1):
        if token.group() == '{': depth += 1
        elif token.group() == '}':
            depth -= 1
            if depth == 0:
                line = source.count('\n', 0, match.start()) + 1
                parts.append(f'#line {line} "engine/openbor.c"\n' + source[match.start():token.end()] + '\n')
                return
    raise SystemExit(f'Unterminated production definition of {name}')

for name in ('s_input_session_control',):
    structure = re.search(r'(?m)^typedef struct ' + name + r'\s*\{[^{}]*\}\s*' + name + ';', source)
    if not structure: raise SystemExit(f'Missing {name}')
    parts.append(structure.group())
parts.append('static s_input_session_control input_session_control;')
drain = re.search(r'(?m)^static int player_input_legacy_draining;', source)
if not drain: raise SystemExit('Missing production legacy drain state')
parts.append(drain.group())
function('player_input_gameplay_active')
begin = '/* NATIVE_INPUT_CHECKPOINT_BEGIN */'
end = '/* NATIVE_INPUT_CHECKPOINT_END */'
if source.count(begin) != 1 or source.count(end) != 1:
    raise SystemExit('Expected one native input checkpoint block')
start = source.index(begin) + len(begin)
parts.append(f'#line {source.count(chr(10), 0, start) + 1} "engine/openbor.c"\n' + source[start:source.index(end)])
for name in ('player_native_input_finish', 'player_native_input_fence',
             'player_native_input_sync_entity', 'player_native_input_charge_start',
             'player_native_input_charge_ready', 'command_input_hold_start_update',
             'command_input_hold_trigger_collect', 'command_input_history_push',
             'command_input_history_consume_latest_press',
             'command_input_history_consume_hold_trigger',
             'command_sequence_grace_time_get', 'command_input_history_grace_time_get',
             'command_input_history_expiration_time_get', 'command_input_resolve_direction',
             'player_input_cancel_native', 'player_input_refresh_native',
             'player_input_commit_native', 'player_input_tick_context_valid',
             'inputrefresh_native', 'update'):
    function(name)
begin = '/* NATIVE_INPUT_EXECUTION_BEGIN */'
end = '/* NATIVE_INPUT_EXECUTION_END */'
if source.count(begin) != 1 or source.count(end) != 1:
    raise SystemExit('Expected one native input execution block')
start = source.index(begin) + len(begin)
parts.append(f'#line {source.count(chr(10), 0, start) + 1} "engine/openbor.c"\n' + source[start:source.index(end)])
pathlib.Path(sys.argv[1]).write_text('\n'.join(parts))
PY

# Keep both production backend paths in the same CI gate. Android uses host
# stubs for video/touch services; input mapping and checkpoint ownership are
# compiled from the actual backend in each build.
test_cases=(continuation world_guards registrations boundaries allocations plans empty_players
    repeat_continuation repeat_guards repeat_allocations repeat_engine)
if [[ $# -gt 0 ]]; then test_cases=("$@"); fi
for test_mode in desktop android; do
    test_mode_flags=()
    if [[ $test_mode == android ]]; then
        test_mode_flags=(-DANDROID=1 -Iengine/android/app/jni/openbor)
    fi
    test_binary="$test_build_dir/test_native_input_checkpoint_$test_mode"
    "$test_compiler" "${test_flags[@]}" "${test_mode_flags[@]}" tests/test_native_input_checkpoint.c \
        engine/sdl/joysticks.c engine/source/native_numeric.c engine/source/player_input.c engine/source/input_timeline.c \
        engine/source/input_recording.c engine/source/input_recording_file.c \
        engine/source/input_recording_session.c engine/source/gamelib/entity_pool.c \
        "${test_sdl_libs[@]}" "${test_links[@]}" -o "$test_binary"
    for test_case in "${test_cases[@]}"; do
        printf '%s: ' "$test_mode"
        "$test_binary" "$test_case"
    done
done
