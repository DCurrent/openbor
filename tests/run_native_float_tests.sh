#!/usr/bin/env bash
# Damon V. Caskey
# 2026-12-03
# Check native float storage independently from host floating-point casts.
set -euo pipefail
test_root=$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)
cd "$test_root"
test_build_dir=${OPENBOR_TEST_BUILD_DIR:-$(mktemp -d "${TMPDIR:-/tmp}/openbor-native-float.XXXXXX")}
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
"$test_compiler" "${test_flags[@]}" tests/test_native_float.c \
    engine/source/scriptlib/NativeFloat.c "${test_links[@]}" \
    -o "$test_build_dir/test_native_float"
"$test_build_dir/test_native_float"

"$test_compiler" "${test_flags[@]}" tests/test_real_conversion.c \
    engine/source/scriptlib/NativeFloat.c "${test_links[@]}" \
    -o "$test_build_dir/test_real_conversion"
"$test_build_dir/test_real_conversion"
