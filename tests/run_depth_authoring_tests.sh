#!/usr/bin/env bash
# Damon V. Caskey - 2026-11-28
# 2026-11-29 - Decode native PNG alpha through actual frame/cache/script loaders.
# Compile production creator APIs without starting the game or opening GL.
set -euo pipefail
test_root=$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)
cd "$test_root"
test_build_dir=${OPENBOR_TEST_BUILD_DIR:-$(mktemp -d "${TMPDIR:-/tmp}/openbor-depth-authoring.XXXXXX")}
mkdir -p "$test_build_dir"
test_compiler=${CC:-cc}
test_flags=(-std=gnu99 -O1 -D_DEFAULT_SOURCE -DPP_TEST -DSDL=1 -DLINUX=1
    -ffunction-sections -fdata-sections -Iengine -Iengine/sdl -Iengine/source
    -Iengine/source/gamelib -Iengine/source/gfxlib -Iengine/source/openborscript
    -Iengine/source/pnglib -Iengine/source/preprocessorlib -Iengine/source/ramlib
    -Iengine/source/randlib -Iengine/source/scriptlib -Iengine/source/webmlib
    -I"$test_build_dir" -UNDEBUG)
if [[ -n ${OPENBOR_TEST_CFLAGS:-} ]]; then
    read -r -a test_extra_flags <<< "$OPENBOR_TEST_CFLAGS"
    test_flags+=("${test_extra_flags[@]}")
fi
if [[ -n ${OPENBOR_TEST_SDL_CFLAGS:-} ]]; then
    read -r -a test_sdl_flags <<< "$OPENBOR_TEST_SDL_CFLAGS"
elif command -v sdl2-config >/dev/null 2>&1; then
    read -r -a test_sdl_flags <<< "$(sdl2-config --cflags)"
else
    read -r -a test_sdl_flags <<< "$(pkg-config --cflags sdl2)"
fi
if [[ -n ${OPENBOR_TEST_PNG_CFLAGS:-} && -n ${OPENBOR_TEST_PNG_LIBS:-} ]]; then
    read -r -a test_png_flags <<< "$OPENBOR_TEST_PNG_CFLAGS"
    read -r -a test_png_libs <<< "$OPENBOR_TEST_PNG_LIBS"
else
    read -r -a test_png_flags <<< "$(pkg-config --cflags libpng)"
    read -r -a test_png_libs <<< "$(pkg-config --libs libpng)"
fi
test_flags+=("${test_sdl_flags[@]}" "${test_png_flags[@]}")
# Damon V. Caskey, 2026-11-29: loadimg.c calls zlib directly. Declare that
# dependency here because libpng's pkg-config flags can omit transitive libraries.
test_link_flags=(-lm -lz)
if [[ -n ${OPENBOR_TEST_LDFLAGS:-} ]]; then
    read -r -a test_extra_link <<< "$OPENBOR_TEST_LDFLAGS"
    test_link_flags+=("${test_extra_link[@]}")
fi
if [[ ! -f engine/version.h ]]; then
    mkdir -p "$test_build_dir/include"
    cat > "$test_build_dir/include/version.h" <<'VERSION_HEADER'
#define VERSION_NAME "OpenBOR"
#define VERSION_MAJOR "4"
#define VERSION_MINOR "0"
#define VERSION_BUILD "0"
#define VERSION_BUILD_INT 0
#define VERSION_COMMIT "depth-authoring-test"
#define VERSION "depth-authoring-test"
VERSION_HEADER
    test_flags+=("-I$test_build_dir/include")
fi

# Extract complete function bodies, not copies, using the established native
# hook fixture approach. Frame parsing uses the actual command tokenizer.
python3 - "$test_build_dir/depth_authoring_loader.inc" <<'PY'
import pathlib, re, sys
source = pathlib.Path('engine/openbor.c').read_text()
start = source.index('typedef struct s_command_token\n')
end = source.index('static void clear_saved_allowselect_arguments', start)
parts = [f'#line {source.count(chr(10), 0, start) + 1} "engine/openbor.c"\n' + source[start:end]]
tokens = re.compile(r'"(?:\\.|[^"\\])*"|\'(?:\\.|[^\'\\])*\'|/\*[\s\S]*?\*/|//[^\n]*|[{}]')
names = ('ParseArgs', 'loadsprite_with_companions', 'loadsprite2', 'load_layer', 'loadsprite_node',
         'prepare_sprite_map', 'sprite_companion_path_equal', 'sprite_cache_path_copy', 'loadsprite_cached',
         'loadframe_sprite', 'loadframe_command', 'loadframe_palette', 'cachesprite', 'freesprites')
for name in names:
    matches = list(re.finditer(r'(?m)^(?:static )?(?:s_sprite\s*\*|char\s*\*|int|void|size_t)\s*' +
                              name + r'\([^;{}]*\)\s*\{', source))
    if len(matches) != 1:
        raise SystemExit(f'Expected one production definition of {name}')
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
        raise SystemExit(f'Unterminated production definition of {name}')
frame_start = source.index('            case CMD_MODEL_FRAME:')
frame_end = source.index('            case CMD_MODEL_ALPHAMASK:', frame_start)
assert 'loadframe_command(buf + pos' in source[frame_start:frame_end]
assert 'loadframe_palette(' in source[frame_start:frame_end]
assert 'drawmethod_depth_range_parse(&drawmethod' in source
index = pathlib.Path('engine/source/openborscript/index.c').read_text()
for name in ('begin_draw_depth', 'set_draw_depth', 'end_draw_depth'):
    assert index.count('(void *)openbor_' + name) == 2
    assert index.count('"' + name + '"') == 2
pathlib.Path(sys.argv[1]).write_text('\n'.join(parts))
PY

"$test_compiler" "${test_flags[@]}" tests/test_depth_authoring.c \
    engine/openborscript.c engine/source/openborscript/varlist_checkpoint.c \
    engine/source/gamelib/bitmap.c engine/source/gamelib/loadimg.c \
    engine/source/gamelib/sprite.c engine/source/gamelib/screen.c engine/source/gamelib/font.c \
    engine/source/gamelib/depthmap.c engine/source/gamelib/entity_pool.c engine/source/openborscript/varlist_registry.c engine/source/scriptlib/ScriptVariant.c \
    engine/source/scriptlib/NumericText.c engine/source/scriptlib/ScriptDecimal.c engine/source/scriptlib/NativeFloat.c engine/source/scriptlib/ScriptVariantInteger.c engine/source/scriptlib/List.c \
    engine/source/utils.c -Wl,--gc-sections -Wl,--wrap=checkAlloc \
    -Wl,--wrap=allocbitmap -Wl,--wrap=freebitmap \
    -Wl,--wrap=loadbitmap -Wl,--wrap=loadspritebitmap \
    -Wl,--wrap=loadscreen -Wl,--wrap=loadimagepalette \
    "${test_png_libs[@]}" "${test_link_flags[@]}" \
    -o "$test_build_dir/test_depth_authoring"
test_log="$test_build_dir/test_depth_authoring.log"
# UBSan's default recovery must not turn a diagnostic into a passing assertion
# summary. Callers may still supply their own explicit runtime options.
export UBSAN_OPTIONS=${UBSAN_OPTIONS:-halt_on_error=1}
if "$test_build_dir/test_depth_authoring" "$test_build_dir" > "$test_log" 2>&1; then
    tail -n 1 "$test_log"
else
    test_status=$?
    cat "$test_log"
    exit "$test_status"
fi
