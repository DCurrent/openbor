#!/usr/bin/env bash
# Damon V. Caskey - 2026-12-03
# Exercise deferred projection requests and pointer geometry without a driver.
set -euo pipefail
test_root=$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)
cd "$test_root"
test_build_dir=${OPENBOR_TEST_BUILD_DIR:-$(mktemp -d "${TMPDIR:-/tmp}/openbor-video-projection.XXXXXX")}
mkdir -p "$test_build_dir"
test_compiler=${CC:-cc}
test_flags=(-std=c99 -O2 -g -Wall -Wextra -Werror -D_DEFAULT_SOURCE -DSDL=1 -UNDEBUG
    -Iengine/sdl -Iengine/source -Iengine/source/gamelib -Iengine/source/gfxlib
    -Iengine/source/webmlib)
if [[ -n ${OPENBOR_TEST_SDL_CFLAGS:-} ]]; then
    read -r -a test_sdl_flags <<< "$OPENBOR_TEST_SDL_CFLAGS"
    test_flags+=("${test_sdl_flags[@]}")
else
    test_flags+=(-Iengine/android/app/jni/openbor/include/sdl)
fi
if [[ -n ${OPENBOR_TEST_CFLAGS:-} ]]; then
    read -r -a test_extra_flags <<< "$OPENBOR_TEST_CFLAGS"
    test_flags+=("${test_extra_flags[@]}")
fi
for test_platform in desktop android; do
    test_platform_flags=()
    if [[ $test_platform == android ]]; then test_platform_flags+=(-DANDROID=1); fi
    "$test_compiler" "${test_flags[@]}" "${test_platform_flags[@]}" \
        tests/test_video_projection.c engine/source/video_projection.c -lm \
        -o "$test_build_dir/test_video_projection_$test_platform"
    "$test_build_dir/test_video_projection_$test_platform"
done

# Extract the production window/refresh entry points, following the existing
# video-settings fixture. Only SDL's host calls are replaced by test doubles.
python3 - "$test_build_dir/video_projection_window.inc" <<'PY'
from pathlib import Path
import re
import sys
source = Path('engine/sdl/video.c').read_text()
tokens = re.compile(r'"(?:\\.|[^"\\])*"|\'(?:\\.|[^\'\\])*\'|/\*[\s\S]*?\*/|//[^\n]*|[{}]')
parts = []
for name in ('SetVideoMode', 'video_current_refresh_rate'):
    match = re.search(r'(?m)^int ' + name + r'\([^;{}]*\)\s*\{', source)
    if not match:
        raise RuntimeError('Missing production function ' + name)
    depth = 0
    for token in tokens.finditer(source, match.end() - 1):
        if token.group() == '{': depth += 1
        if token.group() == '}': depth -= 1
        if depth == 0:
            parts.append(source[match.start():token.end()])
            break
    else:
        raise RuntimeError('Unterminated production function ' + name)
Path(sys.argv[1]).write_text('\n\n'.join(parts) + '\n')
PY
"$test_compiler" "${test_flags[@]}" "-I$test_build_dir" \
    tests/test_video_projection_window.c engine/source/video_projection.c -lm \
    -o "$test_build_dir/test_video_projection_window"
"$test_build_dir/test_video_projection_window"
