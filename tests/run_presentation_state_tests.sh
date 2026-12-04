#!/usr/bin/env bash
# Damon V. Caskey
# 2026-12-02
# Exercise native maintenance and presentation using extracted engine code.
set -euo pipefail
test_root=$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)
cd "$test_root"
test_build_dir=${OPENBOR_TEST_BUILD_DIR:-$(mktemp -d "${TMPDIR:-/tmp}/openbor-presentation-state.XXXXXX")}
mkdir -p "$test_build_dir"
test_compiler=${CC:-cc}
test_flags=(-std=gnu99 -O1 -g -Wall -Wextra -Werror -D_DEFAULT_SOURCE -DPP_TEST -DSDL=1 -DLINUX=1
    -Iengine -Iengine/sdl -Iengine/source -Iengine/source/gamelib -Iengine/source/gfxlib
    -Iengine/source/openborscript -Iengine/source/pnglib -Iengine/source/preprocessorlib
    -Iengine/source/ramlib -Iengine/source/randlib -Iengine/source/scriptlib
    -Iengine/source/webmlib -I"$test_build_dir" -UNDEBUG)
test_links=()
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
    mkdir -p "$test_build_dir/include"
    cat > "$test_build_dir/include/version.h" <<'VERSION_HEADER'
#define VERSION_NAME "OpenBOR"
#define VERSION_MAJOR "4"
#define VERSION_MINOR "0"
#define VERSION_BUILD "0"
#define VERSION_BUILD_INT 0
#define VERSION_COMMIT "presentation-state-test"
#define VERSION "presentation-state-test"
VERSION_HEADER
    test_flags+=("-I$test_build_dir/include")
fi

python3 - "$test_build_dir/presentation_state.inc" <<'PY'
import pathlib, re, sys
source = pathlib.Path('engine/openbor.c').read_text()
tokens = re.compile(r'"(?:\\.|[^"\\])*"|\'(?:\\.|[^\'\\])*\'|/\*[\s\S]*?\*/|//[^\n]*|[{}]')
parts = []

def extract(pattern, name, semicolon=False):
    matches = list(re.finditer(pattern, source))
    if len(matches) != 1:
        raise SystemExit(f'Expected exactly one production definition of {name}')
    match = matches[0]
    depth = 0
    for token in tokens.finditer(source, match.end() - 1):
        if token.group() == '{': depth += 1
        elif token.group() == '}':
            depth -= 1
            if depth == 0:
                end = token.end()
                if semicolon:
                    if source[end:end+1] != ';':
                        raise SystemExit(f'Expected terminator for {name}')
                    end += 1
                line = source.count('\n', 0, match.start()) + 1
                parts.append(f'#line {line} "engine/openbor.c"\n' + source[match.start():end] + '\n')
                return
    raise SystemExit(f'Unterminated production definition of {name}')

extract(r'(?m)^const s_drawmethod plainmethod\s*=\s*\{', 'plainmethod', True)
for name in ('diff', 'inair', 'testplatform', 'check_platform_below',
             'entity_sort_id_add_offset', 'update_entity_sort_ids',
             'expire_textobjs', 'draw_textobjs', 'bar', 'display_ents'):
    extract(r'(?m)^(?:static )?(?:int|void|float|simulation_real_t|entity\s*\*)\s*' + re.escape(name)
            + r'\([^;{}]*\)\s*\{', name)
pathlib.Path(sys.argv[1]).write_text('\n'.join(parts))
PY

"$test_compiler" "${test_flags[@]}" tests/test_presentation_state.c \
    engine/source/gamelib/entity_pool.c \
    "${test_links[@]}" -lm -o "$test_build_dir/test_presentation_state"
"$test_build_dir/test_presentation_state"
