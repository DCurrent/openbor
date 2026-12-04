#!/usr/bin/env bash
# Damon V. Caskey
# 2026-12-03
# Compile the actual native authoring, terrain allocation and delay functions.
set -euo pipefail
test_root=$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)
cd "$test_root"
test_build_dir=${OPENBOR_TEST_BUILD_DIR:-$(mktemp -d "${TMPDIR:-/tmp}/openbor-simulation-real.XXXXXX")}
mkdir -p "$test_build_dir"
test_compiler=${CC:-cc}
test_flags=(-std=gnu99 -O2 -Wall -Wextra -Werror -D_DEFAULT_SOURCE -DPP_TEST -DSDL=1 -DLINUX=1
    -Iengine -Iengine/sdl -Iengine/source -Iengine/source/gamelib -Iengine/source/gfxlib
    -Iengine/source/openborscript -Iengine/source/pnglib -Iengine/source/preprocessorlib
    -Iengine/source/ramlib -Iengine/source/randlib -Iengine/source/scriptlib
    -Iengine/source/webmlib -I"$test_build_dir" -UNDEBUG)
test_links=(-Wl,--wrap=calloc -Wl,--wrap=free -lm)
if [[ -n ${OPENBOR_TEST_CFLAGS:-} ]]; then
    read -r -a test_extra_flags <<< "$OPENBOR_TEST_CFLAGS"
    test_flags+=("${test_extra_flags[@]}")
fi
if [[ -n ${OPENBOR_TEST_LDFLAGS:-} ]]; then
    read -r -a test_extra_links <<< "$OPENBOR_TEST_LDFLAGS"
    test_links+=("${test_extra_links[@]}")
fi
# Authoring percentages and native arithmetic execute under the engine profile.
test_flags+=(-fno-fast-math -ffp-contract=off -frounding-math -ftrapping-math)
if [[ -n ${OPENBOR_TEST_SDL_CFLAGS:-} ]]; then
    read -r -a test_sdl_flags <<< "$OPENBOR_TEST_SDL_CFLAGS"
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
#define VERSION_COMMIT "simulation-real-test"
#define VERSION "simulation-real-test"
VERSION_HEADER
    test_flags+=("-I$test_build_dir/include")
fi

# Preserve complete production bodies and source locations. The fixture owns
# the engine globals and observation boundaries, never a copy of the algorithm.
python3 - "$test_build_dir/simulation_real_production.inc" <<'PY'
from pathlib import Path
import re
import sys

source = Path('engine/openbor.c').read_text()
tokens = re.compile(r'"(?:\\.|[^"\\])*"|\'(?:\\.|[^\'\\])*\'|/\*[\s\S]*?\*/|//[^\n]*|[{}]')
parts = []
for name in ('getValidFloat', 'generate_basemap', 'check_basemap',
             'check_basemap_index', 'calculate_edelay'):
    definitions = list(re.finditer(
        r'(?m)^(?:simulation_real_t|uint64_t|int|void)\s+' + re.escape(name)
        + r'\([^;{}]*\)\s*\{', source))
    if len(definitions) != 1:
        raise SystemExit(f'Expected one production definition of {name}')
    definition = definitions[0]
    depth = 0
    for token in tokens.finditer(source, definition.end() - 1):
        if token.group() == '{':
            depth += 1
        elif token.group() == '}':
            depth -= 1
            if depth == 0:
                line = source.count('\n', 0, definition.start()) + 1
                parts.append(f'#line {line} "engine/openbor.c"\n'
                             + source[definition.start():token.end()])
                break
    else:
        raise SystemExit(f'Unterminated production definition of {name}')
Path(sys.argv[1]).write_text('\n\n'.join(parts) + '\n')
PY

"$test_compiler" "${test_flags[@]}" tests/test_simulation_real.c \
    engine/source/scriptlib/NumericText.c engine/source/native_numeric.c \
    "${test_links[@]}" -o "$test_build_dir/test_simulation_real"
"$test_build_dir/test_simulation_real"
