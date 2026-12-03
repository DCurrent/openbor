#!/usr/bin/env bash
# Damon V. Caskey
# 2026-12-02
# Verify defined numeric behavior and loud failures before undefined operations.
set -euo pipefail
test_root=$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)
cd "$test_root"
test_build_dir=${OPENBOR_TEST_BUILD_DIR:-$(mktemp -d "${TMPDIR:-/tmp}/openbor-script-numeric.XXXXXX")}
mkdir -p "$test_build_dir/include"
test_compiler=${CC:-cc}
test_flags=(-std=gnu99 -O1 -g -Wall -Werror -D_DEFAULT_SOURCE -DPP_TEST=0 -DSDL=1 -DLINUX=1
    -ffunction-sections -fdata-sections -Iengine -Iengine/sdl -Iengine/source
    -Iengine/source/gamelib -Iengine/source/gfxlib -Iengine/source/openborscript
    -Iengine/source/pnglib -Iengine/source/preprocessorlib -Iengine/source/ramlib
    -Iengine/source/randlib -Iengine/source/scriptlib -Iengine/source/webmlib
    -Iengine/source/webmlib/halloc -Iengine/source/webmlib/nestegg)
test_links=(-Wl,--gc-sections -Wl,--wrap=malloc -Wl,--wrap=calloc
    -Wl,--wrap=realloc -Wl,--wrap=free -lm)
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
elif pkg-config --exists sdl2; then
    read -r -a test_sdl_flags <<< "$(pkg-config --cflags sdl2)"
else
    test_sdl_flags=(-Iengine/android/app/jni/openbor/include/sdl)
fi
test_flags+=("${test_sdl_flags[@]}" "-I$test_build_dir" -UNDEBUG
    -include tests/script_profile_fixture_globals.h)
if [[ ! -f engine/version.h ]]; then
    cat > "$test_build_dir/include/version.h" <<'HEADER'
#define VERSION "script-numeric-test"
#define VERSION_NAME "OpenBOR"
#define VERSION_MAJOR "4"
#define VERSION_MINOR "0"
#define VERSION_BUILD "0"
#define VERSION_BUILD_INT 0
#define VERSION_COMMIT "script-numeric-test"
HEADER
    test_flags+=("-I$test_build_dir/include")
fi

python3 - "$test_build_dir" <<'PY'
import pathlib, re, sys
build = pathlib.Path(sys.argv[1])
source = pathlib.Path('engine/openborscript.c').read_text()
tokens = re.compile(r'"(?:\\.|[^"\\])*"|\'(?:\\.|[^\'\\])*\'|/\*[\s\S]*?\*/|//[^\n]*|[{}]')
functions = ('Script_Execute', 'system_conversion_target', 'system_conversion_error',
             'system_check_conversion', 'system_convert', 'system_string_to_int', 'system_string_to_float')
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
(build / 'script_numeric_engine.inc').write_text('\n'.join(parts))

index = pathlib.Path('engine/source/openborscript/index.c').read_text()
registrations = []
for function in functions:
    if not function.startswith(('system_', 'openbor_')): continue
    if function in ('system_conversion_target', 'system_conversion_error'): continue
    matches = re.findall(r'List_InsertAfter\(&theFunctionList,\s*\(void\s*\*\)'
        + function + r',\s*"[^"]+"\);', index)
    if len(matches) != 1:
        raise SystemExit(f'Expected one production registration: {function}')
    registrations.append(matches[0])
for function, name in (('math_trunc', 'trunc'), ('math_floor', 'floor'), ('math_ceil', 'ceil'),
                       ('math_pow', 'pow'), ('math_ssin', 'ssin'), ('math_scos', 'scos'),
                       ('openbor_transconst', 'openborconstant')):
    matches = re.findall(r'List_InsertAfter\(&theFunctionList,\s*\(void\s*\*\)'
        + function + r',\s*"' + name + r'"\);', index)
    if len(matches) != 1: raise SystemExit(f'Expected production registration: {name}')
    registrations.extend(matches)
(build / 'script_numeric_registration.inc').write_text('\n'.join(registrations) + '\n')
PY

test_sources=(tests/test_script_numeric_contract.c
    engine/source/openborscript/math.c engine/source/openborscript/constants.c
    engine/source/omath.c engine/source/gamelib/engine_profile.c
    engine/source/scriptlib/Interpreter.c engine/source/native_numeric.c engine/source/scriptlib/InterpreterCheckpoint.c
    engine/source/scriptlib/Instruction.c
    engine/source/scriptlib/Parser.c engine/source/scriptlib/ParserSet.c
    engine/source/scriptlib/Lexer.c engine/source/scriptlib/List.c
    engine/source/scriptlib/Stack.c engine/source/scriptlib/StackedSymbolTable.c
    engine/source/scriptlib/SymbolTable.c
    engine/source/scriptlib/NumericText.c engine/source/scriptlib/ScriptDecimal.c
    engine/source/gamelib/entity_pool.c engine/source/openborscript/varlist_registry.c engine/source/scriptlib/ScriptVariant.c engine/source/scriptlib/ScriptVariantInteger.c engine/source/scriptlib/ImportCache.c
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
"$test_compiler" "${test_objects[@]}" "${test_links[@]}" -o "$test_build_dir/test_script_numeric_contract"
test_log="$test_build_dir/test_script_numeric_contract.log"
# Malformed numeric-token regressions can repeatedly report the same error.
# Keep deliberate failure coverage from exhausting the build host's storage.
if (
    ulimit -c 0
    ulimit -f 1024
    "$test_build_dir/test_script_numeric_contract"
) > "$test_log" 2>&1; then
    tail -n 1 "$test_log"
else
    test_status=$?
    cat "$test_log"
    exit "$test_status"
fi
