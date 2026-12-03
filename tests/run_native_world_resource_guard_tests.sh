#!/usr/bin/env bash
# Damon V. Caskey
# 2026-12-03
# Exercise production script/resource mutation paths against the real epoch.
set -euo pipefail
test_root=$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)
cd "$test_root"
test_build_dir=${OPENBOR_TEST_BUILD_DIR:-$(mktemp -d "${TMPDIR:-/tmp}/openbor-world-resource-guards.XXXXXX")}
mkdir -p "$test_build_dir/include"
test_compiler=${CC:-cc}
test_flags=(-std=gnu99 -O1 -g -Wall -Werror -D_DEFAULT_SOURCE -DPP_TEST -DSDL=1 -DLINUX=1
    -ffunction-sections -fdata-sections -Iengine -Iengine/sdl -Iengine/source
    -Iengine/source/gamelib -Iengine/source/gfxlib -Iengine/source/openborscript
    -Iengine/source/pnglib -Iengine/source/preprocessorlib -Iengine/source/ramlib
    -Iengine/source/randlib -Iengine/source/scriptlib -Iengine/source/webmlib -UNDEBUG)
test_links=(-Wl,--gc-sections -Wl,--wrap=checkAlloc -Wl,--wrap=free
    -Wl,--wrap=realloc -Wl,--wrap=entity_checkpoint_resources_changed -lm)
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
#define VERSION_COMMIT "native-world-resource-guard-test"
#define VERSION "native-world-resource-guard-test"
HEADER
    test_flags+=("-I$test_build_dir/include")
fi

# Retain complete production definitions, including validation, conversion,
# allocation and the hook itself. Balanced tokens ignore comments and literals;
# missing/duplicate definitions fail instead of silently testing stale copies.
python3 - "$test_build_dir/native_world_resource_runtime.inc" <<'EXTRACT'
import pathlib, re, sys
tokens = re.compile(r'"(?:\\.|[^"\\])*"|\'(?:\\.|[^\'\\])*\'|/\*[\s\S]*?\*/|//[^\n]*|[{}]')
parts = []

def definition(path, name, enum=False):
    source = pathlib.Path(path).read_text()
    pattern = (r'(?m)^enum\s+' + re.escape(name) + r'\s*\{') if enum else (
        r'(?m)^(?:static\s+)?(?:HRESULT|int|void)\s+' + re.escape(name) + r'\([^;{}]*\)\s*\{')
    matches = list(re.finditer(pattern, source))
    if len(matches) != 1:
        raise SystemExit(f'Expected one production definition of {name}, found {len(matches)}')
    match = matches[0]
    depth = 0
    for token in tokens.finditer(source, match.end() - 1):
        if token.group() == '{': depth += 1
        elif token.group() == '}':
            depth -= 1
            if depth == 0:
                end = token.end()
                if enum:
                    semicolon = re.match(r'\s*;', source[end:])
                    if not semicolon: raise SystemExit(f'Unterminated enum {name}')
                    end += semicolon.end()
                line = source.count('\n', 0, match.start()) + 1
                parts.append(f'#line {line} "{path}"\n' + source[match.start():end] + '\n')
                return
    raise SystemExit(f'Unterminated production definition of {name}')

definition('engine/source/utils.c', 'searchList')
path = 'engine/source/openborscript/level.c'
source = pathlib.Path(path).read_text()
macro = re.findall(r'(?m)^#define invalid_pointer_input[^\n]*$', source)
if len(macro) != 1: raise SystemExit('Missing production pointer argument policy')
parts.extend(macro)
for name in ('levelproperty_enum', 'basemap_enum', 'terrain_enum'):
    definition(path, name, enum=True)
for name in ('mapstrings_levelproperty', 'openbor_set_set_property',
             'openbor_set_level_property', 'openbor_changelevelproperty'):
    definition(path, name)
parts.append('#undef invalid_pointer_input\n')
path = 'engine/openborscript.c'
for name in ('gtop_enum', 'getbglp_enum'):
    definition(path, name, enum=True)
for name in ('mapstrings_textobjproperty', 'openbor_textobj_set_text',
             'openbor_changetextobjproperty', 'openbor_settextobj',
             'openbor_cleartextobj', '_changelayerproperty'):
    definition(path, name)
definition('engine/openbor.c', 'expire_textobjs')
pathlib.Path(sys.argv[1]).write_text('\n'.join(parts))
EXTRACT

"$test_compiler" "${test_flags[@]}" -I"$test_build_dir" \
    tests/test_native_world_resource_guards.c \
    engine/source/gamelib/entity_pool.c engine/source/openborscript/global_config.c \
    engine/source/openborscript/common_property.c engine/source/openborscript/varlist_registry.c engine/source/scriptlib/ScriptVariant.c \
    engine/source/scriptlib/NumericText.c engine/source/scriptlib/ScriptDecimal.c engine/source/scriptlib/NativeFloat.c engine/source/scriptlib/ScriptVariantInteger.c "${test_links[@]}" \
    -o "$test_build_dir/test_native_world_resource_guards"
"$test_build_dir/test_native_world_resource_guards"
