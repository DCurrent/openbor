#!/usr/bin/env bash
# Damon V. Caskey
# 2026-12-03
# Run the same integer-oracle binary64 and binary32 answers on each desktop release host.
set -euo pipefail
test_root=$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)
cd "$test_root"
test_build_dir=${OPENBOR_TEST_BUILD_DIR:-$(mktemp -d "${TMPDIR:-/tmp}/openbor-script-decimal.XXXXXX")}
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
"$test_compiler" "${test_flags[@]}" tests/test_script_decimal.c \
    engine/source/scriptlib/ScriptDecimal.c "${test_links[@]}" \
    -o "$test_build_dir/test_script_decimal"
"$test_build_dir/test_script_decimal"

# Keep the float foundation on the same portable conformance gate.
"$test_compiler" "${test_flags[@]}" tests/test_script_float.c \
    engine/source/scriptlib/ScriptFloat.c engine/source/scriptlib/NumericText.c "${test_links[@]}" \
    -o "$test_build_dir/test_script_float"
"$test_build_dir/test_script_float"

# Creator diagnostic state, parsing, and logging use the same portable gate.
"$test_compiler" "${test_flags[@]}" tests/test_script_profiler.c \
    engine/source/scriptlib/NumericText.c "${test_links[@]}" \
    -o "$test_build_dir/test_script_profiler"
"$test_build_dir/test_script_profiler"
