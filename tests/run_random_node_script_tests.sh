#!/usr/bin/env bash
# Damon V. Caskey
# 2026-12-02
# Exercise production RNG wrappers, registrations, constants and real scripts.
set -euo pipefail
test_root=$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)
cd "$test_root"
test_build_dir=${OPENBOR_TEST_BUILD_DIR:-$(mktemp -d "${TMPDIR:-/tmp}/openbor-random-node-script.XXXXXX")}
mkdir -p "$test_build_dir/include"
test_compiler=${CC:-cc}
test_flags=(-std=gnu99 -O1 -g -Wall -Werror -D_DEFAULT_SOURCE -DPP_TEST=0 -DSDL=1 -DLINUX=1
    -ffunction-sections -fdata-sections -Iengine -Iengine/sdl -Iengine/source
    -Iengine/source/gamelib -Iengine/source/gfxlib -Iengine/source/openborscript
    -Iengine/source/pnglib -Iengine/source/preprocessorlib -Iengine/source/ramlib
    -Iengine/source/randlib -Iengine/source/scriptlib -Iengine/source/webmlib
    -Iengine/source/webmlib/halloc -Iengine/source/webmlib/nestegg)
test_links=(-Wl,--gc-sections -Wl,--wrap=realloc -lm)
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
elif command -v sdl2-config >/dev/null 2>&1; then
    read -r -a test_sdl_flags <<< "$(sdl2-config --cflags)"
else
    read -r -a test_sdl_flags <<< "$(pkg-config --cflags sdl2)"
fi
test_flags+=("${test_sdl_flags[@]}" "-I$test_build_dir" -UNDEBUG
    -include tests/script_profile_fixture_globals.h)
if [[ ! -f engine/version.h ]]; then
    cat > "$test_build_dir/include/version.h" <<'HEADER'
#define VERSION "random-node-script-test"
#define VERSION_NAME "OpenBOR"
#define VERSION_MAJOR "4"
#define VERSION_MINOR "0"
#define VERSION_BUILD "0"
#define VERSION_BUILD_INT 0
#define VERSION_COMMIT "random-node-script-test"
HEADER
    test_flags+=("-I$test_build_dir/include")
fi

python3 - "$test_build_dir" <<'PY'
import pathlib, re, sys
build = pathlib.Path(sys.argv[1])
index = pathlib.Path('engine/source/openborscript/index.c').read_text()
names = ['random_node_create', 'random_node_destroy', 'random_node_next',
         'random_node_get_state', 'random_node_set_state', 'rand', 'srand']
registrations = []
for name in names:
    function = ('system_' if name in ('rand', 'srand') else 'openbor_') + name
    matches = re.findall(r'List_InsertAfter\(&theFunctionList,\s*\(void\s*\*\)'
        + function + r',\s*"' + name + r'"\);', index)
    if len(matches) != 1:
        raise SystemExit(f'Expected one production RNG registration: {name}')
    if not re.search(r'functionRef == \(\(void \*\)' + function
        + r'\)\)\s*\{\s*return "' + name + r'";', index):
        raise SystemExit(f'Missing production RNG reverse name: {name}')
    registrations.append(matches[0])
(build / 'random_node_registration.inc').write_text('\n'.join(registrations) + '\n')

# Keep legacy adapters real without linking unrelated gameplay callbacks.
source = pathlib.Path('engine/openborscript.c').read_text()
tokens = re.compile(r'"(?:\\.|[^"\\])*"|\'(?:\\.|[^\'\\])*\'|/\*[\s\S]*?\*/|//[^\n]*|[{}]')
parts = []
for name in ('system_rand', 'system_srand', 'Script_Global_Clear'):
    matches = list(re.finditer(r'^(?:HRESULT|void) ' + name + r'\([^;{}]*\)\s*\{', source, re.M))
    if len(matches) != 1:
        raise SystemExit(f'Expected one production legacy RNG wrapper: {name}')
    match = matches[0]
    depth = 0
    for token in tokens.finditer(source, match.end() - 1):
        if token.group() == '{': depth += 1
        elif token.group() == '}':
            depth -= 1
            if depth == 0:
                line = source.count('\n', 0, match.start()) + 1
                extracted = f'#line {line} "engine/openborscript.c"\n' + source[match.start():token.end()] + '\n'
                if name == 'Script_Global_Clear':
                    (build / 'random_node_cleanup.inc').write_text(extracted)
                else:
                    parts.append(extracted)
                break
    else:
        raise SystemExit(f'Unterminated production RNG wrapper: {name}')
(build / 'random_node_legacy.inc').write_text('\n'.join(parts))
PY

test_sources=(tests/test_random_node_script.c engine/source/openborscript/random.c
    engine/source/openborscript/constants.c engine/source/gamelib/engine_profile.c
    engine/source/scriptlib/Interpreter.c engine/source/native_numeric.c engine/source/scriptlib/InterpreterCheckpoint.c
    engine/source/scriptlib/Instruction.c
    engine/source/scriptlib/Parser.c engine/source/scriptlib/ParserSet.c
    engine/source/scriptlib/Lexer.c engine/source/scriptlib/List.c
    engine/source/scriptlib/Stack.c engine/source/scriptlib/StackedSymbolTable.c
    engine/source/scriptlib/SymbolTable.c engine/source/gamelib/entity_pool.c engine/source/openborscript/varlist_registry.c engine/source/scriptlib/ScriptVariant.c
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
"$test_compiler" "${test_objects[@]}" "${test_links[@]}" \
    -o "$test_build_dir/test_random_node_script"
test_log="$test_build_dir/test_random_node_script.log"
if "$test_build_dir/test_random_node_script" > "$test_log" 2>&1; then
    tail -n 1 "$test_log"
else
    test_status=$?
    cat "$test_log"
    exit "$test_status"
fi
