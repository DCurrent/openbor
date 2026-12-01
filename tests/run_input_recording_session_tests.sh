#!/usr/bin/env bash
# Damon V. Caskey
# 2026-12-01
# Exercise session ownership through real core/file modules and a source adapter.
set -euo pipefail
test_root=$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)
cd "$test_root"
test_build_dir=${OPENBOR_TEST_BUILD_DIR:-$(mktemp -d "${TMPDIR:-/tmp}/openbor-input-session.XXXXXX")}
mkdir -p "$test_build_dir/files"
test_compiler=${CC:-cc}
test_flags=(-std=c99 -O1 -g -Wall -Wextra -Werror -pedantic -Iengine/source -UNDEBUG)
test_links=()
if [[ -n ${OPENBOR_TEST_CFLAGS:-} ]]; then
    read -r -a test_extra_flags <<< "$OPENBOR_TEST_CFLAGS"
    test_flags+=("${test_extra_flags[@]}")
fi
if [[ -n ${OPENBOR_TEST_LDFLAGS:-} ]]; then
    read -r -a test_extra_links <<< "$OPENBOR_TEST_LDFLAGS"
    test_links+=("${test_extra_links[@]}")
fi
test_objects=()
for test_source in player_input input_timeline input_recording input_recording_file input_recording_session; do
    test_object="$test_build_dir/$test_source.o"
    test_io_flags=()
    if [[ $test_source == input_recording_session ]]; then
        test_io_flags=(-DINPUT_SESSION_FIXTURE_SESSION_IO -include tests/input_recording_session_io_hooks.h)
    elif [[ $test_source == input_recording_file ]]; then
        test_io_flags=(-DINPUT_SESSION_FIXTURE_CODEC_IO -include tests/input_recording_session_io_hooks.h)
    fi
    "$test_compiler" "${test_flags[@]}" \
        -Dmalloc=fixture_malloc -Dcalloc=fixture_calloc -Drealloc=fixture_realloc -Dfree=fixture_free \
        "${test_io_flags[@]}" -c "engine/source/$test_source.c" -o "$test_object"
    test_objects+=("$test_object")
done
"$test_compiler" "${test_flags[@]}" tests/test_input_recording_session.c \
    "${test_objects[@]}" "${test_links[@]}" -o "$test_build_dir/test_input_recording_session"
"$test_build_dir/test_input_recording_session" "$test_build_dir/files"
