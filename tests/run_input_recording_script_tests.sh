#!/usr/bin/env bash
# Damon V. Caskey
# 2026-12-01
# Exercise production session ownership, script wrappers and named constants.
set -euo pipefail
test_root=$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)
cd "$test_root"
test_build_dir=${OPENBOR_TEST_BUILD_DIR:-$(mktemp -d "${TMPDIR:-/tmp}/openbor-input-recording-script.XXXXXX")}
test_fixture_source=${OPENBOR_TEST_FIXTURE_SOURCE:-tests/test_input_recording_script.c}
mkdir -p "$test_build_dir/include"
test_compiler=${CC:-cc}
test_flags=(-std=gnu99 -O1 -g -Wall -Werror -D_DEFAULT_SOURCE -DPP_TEST=0 -DSDL=1 -DLINUX=1
    -ffunction-sections -fdata-sections -Iengine -Iengine/sdl -Iengine/source
    -Iengine/source/gamelib -Iengine/source/gfxlib -Iengine/source/openborscript
    -Iengine/source/pnglib -Iengine/source/preprocessorlib -Iengine/source/ramlib
    -Iengine/source/randlib -Iengine/source/scriptlib -Iengine/source/webmlib
    -Iengine/source/webmlib/halloc -Iengine/source/webmlib/nestegg)
test_link_flags=(-Wl,--gc-sections -Wl,--wrap=malloc -Wl,--wrap=calloc -lm)
if [[ -n ${OPENBOR_TEST_CFLAGS:-} ]]; then
    read -r -a test_extra_flags <<< "$OPENBOR_TEST_CFLAGS"
    test_flags+=("${test_extra_flags[@]}")
fi
# Match the production native floating-point execution contract.
test_flags+=(-fno-fast-math -ffp-contract=off -frounding-math -ftrapping-math)
if [[ -n ${OPENBOR_TEST_LDFLAGS:-} ]]; then
    read -r -a test_extra_links <<< "$OPENBOR_TEST_LDFLAGS"
    test_link_flags+=("${test_extra_links[@]}")
fi
if [[ -n ${OPENBOR_TEST_SDL_CFLAGS:-} ]]; then
    read -r -a test_sdl_flags <<< "$OPENBOR_TEST_SDL_CFLAGS"
elif command -v sdl2-config >/dev/null 2>&1; then
    read -r -a test_sdl_flags <<< "$(sdl2-config --cflags)"
else
    read -r -a test_sdl_flags <<< "$(pkg-config --cflags sdl2)"
fi
test_flags+=("${test_sdl_flags[@]}" "-I$test_build_dir" -UNDEBUG
    -include tests/script_profile_fixture_globals.h)
if [[ ! -f engine/version.h ]]; then
    cat > "$test_build_dir/include/version.h" <<'HEADER'
#define VERSION "input-recording-script-test"
#define VERSION_NAME "OpenBOR"
#define VERSION_MAJOR "4"
#define VERSION_MINOR "0"
#define VERSION_BUILD "0"
#define VERSION_BUILD_INT 0
#define VERSION_COMMIT "input-recording-script-test"
HEADER
    test_flags+=("-I$test_build_dir/include")
fi

# Use the actual registrations and verify every published enum against the
# production constant mapper. Reverse names keep native-call diagnostics useful.
python3 - "$test_build_dir" <<'PY'
import pathlib, re, sys
build = pathlib.Path(sys.argv[1])
index = pathlib.Path('engine/source/openborscript/index.c').read_text()
functions = ['create_input_recording_session', 'input_recording_session_command',
    'get_input_recording_session_property']
registrations = []
for name in functions:
    matches = re.findall(r'List_InsertAfter\(&theFunctionList,\s*\(void\*\)openbor_'
        + name + r',\s*"' + name + r'"\);', index)
    if len(matches) != 1:
        raise SystemExit(f'Expected one production session registration: {name}')
    if not re.search(r'functionRef == \(\(void \*\)openbor_' + name
        + r'\)\)\s*\{\s*return "' + name + r'";', index):
        raise SystemExit(f'Missing production session reverse name: {name}')
    registrations.append(matches[0])
(build / 'input_recording_registration.inc').write_text('\n'.join(registrations) + '\n')
families = {
    'engine/source/openborscript/input_recording.h': [
        'e_input_session_command', 'e_input_session_property'],
    'engine/source/input_recording_session.h': ['e_input_recording_session_mode',
        'e_input_recording_session_result', 'e_input_recording_session_completion'],
    'engine/source/input_recording.h': ['e_input_recording_state', 'e_input_replay_result'],
    'engine/source/input_recording_file.h': ['e_input_recording_file_status'],
}
names = []
for path, enums in families.items():
    source = pathlib.Path(path).read_text()
    for enum in enums:
        match = re.search(r'typedef enum ' + enum + r'\s*\{([^}]+)\}', source)
        if not match:
            raise SystemExit(f'Missing enum {enum} in {path}')
        names.extend(re.findall(r'^    (INPUT_[A-Z0-9_]+)\b', match[1], re.M))
(build / 'input_recording_constants.inc').write_text(''.join(
    f'{{"{name}", {name}}},\n' for name in dict.fromkeys(names)))
PY

test_script_sources=(engine/source/scriptlib/Interpreter.c engine/source/native_numeric.c
    engine/source/scriptlib/InterpreterCheckpoint.c
    engine/source/scriptlib/Instruction.c engine/source/scriptlib/Parser.c
    engine/source/scriptlib/ParserSet.c engine/source/scriptlib/Lexer.c
    engine/source/scriptlib/List.c engine/source/scriptlib/Stack.c
    engine/source/scriptlib/StackedSymbolTable.c engine/source/scriptlib/SymbolTable.c
    engine/source/gamelib/entity_pool.c engine/source/openborscript/varlist_registry.c engine/source/scriptlib/ScriptVariant.c engine/source/scriptlib/NumericText.c engine/source/scriptlib/ScriptDecimal.c engine/source/scriptlib/ScriptVariantInteger.c
    engine/source/scriptlib/ImportCache.c engine/source/preprocessorlib/pp_parser.c
    engine/source/preprocessorlib/pp_lexer.c engine/source/preprocessorlib/pp_expr.c)
test_sources=("$test_fixture_source" engine/source/player_input.c
    engine/source/input_timeline.c engine/source/input_recording.c
    engine/source/input_recording_file.c engine/source/input_recording_session.c
    engine/source/openborscript/input_recording.c engine/source/openborscript/constants.c
    engine/source/gamelib/engine_profile.c "${test_script_sources[@]}")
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
"$test_compiler" "${test_objects[@]}" "${test_link_flags[@]}" \
    -o "$test_build_dir/test_input_recording_script"
test_log="$test_build_dir/test_input_recording_script.log"
if "$test_build_dir/test_input_recording_script" "$test_build_dir/creator-input.obortick" "$@" > "$test_log" 2>&1; then
    tail -n 1 "$test_log"
else
    test_status=$?
    cat "$test_log"
    exit "$test_status"
fi
