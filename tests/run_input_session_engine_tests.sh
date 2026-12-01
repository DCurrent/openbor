#!/usr/bin/env bash
# Damon V. Caskey
# 2026-12-01
# Exercise creator control and source recovery at the production engine boundary.
set -euo pipefail
test_root=$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)
cd "$test_root"
test_build_dir=${OPENBOR_TEST_BUILD_DIR:-$(mktemp -d "${TMPDIR:-/tmp}/openbor-input-session-engine.XXXXXX")}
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
#define VERSION_COMMIT "input-session-engine-test"
#define VERSION "input-session-engine-test"
VERSION_HEADER
    test_flags+=("-I$test_build_dir/include")
fi

python3 - "$test_build_dir/input_session_engine.inc" <<'PY'
import pathlib, re, sys
source = pathlib.Path('engine/openbor.c').read_text()
tokens = re.compile(r'"(?:\\.|[^"\\])*"|\'(?:\\.|[^\'\\])*\'|/\*[\s\S]*?\*/|//[^\n]*|[{}]')
begin = '/* INPUT_SESSION_ENGINE_BOUNDARY_BEGIN */'
end = '/* INPUT_SESSION_ENGINE_BOUNDARY_END */'
if source.count(begin) != 1 or source.count(end) != 1:
    raise SystemExit('Expected one production session boundary block')
parts = [source.split(begin, 1)[1].split(end, 1)[0]]
structure = re.search(r'(?m)^typedef struct s_player_input_update\s*\{[^{}]*\}\s*s_player_input_update;', source)
if not structure:
    raise SystemExit('Expected production s_player_input_update definition')
parts.append(structure.group())
drain = re.search(r'(?m)^static int player_input_legacy_draining;', source)
if not drain:
    raise SystemExit('Expected production legacy drain state')
parts.append(drain.group())
for name in ('check_in_screen',
             'player_native_input_finish', 'player_native_input_fence',
             'player_input_try_end_tick_context',
             'player_input_end_tick_context', 'player_input_tick_policy',
             'player_input_prepare_update', 'player_input_begin_tick',
             'player_input_tick_context_valid', 'player_input_commit_tick',
             'player_input_end_changed_context',
             'player_input_session_prepare_update', 'load_saved_game'):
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
pathlib.Path(sys.argv[1]).write_text('\n'.join(parts))
PY

"$test_compiler" "${test_flags[@]}" tests/test_input_session_engine.c \
    "${test_links[@]}" -o "$test_build_dir/test_input_session_engine"
"$test_build_dir/test_input_session_engine"
