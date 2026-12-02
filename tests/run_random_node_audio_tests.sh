#!/usr/bin/env bash
# Damon V. Caskey
# 2026-12-02
# Exercise real frame-sound selection and mixer admission without an audio device.
set -euo pipefail
test_root=$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)
cd "$test_root"
test_build_dir=${OPENBOR_TEST_BUILD_DIR:-$(mktemp -d "${TMPDIR:-/tmp}/openbor-random-node-audio.XXXXXX")}
mkdir -p "$test_build_dir"
test_compiler=${CC:-cc}
test_flags=(-std=gnu99 -O1 -g -Wall -Wextra -Werror -D_DEFAULT_SOURCE -DPP_TEST -DSDL=1 -DLINUX=1
    -ffunction-sections -fdata-sections
    -Iengine -Iengine/sdl -Iengine/source -Iengine/source/gamelib -Iengine/source/gfxlib
    -Iengine/source/openborscript -Iengine/source/pnglib -Iengine/source/preprocessorlib
    -Iengine/source/ramlib -Iengine/source/randlib -Iengine/source/scriptlib
    -Iengine/source/webmlib -I"$test_build_dir" -UNDEBUG)
test_links=(-Wl,--gc-sections)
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
#define VERSION_COMMIT "random-node-audio-test"
#define VERSION "random-node-audio-test"
VERSION_HEADER
    test_flags+=("-I$test_build_dir/include")
fi

python3 - "$test_build_dir/random_node_audio.inc" <<'PY'
import pathlib, re, sys
tokens = re.compile(r'"(?:\\.|[^"\\])*"|\'(?:\\.|[^\'\\])*\'|/\*[\s\S]*?\*/|//[^\n]*|[{}]')
parts = []
sources = {
    'engine/source/gamelib/soundmix.c': (
        'sound_channel_prepare_mix', 'sound_sample_period_calculate',
        'sound_channel_record_clear', 'sound_find_lowest_priority_channel',
        'sound_play_delay_frames_calculate', 'sound_play_sample_internal',
        'sound_play_sample', 'sound_play_sample_with_options',
        'sound_play_sample_offset', 'sound_loop_sample', 'sound_loop_sample_offset',
        'sound_query_channel', 'sound_id', 'sound_is_active', 'sound_stop_sample',
        'sound_pause_single_sample', 'sound_group_get_bank_match_mask',
        'sound_group_stop', 'sound_group_pause', 'sound_group_set_position',
        'sound_reconfigure_streamed_channel', 'sound_set_channel_position'),
    'engine/openbor.c': (
        'frame_sound_get_lowest_active_index', 'frame_sound_select_random_status',
        'frame_sound_execute_actions', 'frame_sound_execute_collection')
}
for filename, names in sources.items():
    source = pathlib.Path(filename).read_text()
    if filename.endswith('soundmix.c'):
        constant = re.search(r'(?m)^#define[ \t]+MAX_SAMPLE_VOLUME[^\n]*', source)
        if not constant:
            raise SystemExit('Missing production sample volume limit')
        parts.append(constant.group())
    for name in names:
        matches = list(re.finditer(
            r'(?m)^(?:static )?[A-Za-z_][A-Za-z_0-9 \t*]*\b' + re.escape(name)
            + r'\([^;{}]*\)\s*\{', source))
        if len(matches) != 1:
            raise SystemExit(f'Expected one production definition of {name}')
        match = matches[0]
        depth = 0
        for token in tokens.finditer(source, match.end() - 1):
            if token.group() == '{':
                depth += 1
            elif token.group() == '}':
                depth -= 1
                if depth == 0:
                    line = source.count('\n', 0, match.start()) + 1
                    parts.append(f'#line {line} "{filename}"\n'
                        + source[match.start():token.end()] + '\n')
                    break
        else:
            raise SystemExit(f'Unterminated production definition of {name}')
pathlib.Path(sys.argv[1]).write_text('\n'.join(parts))
PY

# Inject failure only at the real channel bank allocator. RNG and stream code
# retain their ordinary allocators, and no production test hooks are needed.
"$test_compiler" "${test_flags[@]}" -Dcalloc=fixture_channel_calloc \
    -c engine/source/gamelib/sound_channel.c -o "$test_build_dir/sound_channel.o"
"$test_compiler" "${test_flags[@]}" tests/test_random_node_audio.c \
    engine/source/randlib/rand32.c engine/source/gamelib/sound_stream.c \
    "$test_build_dir/sound_channel.o" "${test_links[@]}" \
    -o "$test_build_dir/test_random_node_audio"
"$test_build_dir/test_random_node_audio"
