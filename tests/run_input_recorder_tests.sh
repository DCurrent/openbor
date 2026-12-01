#!/usr/bin/env bash
# Damon V. Caskey
# 2026-11-30
# Compile the production recorder module independently of SDL and rendering.
set -euo pipefail
test_root=$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)
cd "$test_root"
test_build_dir=${OPENBOR_TEST_BUILD_DIR:-$(mktemp -d "${TMPDIR:-/tmp}/openbor-input-recorder.XXXXXX")}
mkdir -p "$test_build_dir/files"
test_compiler=${CC:-cc}
test_flags=(-std=c99 -O1 -g -Wall -Wextra -Werror -pedantic
    -Iengine/source -I"$test_build_dir" -UNDEBUG)
test_links=()
if [[ -n ${OPENBOR_TEST_CFLAGS:-} ]]; then
    read -r -a test_extra_flags <<< "$OPENBOR_TEST_CFLAGS"
    test_flags+=("${test_extra_flags[@]}")
fi
if [[ -n ${OPENBOR_TEST_LDFLAGS:-} ]]; then
    read -r -a test_extra_links <<< "$OPENBOR_TEST_LDFLAGS"
    test_links+=("${test_extra_links[@]}")
fi

python3 - "$test_build_dir" <<'PY'
import pathlib
import re
import sys

destination = pathlib.Path(sys.argv[1])
header = pathlib.Path('engine/openbor.h').read_text()
source = pathlib.Path('engine/openbor.c').read_text()
savedata = pathlib.Path('engine/source/savedata.h').read_text()
globals_header = pathlib.Path('engine/source/globals.h').read_text()
variant_header = pathlib.Path('engine/source/scriptlib/ScriptVariant.h').read_text()
script_source = pathlib.Path('engine/openborscript.c').read_text()

def one(pattern, text, name):
    matches = list(re.finditer(pattern, text, re.MULTILINE | re.DOTALL))
    if len(matches) != 1:
        raise SystemExit(f'Expected one production definition of {name}, found {len(matches)}')
    return matches[0]

parts = []
for name, text in [('MAX_PLAYERS', savedata), ('MAX_ARG_LEN', header), ('MAX_BUFFER_LEN', globals_header)]:
    parts.append(one(r'^#define[^\S\n]+' + name + r'[^\S\n]+[^\n]+', text, name).group())
parts.append(one(r'^typedef[^\S\n]+uint64_t[^\S\n]+key_mask_t;', header, 'key_mask_t').group())
parts.append(one(r'^typedef enum VariantType\s*\{[^{}]*\}\s*VARTYPE;', variant_header, 'VARTYPE').group())
(destination / 'input_recorder_types.inc').write_text('\n'.join(parts) + '\n')

# Storage/session code is compiled below. Extract only the engine's small
# bridge, preserving its real mask/clock/RNG effects with fixture globals.
begin = '/* LEGACY_INPUT_RECORDER_ADAPTER_BEGIN */'
end = '/* LEGACY_INPUT_RECORDER_ADAPTER_END */'
if source.count(begin) != 1 or source.count(end) != 1:
    raise SystemExit('Expected the legacy recorder adapter markers in engine/openbor.c')
start = source.index(begin) + len(begin)
finish = source.index(end, start)
line = source.count('\n', 0, start) + 1
(destination / 'input_recorder_adapter.inc').write_text(
    f'#line {line} "engine/openbor.c"\n' + source[start:finish] + '\n')

# Extract the exact wrapper, preserving comments/strings while counting braces.
match = one(r'^HRESULT openbor_recordinputs\([^;{}]*\)\s*\{', script_source, 'openbor_recordinputs')
tokens = re.compile(r'"(?:\\.|[^"\\])*"|\'(?:\\.|[^\'\\])*\'|/\*[\s\S]*?\*/|//[^\n]*|[{}]')
depth = 0
for token in tokens.finditer(script_source, match.end() - 1):
    if token.group() == '{':
        depth += 1
    elif token.group() == '}':
        depth -= 1
        if depth == 0:
            line = script_source.count('\n', 0, match.start()) + 1
            (destination / 'input_recorder_script.inc').write_text(
                f'#line {line} "engine/openborscript.c"\n' + script_source[match.start():token.end()] + '\n')
            break
else:
    raise SystemExit('Unterminated production definition of openbor_recordinputs')
PY

# Redirect only this separately compiled production translation unit's I/O.
# Fixture reads/writes keep using real stdio, while recorder failures and
# exactly-once close ownership remain observable without platform headers.
"$test_compiler" "${test_flags[@]}" \
    -Dfopen=fixture_fopen -Dfclose=fixture_fclose -Dfflush=fixture_fflush \
    -Dsrand=fixture_srand -c engine/source/legacy_input_recorder.c \
    -o "$test_build_dir/legacy_input_recorder.o"
"$test_compiler" "${test_flags[@]}" tests/test_input_recorder.c \
    "$test_build_dir/legacy_input_recorder.o" \
    "${test_links[@]}" -o "$test_build_dir/test_input_recorder"

test_log="$test_build_dir/test_input_recorder.log"
if "$test_build_dir/test_input_recorder" "$test_build_dir/files" > "$test_log" 2>&1; then
    tail -n 1 "$test_log"
else
    test_status=$?
    cat "$test_log"
    exit "$test_status"
fi
