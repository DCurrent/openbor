#!/usr/bin/env bash
# Damon V. Caskey
# 2026-12-01
# Exercise actual engine input scheduling helpers with controlled services.
set -euo pipefail
test_root=$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)
cd "$test_root"
test_build_dir=${OPENBOR_TEST_BUILD_DIR:-$(mktemp -d "${TMPDIR:-/tmp}/openbor-input-tick-engine.XXXXXX")}
mkdir -p "$test_build_dir"
test_compiler=${CC:-cc}
test_flags=(-std=gnu99 -O1 -g -Wall -Wextra -Werror -D_DEFAULT_SOURCE -DPP_TEST -DSDL=1 -DLINUX=1
    -Iengine -Iengine/sdl -Iengine/source -Iengine/source/gamelib -Iengine/source/gfxlib
    -Iengine/source/openborscript -Iengine/source/pnglib -Iengine/source/preprocessorlib
    -Iengine/source/ramlib -Iengine/source/randlib -Iengine/source/scriptlib
    -Iengine/source/webmlib -I"$test_build_dir" -UNDEBUG)
test_links=(-lm)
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
test_flags+=("${test_sdl_flags[@]}")
if [[ ! -f engine/version.h ]]; then
    mkdir -p "$test_build_dir/include"
    cat > "$test_build_dir/include/version.h" <<'VERSION_HEADER'
#define VERSION_NAME "OpenBOR"
#define VERSION_MAJOR "4"
#define VERSION_MINOR "0"
#define VERSION_BUILD "0"
#define VERSION_BUILD_INT 0
#define VERSION_COMMIT "input-tick-engine-test"
#define VERSION "input-tick-engine-test"
VERSION_HEADER
    test_flags+=("-I$test_build_dir/include")
fi

test_flags+=(-include engine/source/native_numeric.h)
python3 - "$test_build_dir/input_tick_engine.inc" <<'PY'
import pathlib, re, sys
source = pathlib.Path('engine/openbor.c').read_text()
tokens = re.compile(r'"(?:\\.|[^"\\])*"|\'(?:\\.|[^\'\\])*\'|/\*[\s\S]*?\*/|//[^\n]*|[{}]')
parts = []
structure = re.search(r'(?m)^typedef struct s_player_input_update\s*\{[^{}]*\}\s*s_player_input_update;', source)
if not structure:
    raise SystemExit('Expected production s_player_input_update definition')
parts.append(structure.group())
drain = re.search(r'(?m)^static int player_input_legacy_draining;', source)
if not drain:
    raise SystemExit('Expected production legacy drain state')
parts.append(drain.group())
for name in ('check_in_screen', 'player_input_gameplay_active',
             'player_native_input_finish', 'player_native_input_fence',
             'player_input_try_end_tick_context',
             'player_input_end_tick_context', 'player_input_tick_policy',
             'player_input_prepare_update', 'player_input_begin_tick',
             'player_input_tick_context_valid', 'player_input_commit_tick',
             'player_input_end_changed_context', 'player_input_pause_requested',
             'inputrefresh', 'execute_keyscripts'):
    matches = list(re.finditer(r'(?m)^(?:static )?(?:int|void|e_input_replay_result) ' + re.escape(name) + r'\([^;{}]*\)\s*\{', source))
    if len(matches) != 1:
        raise SystemExit(f'Expected exactly one production definition of {name}')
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
begin = '/* SIMULATION_TICK_EXECUTION_BEGIN */'
end = '/* SIMULATION_TICK_EXECUTION_END */'
if source.count(begin) != 1 or source.count(end) != 1:
    raise SystemExit('Expected one production simulation tick block')
start = source.index(begin) + len(begin)
parts.append(f'#line {source.count(chr(10), 0, start) + 1} "engine/openbor.c"\n'
    + source[start:source.index(end)])
pathlib.Path(sys.argv[1]).write_text('\n'.join(parts))
PY

"$test_compiler" "${test_flags[@]}" tests/test_input_tick_engine.c \
    engine/source/native_numeric.c \
    "${test_links[@]}" -o "$test_build_dir/test_input_tick_engine"
"$test_build_dir/test_input_tick_engine"
