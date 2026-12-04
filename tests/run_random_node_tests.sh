#!/usr/bin/env bash
# Damon V. Caskey
# 2026-12-02
# Compile the production RNG core without SDL, the engine or script runtime.
set -euo pipefail
test_root=$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)
cd "$test_root"
test_build_dir=${OPENBOR_TEST_BUILD_DIR:-$(mktemp -d "${TMPDIR:-/tmp}/openbor-random-nodes.XXXXXX")}
mkdir -p "$test_build_dir"
test_compiler=${CC:-cc}
test_flags=(-std=gnu99 -O1 -g -Wall -Wextra -Werror
    -Iengine/source/randlib -Iengine/source/gamelib -UNDEBUG)
test_links=()
if [[ -n ${OPENBOR_TEST_CFLAGS:-} ]]; then
    read -r -a test_extra_flags <<< "$OPENBOR_TEST_CFLAGS"
    test_flags+=("${test_extra_flags[@]}")
fi
# Native fractional samples use the same binary64 operation order as the engine.
test_flags+=(-fno-fast-math -ffp-contract=off -frounding-math -ftrapping-math)
if [[ -n ${OPENBOR_TEST_LDFLAGS:-} ]]; then
    read -r -a test_extra_links <<< "$OPENBOR_TEST_LDFLAGS"
    test_links+=("${test_extra_links[@]}")
fi
"$test_compiler" "${test_flags[@]}" tests/test_random_nodes.c \
    "${test_links[@]}" -o "$test_build_dir/test_random_nodes"
"$test_build_dir/test_random_nodes"
