#!/usr/bin/env bash
# Exercise bank/mesh-owned occupancy and event lifetimes without the engine VM.
set -euo pipefail
test_root=$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)
cd "$test_root"
test_build_dir=${OPENBOR_TEST_BUILD_DIR:-$(mktemp -d "${TMPDIR:-/tmp}/openbor-meshmap-events.XXXXXX")}
mkdir -p "$test_build_dir"
test_compiler=${CC:-cc}
test_flags=(-std=gnu99 -O2 -Wall -Wextra -Werror -Iengine/source/gamelib -UNDEBUG)
if [[ -n ${OPENBOR_TEST_CFLAGS:-} ]]; then
    read -r -a test_extra_flags <<< "$OPENBOR_TEST_CFLAGS"
    test_flags+=("${test_extra_flags[@]}")
fi
"$test_compiler" "${test_flags[@]}" tests/test_meshmap_events.c \
    engine/source/gamelib/meshmap.c engine/source/gamelib/meshmap_events.c \
    -lm -o "$test_build_dir/test_meshmap_events"
"$test_build_dir/test_meshmap_events"
