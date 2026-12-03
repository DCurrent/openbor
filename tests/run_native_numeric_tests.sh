#!/usr/bin/env bash
# Damon V. Caskey - 2026-12-03
# Exercise real native arithmetic, hostile caller state and setup/exit failures.
set -euo pipefail
test_root=$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)
cd "$test_root"
test_build_dir=${OPENBOR_TEST_BUILD_DIR:-$(mktemp -d "${TMPDIR:-/tmp}/openbor-native-numeric.XXXXXX")}
mkdir -p "$test_build_dir"
test_compiler=${CC:-cc}
test_flags=(-std=c99 -O3 -g -Wall -Wextra -Werror -pedantic -Iengine/source)
test_links=(-lm)
if [[ -n ${OPENBOR_TEST_CFLAGS:-} ]]; then
    read -r -a test_extra_flags <<< "$OPENBOR_TEST_CFLAGS"
    test_flags+=("${test_extra_flags[@]}")
fi
if [[ -n ${OPENBOR_TEST_LDFLAGS:-} ]]; then
    read -r -a test_extra_links <<< "$OPENBOR_TEST_LDFLAGS"
    test_links+=("${test_extra_links[@]}")
fi
# These are requirements, so caller optimization flags cannot weaken them.
test_flags+=(-fno-fast-math -ffp-contract=off -frounding-math -ftrapping-math)

"$test_compiler" "${test_flags[@]}" tests/test_native_numeric.c \
    engine/source/native_numeric.c "${test_links[@]}" \
    -o "$test_build_dir/test_native_numeric"
"$test_build_dir/test_native_numeric"

# Rename libc calls only in the production object. The independent fixture
# still calls the actual library and can inject failures after real changes.
"$test_compiler" "${test_flags[@]}" \
    -Dfegetenv=native_numeric_test_fegetenv \
    -Dfeholdexcept=native_numeric_test_feholdexcept \
    -Dfesetround=native_numeric_test_fesetround \
    -Dfetestexcept=native_numeric_test_fetestexcept \
    -Dfesetenv=native_numeric_test_fesetenv \
    -c engine/source/native_numeric.c -o "$test_build_dir/native_numeric_failures.o"
"$test_compiler" "${test_flags[@]}" -DNATIVE_NUMERIC_TEST_FAILURES \
    tests/test_native_numeric.c "$test_build_dir/native_numeric_failures.o" \
    "${test_links[@]}" -o "$test_build_dir/test_native_numeric_failures"
"$test_build_dir/test_native_numeric_failures"
