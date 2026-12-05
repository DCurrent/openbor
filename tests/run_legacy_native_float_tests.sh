#!/usr/bin/env bash
# Damon V. Caskey
# 2026-12-03
# Compile actual legacy float cases and toss dispatch with deterministic inputs.
set -euo pipefail
test_root=$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)
cd "$test_root"
test_build_dir=${OPENBOR_TEST_BUILD_DIR:-$(mktemp -d "${TMPDIR:-/tmp}/openbor-legacy-float.XXXXXX")}
mkdir -p "$test_build_dir/include"
test_compiler=${CC:-cc}
test_flags=(-std=gnu99 -O1 -g -Wall -Werror -D_DEFAULT_SOURCE -DPP_TEST -DSDL=1 -DLINUX=1
    -ffunction-sections -fdata-sections -Iengine -Iengine/sdl -Iengine/source
    -Iengine/source/gamelib -Iengine/source/gfxlib -Iengine/source/openborscript
    -Iengine/source/pnglib -Iengine/source/preprocessorlib -Iengine/source/ramlib
    -Iengine/source/randlib -Iengine/source/scriptlib -Iengine/source/webmlib
    -Iengine/source/webmlib/halloc -Iengine/source/webmlib/nestegg
    "-I$test_build_dir" -UNDEBUG)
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
else
    read -r -a test_sdl_flags <<< "$(pkg-config --cflags sdl2)"
fi
test_flags+=("${test_sdl_flags[@]}")
if [[ ! -f engine/version.h ]]; then
    cat > "$test_build_dir/include/version.h" <<'HEADER'
#define VERSION_NAME "OpenBOR"
#define VERSION_MAJOR "4"
#define VERSION_MINOR "0"
#define VERSION_BUILD "0"
#define VERSION_BUILD_INT 0
#define VERSION_COMMIT "legacy-native-float-test"
#define VERSION "legacy-native-float-test"
HEADER
    test_flags+=("-I$test_build_dir/include")
fi

python3 - "$test_build_dir/legacy_native_float.inc" <<'PY'
import pathlib, re, sys
source = pathlib.Path('engine/openborscript.c').read_text()
tokens = re.compile(r'"(?:\\.|[^"\\])*"|\'(?:\\.|[^\'\\])*\'|/\*[\s\S]*?\*/|//[^\n]*|[{}]')

def complete_block(start):
    opening = source.index('{', start)
    depth = 0
    for token in tokens.finditer(source, opening):
        if token.group() == '{':
            depth += 1
        elif token.group() == '}':
            depth -= 1
            if depth == 0:
                return source[start:token.end()]
    raise SystemExit(f'Unterminated production block near {source[start:start + 80]!r}, depth={depth}')

def function(name):
    matches = list(re.finditer(r'(?m)^(?:static )?HRESULT ' + re.escape(name) + r'\([^;{}]*\)\s*\{', source))
    if len(matches) != 1:
        raise SystemExit(f'Expected one production function: {name}')
    return complete_block(matches[0].start())

parts = [complete_block(source.index('enum entityproperty_enum')) + ';',
         function('dc_native_float_argument')]
change_start = source.index('HRESULT openbor_changeentityproperty(')
change = source[change_start:source.index('HRESULT openbor_tossentity(', change_start)]
prefix = change[change.index('    *pretvar = NULL;'):change.index('    switch(propind)')]
parts.append('HRESULT openbor_changeentityproperty(ScriptVariant **varlist, ScriptVariant **pretvar, int paramCount)\n'
             '{\n    entity *ent = NULL;\n    int propind;\n' + prefix + '    switch(propind)\n    {\n')
for name in ('position', 'x', 'z', 'a', 'velocity'):
    marker = f'    case _ep_{name}:\n'
    if change.count(marker) != 1:
        raise SystemExit(f'Expected one native float case: {name}')
    start = source.index(marker, source.index(change))
    parts.append(complete_block(start))
parts.append('    default:\n    {\n        goto changeentityproperty_error;\n    }\n'
             '    }\n    return S_OK;\nchangeentityproperty_error:\n    return E_FAIL;\n}')
parts.append(function('openbor_tossentity'))
pathlib.Path(sys.argv[1]).write_text('\n\n'.join(parts) + '\n')
PY

"$test_compiler" "${test_flags[@]}" tests/test_legacy_native_float.c \
    engine/source/gamelib/entity_pool.c engine/source/openborscript/varlist_registry.c \
    engine/source/scriptlib/ScriptVariant.c engine/source/scriptlib/ScriptVariantInteger.c \
    engine/source/scriptlib/NumericText.c engine/source/scriptlib/ScriptDecimal.c \
    engine/source/scriptlib/NativeFloat.c "${test_links[@]}" \
    -o "$test_build_dir/test_legacy_native_float"
"$test_build_dir/test_legacy_native_float" > "$test_build_dir/test_legacy_native_float.log" 2>&1 || {
    test_status=$?
    cat "$test_build_dir/test_legacy_native_float.log"
    exit "$test_status"
}
tail -n 1 "$test_build_dir/test_legacy_native_float.log"
