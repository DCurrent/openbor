#!/usr/bin/env bash
# Damon V. Caskey
# 2026-11-30
# Test native edge retention and authoritative consumption without SDL.
set -euo pipefail
test_root=$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)
cd "$test_root"
test_build_dir=${OPENBOR_TEST_BUILD_DIR:-$(mktemp -d "${TMPDIR:-/tmp}/openbor-native-input.XXXXXX")}
mkdir -p "$test_build_dir"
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
"$test_compiler" "${test_flags[@]}" tests/test_native_input_pending.c \
    "${test_links[@]}" -o "$test_build_dir/test_native_input_pending"
"$test_build_dir/test_native_input_pending"
