#!/usr/bin/env bash
# Damon V. Caskey
# 2026-11-29
# Compile production command/configuration helpers without starting the game.
set -euo pipefail
test_root=$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)
cd "$test_root"
test_build_dir=${OPENBOR_TEST_BUILD_DIR:-$(mktemp -d "${TMPDIR:-/tmp}/openbor-controls-authoring.XXXXXX")}
mkdir -p "$test_build_dir"
test_compiler=${CC:-cc}
test_flags=(-std=gnu99 -O1 -Wall -Wextra -Werror -D_DEFAULT_SOURCE -DPP_TEST -DSDL=1 -DLINUX=1
    -ffunction-sections -fdata-sections -Iengine -Iengine/sdl -Iengine/source
    -Iengine/source/gamelib -Iengine/source/gfxlib -Iengine/source/openborscript
    -Iengine/source/pnglib -Iengine/source/preprocessorlib -Iengine/source/ramlib
    -Iengine/source/randlib -Iengine/source/scriptlib -Iengine/source/webmlib
    -Iengine/source/webmlib/halloc -Iengine/source/webmlib/nestegg "-I$test_build_dir")
if [[ -n ${OPENBOR_TEST_CFLAGS:-} ]]; then
    read -r -a test_extra_flags <<< "$OPENBOR_TEST_CFLAGS"
    test_flags+=("${test_extra_flags[@]}")
fi
if [[ -n ${OPENBOR_TEST_SDL_CFLAGS:-} ]]; then
    read -r -a test_sdl_flags <<< "$OPENBOR_TEST_SDL_CFLAGS"
elif command -v sdl2-config >/dev/null 2>&1; then
    read -r -a test_sdl_flags <<< "$(sdl2-config --cflags)"
else
    read -r -a test_sdl_flags <<< "$(pkg-config --cflags sdl2)"
fi
test_flags+=("${test_sdl_flags[@]}" -UNDEBUG)
if [[ ! -f engine/version.h ]]; then
    mkdir -p "$test_build_dir/include"
    cat > "$test_build_dir/include/version.h" <<'VERSION_HEADER'
#define VERSION_NAME "OpenBOR"
#define VERSION_MAJOR "4"
#define VERSION_MINOR "0"
#define VERSION_BUILD "0"
#define VERSION_BUILD_INT 0
#define VERSION_COMMIT "controls-authoring-test"
#define VERSION "controls-authoring-test"
VERSION_HEADER
    test_flags+=("-I$test_build_dir/include")
fi

# Extract the actual definitions on every run, including the shared parser
# used by com and cancel. The fixture contains no parser or menu implementation.
python3 - "$test_build_dir/controls_authoring_engine.inc" <<'PY'
from pathlib import Path
import re
import sys
source = Path('engine/openbor.c').read_text()
tokens = re.compile(r'"(?:\\.|[^"\\])*"|\'(?:\\.|[^\'\\])*\'|/\*[\s\S]*?\*/|//[^\n]*|[{}]')
parts = []
for name in ('s_command_token', 's_command_token_reader'):
    matches = list(re.finditer(r'(?m)^typedef struct ' + name + r'\s*\{[^}]*\}\s*' + name + r';', source))
    if len(matches) != 1:
        raise SystemExit(f'Expected one production typedef for {name}')
    match = matches[0]
    parts.append(f'#line {source.count(chr(10), 0, match.start()) + 1} "engine/openbor.c"\n' + match.group())
for name in ('command_token_update_quote_state', 'command_token_reader_next',
             'command_token_equals', 'command_token_get_uint64',
             'command_token_get_freespecial_number', 'command_token_get_input_flag',
             'command_token_get_input_requirement', 'command_token_get_chord_time_modifier',
             'command_token_get_sequence_grace_time_modifier', 'special_command_parse_sequence',
             'command_input_hold_start_update', 'command_input_history_push',
             'command_input_history_previous', 'command_input_event_matches_press',
             'command_input_event_matches_hold', 'command_input_history_previous_for_step',
             'match_special_command',
             'clearbuttons', 'apply_controls', 'translate_SDID', 'safe_set', 'player_check_special',
             'control_menu_entries', 'control_menu_visible_rows', 'control_menu_scroll_start',
             'keyboard_setup'):
    matches = list(re.finditer(r'(?m)^(?:static )?(?:bool|void|int|const char\*|const s_command_input_event\*)\s+' + re.escape(name) + r'\([^;{}]*\)\s*\{', source))
    if len(matches) != 1:
        raise SystemExit(f'Expected one production definition of {name}')
    match = matches[0]
    depth = 0
    for token in tokens.finditer(source, match.end() - 1):
        if token.group() == '{': depth += 1
        elif token.group() == '}':
            depth -= 1
            if depth == 0:
                parts.append(f'#line {source.count(chr(10), 0, match.start()) + 1} "engine/openbor.c"\n' + source[match.start():token.end()])
                break
    else:
        raise SystemExit(f'Unterminated production definition of {name}')
Path(sys.argv[1]).write_text('\n\n'.join(parts) + '\n')
PY

"$test_compiler" "${test_flags[@]}" tests/test_controls_authoring.c \
    -Wl,--gc-sections -lm -o "$test_build_dir/test_controls_authoring"
test_log="$test_build_dir/test_controls_authoring.log"
if "$test_build_dir/test_controls_authoring" > "$test_log" 2>&1; then
    tail -n 1 "$test_log"
else
    test_status=$?
    cat "$test_log"
    exit "$test_status"
fi
