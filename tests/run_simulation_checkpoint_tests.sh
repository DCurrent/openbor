#!/usr/bin/env bash
# Damon V. Caskey
# 2026-12-02
# Exercise atomic native entity, script, RNG and input restoration.
set -euo pipefail
test_root=$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)
cd "$test_root"
test_build_dir=${OPENBOR_TEST_BUILD_DIR:-$(mktemp -d "${TMPDIR:-/tmp}/openbor-simulation-checkpoint.XXXXXX")}
mkdir -p "$test_build_dir/include"
test_compiler=${CC:-cc}
test_flags=(-std=gnu99 -O1 -g -Wall -Werror -D_DEFAULT_SOURCE -DPP_TEST=0 -DSDL=1 -DLINUX=1
    -ffunction-sections -fdata-sections -Iengine -Iengine/sdl -Iengine/source
    -Iengine/source/gamelib -Iengine/source/gfxlib -Iengine/source/openborscript
    -Iengine/source/pnglib -Iengine/source/preprocessorlib -Iengine/source/ramlib
    -Iengine/source/randlib -Iengine/source/scriptlib -Iengine/source/webmlib
    -Iengine/source/webmlib/halloc -Iengine/source/webmlib/nestegg)
test_links=(-Wl,--gc-sections -Wl,--wrap=malloc -Wl,--wrap=calloc -Wl,--wrap=realloc -Wl,--wrap=free -lm)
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
    read -r -a test_sdl_libs <<< "${OPENBOR_TEST_SDL_LIBS:?Set OPENBOR_TEST_SDL_LIBS with SDL flags}"
elif command -v sdl2-config >/dev/null 2>&1; then
    read -r -a test_sdl_flags <<< "$(sdl2-config --cflags)"
    read -r -a test_sdl_libs <<< "$(sdl2-config --libs)"
elif pkg-config --exists sdl2; then
    read -r -a test_sdl_flags <<< "$(pkg-config --cflags sdl2)"
    read -r -a test_sdl_libs <<< "$(pkg-config --libs sdl2)"
else
    echo "SDL2 development flags are required; set OPENBOR_TEST_SDL_CFLAGS and OPENBOR_TEST_SDL_LIBS." >&2
    exit 1
fi
test_flags+=("${test_sdl_flags[@]}" "-I$test_build_dir" -UNDEBUG
    -include tests/script_profile_fixture_globals.h)
if [[ ! -f engine/version.h ]]; then
    cat > "$test_build_dir/include/version.h" <<'HEADER'
#define VERSION "simulation-checkpoint-test"
#define VERSION_NAME "OpenBOR"
#define VERSION_MAJOR "4"
#define VERSION_MINOR "0"
#define VERSION_BUILD "0"
#define VERSION_BUILD_INT 0
#define VERSION_COMMIT "simulation-checkpoint-test"
HEADER
    test_flags+=("-I$test_build_dir/include")
fi

test_flags+=(-include engine/source/native_numeric.h)
python3 - "$test_build_dir" <<'PY'
import pathlib, re, sys
build = pathlib.Path(sys.argv[1])
source = pathlib.Path('engine/openborscript.c').read_text()
tokens = re.compile(r'"(?:\\.|[^"\\])*"|\'(?:\\.|[^\'\\])*\'|/\*[\s\S]*?\*/|//[^\n]*|[{}]')
functions = ('clear_named_var_list', 'Varlist_Init', 'Varlist_Clear', 'Varlist_Cleanup',
    'Varlist_GetByName', 'Varlist_SetByName', 'Varlist_GetByIndex', 'Varlist_SetByIndex',
    'Varlist_AddByIndex', 'Varlist_DeleteByIndex', 'Varlist_DeleteByName', '_freeheapnode',
    'Script_Init', 'execute_init_method', 'Script_Copy', 'Script_Clear', 'Script_Execute',
    'system_isempty', 'system_getglobalvar', 'system_setglobalvar',
    'system_getlocalvar', 'system_setlocalvar', 'system_free', 'openbor_array',
    'openbor_size', 'openbor_get', 'openbor_set', 'openbor_delete', 'openbor_add',
    'openbor_reset', 'openbor_next', 'openbor_previous', 'openbor_islast',
    'openbor_isfirst', 'openbor_isarray', 'openbor_key', 'openbor_value')
parts = []
for name in functions:
    matches = list(re.finditer(r'(?m)^(?:static )?(?:void|int|bool|HRESULT|ScriptVariant\s*\*)\s*'
        + name + r'\([^;{}]*\)\s*\{', source))
    if len(matches) != 1:
        raise SystemExit(f'Expected one production definition: {name}')
    match = matches[0]
    depth = 0
    for token in tokens.finditer(source, match.end() - 1):
        if token.group() == '{': depth += 1
        elif token.group() == '}':
            depth -= 1
            if depth == 0:
                line = source.count('\n', 0, match.start()) + 1
                parts.append(f'#line {line} "engine/openborscript.c"\n'
                    + source[match.start():token.end()] + '\n')
                break
    else:
        raise SystemExit(f'Unterminated production definition: {name}')
(build / 'simulation_checkpoint_engine.inc').write_text('\n'.join(parts))

index = pathlib.Path('engine/source/openborscript/index.c').read_text()
registrations = []
for function in functions:
    if not function.startswith(('system_', 'openbor_')): continue
    matches = re.findall(r'List_InsertAfter\(&theFunctionList,\s*\(void\s*\*\)'
        + function + r',\s*"[^"]+"\);', index)
    if len(matches) != 1:
        raise SystemExit(f'Expected one production registration: {function}')
    registrations.append(matches[0])
function = 'openbor_random_node_next'
matches = re.findall(r'List_InsertAfter\(&theFunctionList,\s*\(void\s*\*\)'
    + function + r',\s*"random_node_next"\);', index)
if len(matches) != 1: raise SystemExit('Expected production RNG registration')
registrations.extend(matches)
(build / 'simulation_checkpoint_registration.inc').write_text('\n'.join(registrations) + '\n')
PY

# Copy the actual engine functions, retaining source line information. The
# fixture supplies controlled world fields and callback bridges; compiled
# script execution, input mapping, queues and command history use production code.
python3 - "$test_build_dir/simulation_checkpoint_input.inc" "$test_build_dir/simulation_checkpoint_entities.inc" <<'PY'
import pathlib, re, sys
source = pathlib.Path('engine/openbor.c').read_text()
tokens = re.compile(r'"(?:\\.|[^"\\])*"|\'(?:\\.|[^\'\\])*\'|/\*[\s\S]*?\*/|//[^\n]*|[{}]')
parts = []
def function(name):
    matches = list(re.finditer(r'(?m)^(?:static )?(?:void|int|uint64_t|key_mask_t|float|simulation_real_t|bool|int64_t|e_direction) ' + re.escape(name) + r'\([^;{}]*\)\s*\{', source))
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
parts.clear()
table = re.search(r'(?ms)^static const int special_attack_table\[MAX_ATKS\] = \{.*?^\};', source)
if not table: raise SystemExit('Missing production special attack lookup')
parts.append(table.group())
for name in ('diff', 'inair', 'animation_timestamp_add_bounded',
             'animation_timestamp_from_delay', 'calculate_edelay', 'update_frame',
             'colorset_timed_expire', 'update_animation', 'check_move', 'common_drop',
             'direction_get_adjustment_result', 'adjust_bind', 'offense_result_damage',
             'defense_result_damage', 'calculate_force_damage', 'is_attack_type_special',
             'checkdamage'):
    function(name)
pathlib.Path(sys.argv[2]).write_text('\n'.join(parts))
PY

test_sources=(tests/test_simulation_checkpoint.c
    engine/source/openborscript/varlist_registry.c
    engine/source/simulation_checkpoint.c
    engine/source/native_entity_checkpoint.c
    engine/source/native_world_checkpoint.c
    engine/source/openborscript/varlist_checkpoint.c
    engine/source/scriptlib/InterpreterCheckpoint.c
    engine/sdl/joysticks.c engine/source/player_input.c engine/source/input_timeline.c
    engine/source/input_recording.c engine/source/input_recording_file.c
    engine/source/input_recording_session.c engine/source/gamelib/entity_pool.c
    engine/source/openborscript/random.c
    engine/source/randlib/rand32.c engine/source/gamelib/engine_profile.c
    engine/source/scriptlib/Interpreter.c engine/source/native_numeric.c
    engine/source/scriptlib/Instruction.c
    engine/source/scriptlib/Parser.c engine/source/scriptlib/ParserSet.c
    engine/source/scriptlib/Lexer.c engine/source/scriptlib/List.c
    engine/source/scriptlib/Stack.c engine/source/scriptlib/StackedSymbolTable.c
    engine/source/scriptlib/SymbolTable.c
    engine/source/scriptlib/NumericText.c engine/source/scriptlib/ScriptDecimal.c engine/source/scriptlib/ScriptVariantInteger.c engine/source/scriptlib/ImportCache.c
    engine/source/preprocessorlib/pp_parser.c engine/source/preprocessorlib/pp_lexer.c
    engine/source/preprocessorlib/pp_expr.c)
test_objects=()
if [[ ${OPENBOR_TEST_LEGACY_PACKED_ALIGNMENT:-0} == 1 ]]; then
    echo 'UBSan alignment excluded only for legacy ParserSet.c and pp_parser.c.'
fi
for test_source in "${test_sources[@]}"; do
    test_object="$test_build_dir/${test_source//\//_}.o"
    test_source_flags=()
    if [[ ${OPENBOR_TEST_LEGACY_PACKED_ALIGNMENT:-0} == 1 ]]; then
        case "$test_source" in
            engine/source/scriptlib/ParserSet.c|engine/source/preprocessorlib/pp_parser.c)
                test_source_flags+=(-fno-sanitize=alignment) ;;
        esac
    fi
    "$test_compiler" "${test_flags[@]}" "${test_source_flags[@]}" \
        -c "$test_source" -o "$test_object"
    test_objects+=("$test_object")
done
"$test_compiler" "${test_objects[@]}" "${test_sdl_libs[@]}" "${test_links[@]}" -o "$test_build_dir/test_simulation_checkpoint"
test_cases=(continuation capture_failures restore_failures guards entity_plans world_plans entities
    all_continuation all_capture_failures all_restore_failures all_guards all_arrays)
if [[ $# -gt 0 ]]; then test_cases=("$@"); fi
ulimit -c 0
for test_case in "${test_cases[@]}"; do
    test_log="$test_build_dir/test_simulation_checkpoint_$test_case.log"
    if "$test_build_dir/test_simulation_checkpoint" "$test_case" > "$test_log" 2>&1; then
        tail -n 1 "$test_log"
    else
        test_status=$?
        cat "$test_log"
        exit "$test_status"
    fi
done
