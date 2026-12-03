#!/usr/bin/env bash
# Damon V. Caskey
# 2026-12-03
# Compile native world checkpoints and real scrolling/background continuation.
set -euo pipefail
test_root=$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)
cd "$test_root"
test_build_dir=${OPENBOR_TEST_BUILD_DIR:-$(mktemp -d "${TMPDIR:-/tmp}/openbor-world-checkpoint.XXXXXX")}
mkdir -p "$test_build_dir/include"
test_compiler=${CC:-cc}
test_flags=(-std=gnu99 -O1 -g -Wall -Werror -D_DEFAULT_SOURCE -DPP_TEST -DSDL=1 -DLINUX=1
    -ffunction-sections -fdata-sections -Iengine -Iengine/sdl -Iengine/source
    -Iengine/source/gamelib -Iengine/source/gfxlib -Iengine/source/openborscript
    -Iengine/source/pnglib -Iengine/source/preprocessorlib -Iengine/source/ramlib
    -Iengine/source/randlib -Iengine/source/scriptlib -Iengine/source/webmlib
    -UNDEBUG)
test_links=(-Wl,--gc-sections -Wl,--wrap=malloc -Wl,--wrap=calloc
    -Wl,--wrap=realloc -Wl,--wrap=free -Wl,--wrap=checkAlloc -lm)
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
#define VERSION_COMMIT "native-world-checkpoint-test"
#define VERSION "native-world-checkpoint-test"
HEADER
    test_flags+=("-I$test_build_dir/include")
fi
python3 - "$test_build_dir/native_world_runtime.inc" <<'EXTRACT'
import pathlib, re, sys
source = pathlib.Path('engine/openbor.c').read_text()
tokens = re.compile(r'"(?:\\.|[^"\\])*"|\'(?:\\.|[^\'\\])*\'|/\*[\s\S]*?\*/|//[^\n]*|[{}]')
parts = []
for name in ('update_scroller', 'update_scrolled_bg'):
    matches = list(re.finditer(r'(?m)^void ' + re.escape(name) + r'\([^;{}]*\)\s*\{', source))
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
                break
    else:
        raise SystemExit(f'Unterminated production definition of {name}')
pathlib.Path(sys.argv[1]).write_text('\n'.join(parts))
EXTRACT
"$test_compiler" "${test_flags[@]}" -I"$test_build_dir" \
    tests/test_native_world_checkpoint.c engine/source/native_world_checkpoint.c \
    "${test_links[@]}" -o "$test_build_dir/test_native_world_checkpoint"
if [[ $# -gt 0 ]]; then
    "$test_build_dir/test_native_world_checkpoint" "$@"
else
    "$test_build_dir/test_native_world_checkpoint"
    "$test_build_dir/test_native_world_checkpoint" population_exhaustion
    "$test_build_dir/test_native_world_checkpoint" resource_exhaustion
fi
