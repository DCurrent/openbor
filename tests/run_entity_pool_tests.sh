#!/usr/bin/env bash
set -euo pipefail
test_root=$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)
cd "$test_root"
test_build_dir=${OPENBOR_TEST_BUILD_DIR:-$(mktemp -d "${TMPDIR:-/tmp}/openbor-entity-pool.XXXXXX")}
mkdir -p "$test_build_dir"
test_compiler=${CC:-cc}
test_flags=(-std=gnu99 -O2 -Wall -Werror -D_DEFAULT_SOURCE -DPP_TEST -DSDL=1 -DLINUX=1
    -Iengine -Iengine/sdl -Iengine/source -Iengine/source/gamelib -Iengine/source/gfxlib
    -Iengine/source/openborscript -Iengine/source/pnglib -Iengine/source/preprocessorlib
    -Iengine/source/ramlib -Iengine/source/randlib -Iengine/source/scriptlib
    -Iengine/source/webmlib -I"$test_build_dir" -UNDEBUG)
test_links=(-lm)
if [[ -n ${OPENBOR_TEST_CFLAGS:-} ]]; then
    read -r -a test_extra_flags <<< "$OPENBOR_TEST_CFLAGS"
    test_flags+=("${test_extra_flags[@]}")
fi
if [[ -n ${OPENBOR_TEST_LDFLAGS:-} ]]; then
    read -r -a test_extra_links <<< "$OPENBOR_TEST_LDFLAGS"
    test_links+=("${test_extra_links[@]}")
fi
if [[ -n ${OPENBOR_TEST_SDL_CFLAGS:-} ]]; then
    read -r -a test_sdl_flags <<< "$OPENBOR_TEST_SDL_CFLAGS"
else
    read -r -a test_sdl_flags <<< "$(pkg-config --cflags sdl2)"
fi
test_flags+=("${test_sdl_flags[@]}")
if [[ ! -f engine/version.h ]]; then
    mkdir -p "$test_build_dir/include"
    cat > "$test_build_dir/include/version.h" <<'VERSION_HEADER'
#define VERSION_NAME "OpenBOR"
#define VERSION_MAJOR "4"
#define VERSION_MINOR "0"
#define VERSION_BUILD "0"
#define VERSION_BUILD_INT 0
#define VERSION_COMMIT "entity-pool-test"
#define VERSION "entity-pool-test"
VERSION_HEADER
    test_flags+=("-I$test_build_dir/include")
fi

python3 - "$test_build_dir/entity_pool_native_hooks.inc" <<'PY'
import pathlib, re, sys
source = pathlib.Path('engine/openbor.c').read_text()
tokens = re.compile(r'"(?:\\.|[^"\\])*"|\'(?:\\.|[^\'\\])*\'|/\*[\s\S]*?\*/|//[^\n]*|[{}]')
parts = [re.search(r'(?m)^#define scripts_membercount .+$', source).group()]
for name in ('alloc_all_scripts', 'free_all_scripts', 'setDrawMethod',
             'recursive_effect_free_collection', 'initialize_item_carry',
             'free_ents', 'alloc_ents', 'entity_unique_id_next', 'entity_attack_id_allocate',
             'spawn', 'arrange_ents', 'kill_entity', 'kill_all'):
    matches = list(re.finditer(r'(?m)^(?:static )?(?:uint64_t|entity\s*\*|int|void)\s*' + re.escape(name) + r'\([^;{}]*\)\s*\{', source))
    if len(matches) != 1:
        raise SystemExit(f'Expected one production definition of {name}, found {len(matches)}')
    match = matches[0]
    depth = 0
    for token in tokens.finditer(source, match.end() - 1):
        if token.group() == '{': depth += 1
        elif token.group() == '}':
            depth -= 1
            if depth == 0:
                line = source.count('\n', 0, match.start()) + 1
                parts.append(f'#line {line} "engine/openbor.c"\n' + source[match.start():token.end()] + '\n')
                break
    else:
        raise SystemExit(f'Unterminated definition of {name}')
pathlib.Path(sys.argv[1]).write_text('\n'.join(parts))
PY

"$test_compiler" "${test_flags[@]}" tests/test_entity_pool.c \
    "${test_links[@]}" -o "$test_build_dir/test_entity_pool"
test_cases=(references lifecycle epochs epoch_exhaustion resource_epochs attack_identity unique_exhaustion lifetime_exhaustion)
if [[ $# -gt 0 ]]; then test_cases=("$@"); fi
for test_case in "${test_cases[@]}"; do
    "$test_build_dir/test_entity_pool" "$test_case"
done
