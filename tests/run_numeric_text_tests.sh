#!/usr/bin/env bash
# Damon V. Caskey
# 2026-12-03
# Run integer-only parsing, canonical formatting, and fixed binary64 answers on every host.
set -euo pipefail
test_root=$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)
cd "$test_root"
test_build_dir=${OPENBOR_TEST_BUILD_DIR:-$(mktemp -d "${TMPDIR:-/tmp}/openbor-numeric-text.XXXXXX")}
mkdir -p "$test_build_dir"
test_compiler=${CC:-cc}
test_flags=(-std=c99 -O3 -g -Wall -Wextra -Werror -Iengine/source/scriptlib)
test_links=(-lm)
if [[ -n ${OPENBOR_TEST_CFLAGS:-} ]]; then
    read -r -a test_extra_flags <<< "$OPENBOR_TEST_CFLAGS"
    test_flags+=("${test_extra_flags[@]}")
fi
if [[ -n ${OPENBOR_TEST_LDFLAGS:-} ]]; then
    read -r -a test_extra_links <<< "$OPENBOR_TEST_LDFLAGS"
    test_links+=("${test_extra_links[@]}")
fi
"$test_compiler" "${test_flags[@]}" tests/test_numeric_text.c \
    engine/source/scriptlib/NumericText.c "${test_links[@]}" \
    -o "$test_build_dir/test_numeric_text"
"$test_build_dir/test_numeric_text"
