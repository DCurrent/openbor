#!/usr/bin/env bash
# Damon V. Caskey
# 2026-11-29
# Test SDL event/device handling and Android action composition without hardware.
set -euo pipefail
test_root=$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)
cd "$test_root"
test_build_dir=${OPENBOR_TEST_BUILD_DIR:-$(mktemp -d "${TMPDIR:-/tmp}/openbor-controls.XXXXXX")}
mkdir -p "$test_build_dir/include"
test_compiler=${CC:-cc}
test_flags=(-std=gnu99 -O1 -g -Wall -Werror -DPP_TEST -D_DEFAULT_SOURCE -DSDL=1 -DLINUX=1
    -ffunction-sections -fdata-sections -Iengine -Iengine/sdl -Iengine/source
    -Iengine/source/gamelib -Iengine/source/gfxlib -Iengine/source/openborscript
    -Iengine/source/pnglib -Iengine/source/preprocessorlib -Iengine/source/ramlib
    -Iengine/source/randlib -Iengine/source/scriptlib -Iengine/source/webmlib
    -Iengine/source/webmlib/halloc -Iengine/source/webmlib/nestegg)
if [[ -n ${OPENBOR_TEST_CFLAGS:-} ]]; then
    read -r -a test_extra_flags <<< "$OPENBOR_TEST_CFLAGS"
    test_flags+=("${test_extra_flags[@]}")
fi
if [[ -n ${OPENBOR_TEST_SDL_CFLAGS:-} ]]; then
    read -r -a test_sdl_flags <<< "$OPENBOR_TEST_SDL_CFLAGS"
    read -r -a test_sdl_libs <<< "$OPENBOR_TEST_SDL_LIBS"
elif command -v sdl2-config >/dev/null 2>&1; then
    read -r -a test_sdl_flags <<< "$(sdl2-config --cflags)"
    read -r -a test_sdl_libs <<< "$(sdl2-config --libs)"
else
    read -r -a test_sdl_flags <<< "$(pkg-config --cflags sdl2)"
    read -r -a test_sdl_libs <<< "$(pkg-config --libs sdl2)"
fi
test_link_flags=(-Wl,--gc-sections -Wl,--wrap=malloc -Wl,--wrap=calloc -Wl,--wrap=realloc -lm)
if [[ -n ${OPENBOR_TEST_LDFLAGS:-} ]]; then
    read -r -a test_extra_links <<< "$OPENBOR_TEST_LDFLAGS"
    test_link_flags+=("${test_extra_links[@]}")
fi
test_flags+=("${test_sdl_flags[@]}" "-I$test_build_dir" -UNDEBUG)
if [[ ! -f engine/version.h ]]; then
    cat > "$test_build_dir/include/version.h" <<'HEADER'
#define VERSION "control-test"
#define VERSION_NAME "OpenBOR"
#define VERSION_MAJOR "4"
#define VERSION_MINOR "0"
#define VERSION_BUILD "0"
#define VERSION_BUILD_INT 0
#define VERSION_COMMIT "control-test"
HEADER
    test_flags+=("-I$test_build_dir/include")
fi

# The layout checks use the production Android defaults alongside the actual
# input hit testing, so spacing changes cannot silently create extra presses.
python3 - "$test_build_dir/controls_touch_defaults.inc" <<'PY'
from pathlib import Path
import re
import sys
source = Path('engine/android/app/jni/openbor/video.c').read_text()
signature = re.search(r'(?m)^static void setup_touch_default\([^;{}]*\)\s*\{', source)
if signature is None:
    raise SystemExit('Missing production touch defaults')
tokens = re.compile(r'"(?:\\.|[^"\\])*"|\'(?:\\.|[^\'\\])*\'|/\*[\s\S]*?\*/|//[^\n]*|[{}]')
depth = 0
for token in tokens.finditer(source, signature.end() - 1):
    if token.group() == '{':
        depth += 1
    elif token.group() == '}':
        depth -= 1
        if depth == 0:
            function = source[signature.start():token.end()]
            break
else:
    raise SystemExit('Unterminated production touch defaults')
dock = re.search(r'(?m)^#define DOCKTOP[^\n]*', source)
Path(sys.argv[1]).write_text(dock.group() + '\nstatic int screendocking;\n' + function + '\n')
PY

for test_mode in desktop android; do
    test_mode_flags=()
    test_cases=(keyboard joysticks capacity input_keyboard input_controller
        input_snapshot_collect input_snapshot_apply input_snapshot_owner input_snapshot_nested
        input_snapshot_later_player
        input_frame_independent input_frame_replay input_frame_routing input_frame_pending
        input_frame_loading input_frame_shortcuts input_frame_registration input_frame_validation
        input_observation_keyboard input_observation_controller input_observation_focus
        input_observation_loading input_observation_nested input_observation_validation
        native_edge_taps native_edge_consumed native_edge_mixed_cancel native_edge_reset
        native_edge_shortcut native_edge_validation native_edge_legacy native_edge_preview
        native_edge_lifecycle native_edge_focus
        input_tick_aggregate input_tick_nested input_tick_fences input_tick_processing
        input_tick_nested_policy
        input_tick_context input_tick_focus input_tick_supplied input_tick_controller input_tick_shortcut
        input_recording_roundtrip input_recording_fences input_recording_modes input_recording_lifecycle
        input_recording_ownership input_recording_teardown
        input_session_lifecycle input_session_abort input_session_roundtrip input_session_recovery input_session_teardown
        input_checkpoint_roundtrip input_checkpoint_guards input_checkpoint_attachments input_checkpoint_allocations
        input_cancellation input_mouse pointer)
    if [[ $test_mode == android ]]; then
        test_mode_flags=(-DANDROID=1 -Iengine/android/app/jni/openbor)
        test_cases+=(input_observation_touch native_edge_touch input_tick_touch touch layout)
    fi
    "$test_compiler" "${test_flags[@]}" "${test_mode_flags[@]}" \
        tests/test_controls_backend.c engine/sdl/joysticks.c engine/source/player_input.c \
        engine/source/input_timeline.c engine/source/input_recording.c \
        engine/source/input_recording_file.c engine/source/input_recording_session.c \
        "${test_sdl_libs[@]}" \
        "${test_link_flags[@]}" -o "$test_build_dir/test_controls_$test_mode"
    for test_case in "${test_cases[@]}"; do
        test_log="$test_build_dir/${test_mode}_${test_case}.log"
        if "$test_build_dir/test_controls_$test_mode" "$test_case" > "$test_log" 2>&1; then
            tail -n 1 "$test_log"
        else
            test_status=$?
            cat "$test_log"
            exit "$test_status"
        fi
    done
done
