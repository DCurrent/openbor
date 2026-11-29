/*
 * Exercise the level loader's real command lookup and complete-line argument
 * reader before the production mesh authoring parser. Direct argument-array
 * tests cannot detect the legacy loader dropping values at its text/count caps.
 */
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "scriptcommon.h"
#include "commands.h"
#include "../engine/source/gamelib/meshmap_image.h"
#include "meshmap_event_authoring_fixture.h"

#undef malloc
#undef calloc
#undef realloc

s_level *level;
char packfile[MAX_FILENAME_LEN] = "";

void *__wrap_checkAlloc(void *pointer, size_t size, const char *function,
                        const char *file, int line)
{
    (void)size; (void)function; (void)file; (void)line;
    assert(pointer);
    return pointer;
}

void borShutdown(int status, const char *message, ...)
{
    va_list arguments;
    (void)status;
    va_start(arguments, message);
    vfprintf(stderr, message, arguments);
    va_end(arguments);
    abort();
}

/* These declarations only change properties and active children. Loading images is
 * covered by the image and script suites, and must not occur in this fixture. */
int meshmap_image_replace_geometry(s_meshmap *map, const char *filename,
                                   const char *archive, char *error, size_t capacity)
{
    (void)map; (void)filename; (void)archive; (void)error; (void)capacity;
    assert(!"unexpected geometry load");
    return 0;
}

int meshmap_image_replace_artwork(s_meshmap *map, const char *filename,
                                  const char *archive, char *error, size_t capacity)
{
    (void)map; (void)filename; (void)archive; (void)error; (void)capacity;
    assert(!"unexpected artwork load");
    return 0;
}

int meshmap_image_apply_geometry(s_meshmap_store *store, uint32_t id,
                                 const s_meshmap_config *config,
                                 const char *geometry_filename,
                                 const char *archive, char *error, size_t capacity)
{
    (void)store; (void)id; (void)config; (void)geometry_filename;
    (void)archive; (void)error; (void)capacity;
    assert(!"unexpected geometry definition");
    return 0;
}

int meshmap_image_apply_texture(s_meshmap_store *store, uint32_t id,
                                const char *texture_filename,
                                const char *archive, char *error, size_t capacity)
{
    (void)store; (void)id; (void)texture_filename;
    (void)archive; (void)error; (void)capacity;
    assert(!"unexpected texture definition");
    return 0;
}

int meshmap_image_replace_depth(s_meshmap *map, const char *filename,
                                const char *archive, float adjust0, float adjust65535,
                                char *error, size_t capacity)
{
    (void)map; (void)filename; (void)archive; (void)adjust0; (void)adjust65535;
    (void)error; (void)capacity;
    assert(!"unexpected depth load");
    return 0;
}

int meshmap_image_apply_depth(s_meshmap_store *store, uint32_t id,
                              const char *filename, const char *archive,
                              float adjust0, float adjust65535,
                              char *error, size_t capacity)
{
    (void)store; (void)id; (void)filename; (void)archive; (void)adjust0; (void)adjust65535;
    (void)error; (void)capacity;
    assert(!"unexpected depth declaration");
    return 0;
}

#include "meshmap_level_loader.inc"

static int load_command(s_meshmap_authoring_context *context, List *commands,
                        char *line, char *error, size_t capacity)
{
    ArgList legacy;
    char legacy_text[MAX_ARG_LEN + 1];
    levelCommands command;

    /* Match load_level: the legacy reader identifies the command, then the
     * mesh-specific path must consume the original, untruncated source line. */
    assert(ParseArgs(&legacy, line, legacy_text));
    command = getLevelCommand(commands, legacy.args[0]);
    assert(command);
    return load_meshmap_command(context, command, line, error, capacity);
}

static void append_slot(char *line, size_t capacity, unsigned slot)
{
    size_t length = strlen(line);
    int written = snprintf(line + length, capacity - length, " %u", slot);
    assert(written > 0 && (size_t)written < capacity - length);
}

static void test_named_bank_selectors(List *commands)
{
    static const char *const names[] = {"LeVeL", "ArEa", "sEcToR", "RoOm", "mEsH"};
    static const unsigned slots[] = {2, 3, 4, 5};
    static const char *const bounded_nodes[] = {"meshmap_area", "meshmap_sector", "meshmap_room"};
    static const char *const invalid_names[] = {
        "0", "1", "2", "3", "4", "16", "none", "all", "area|mesh", "level,mesh",
        "unknown", "1.0", "-1", "MESHMAP_BANK_LEVEL"
    };
    static const char *const invalid_commands[] = {
        "meshmap_bank %s -99 -1 -1 99 1 1",
        "meshmap_mask %s none",
        "meshmap_bank_script_enter %s data/scripts/rejected.c",
        "meshmap_bank_script_exit %s data/scripts/rejected.c"
    };
    static const char *const invalid_mesh_masks[] = {
        "meshmap_mask mesh none", "meshmap_mask MeSh all", "meshmap_mask mesh slots 5"
    };
    s_level isolated = {0}, *previous_level = level;
    s_meshmap_authoring_context context = {0};
    s_meshmap_bank *banks[4];
    s_meshmap_gate *node_gates[5], gates[5];
    s_meshmap *map;
    uint32_t id;
    uint64_t revision;
    char line[512], error[512];
    unsigned depth, other, calls, invalid, command, pass;

    level = &isolated;
    strcpy(line, "meshmap_index 2 3 4 5");
    assert(load_command(&context, commands, line, error, sizeof(error)));
    assert(meshmap_pack_id(slots[0], slots[1], slots[2], slots[3], &id));
    assert(context.id == id && !isolated.meshmaps);
    isolated.meshmaps = meshmap_store_create();
    assert(isolated.meshmaps);
    map = meshmap_create(isolated.meshmaps, id);
    assert(map);
    for(depth = 0; depth < 4; ++depth)
    {
        banks[depth] = meshmap_bank_get(isolated.meshmaps, depth, id, 0);
        assert(banks[depth]);
        node_gates[depth] = &banks[depth]->gate;
    }
    node_gates[4] = &map->gate;

    /* Each case-insensitive name addresses its hierarchy owner directly.
     * Check shared bounds and handlers, plus numeric slots for actual banks. */
    for(depth = 0; depth < 5; ++depth)
    {
        snprintf(line, sizeof(line), "MeShMaP_BaNk %s -%u -1 -1 1 1 1", names[depth], depth + 10);
        assert(load_command(&context, commands, line, error, sizeof(error)));
        for(other = 0; other < 5; ++other)
            assert(node_gates[other]->bounds.min.x == (other <= depth ? -(double)(other + 10) : 0.0));
        assert(node_gates[depth]->enabled);

        if(depth < 4)
        {
            snprintf(line, sizeof(line), "meshmap_mask %s none", names[depth]);
            assert(load_command(&context, commands, line, error, sizeof(error)));
            for(other = 0; other < 4; ++other)
                assert(banks[other]->active_mask == (other == depth ? 0 : (UINT64_C(1) << slots[other])));
            snprintf(line, sizeof(line), "meshmap_mask %s slots %u", names[depth], slots[depth]);
            assert(load_command(&context, commands, line, error, sizeof(error)));
            assert(banks[depth]->active_mask == (UINT64_C(1) << slots[depth]));
        }
        assert(meshmap_is_active(isolated.meshmaps, id));

        calls = event_script_calls;
        snprintf(line, sizeof(line), "meshmap_bank_script_enter %s \"data/scripts/bank enter.c\"", names[depth]);
        assert(load_command(&context, commands, line, error, sizeof(error)));
        assert(event_script_calls == calls + 1 && event_script_depth == depth && event_script_id == id);
        assert(event_script_kind == MESHMAP_EVENT_ENTER && !strcmp(event_script_path, "data/scripts/bank enter.c"));
        snprintf(line, sizeof(line), "meshmap_bank_script_exit %s \"data/scripts/bank exit.c\"", names[depth]);
        assert(load_command(&context, commands, line, error, sizeof(error)));
        assert(event_script_calls == calls + 2 && event_script_depth == depth && event_script_id == id);
        assert(event_script_kind == MESHMAP_EVENT_EXIT && !strcmp(event_script_path, "data/scripts/bank exit.c"));
        assert(context.id == id);
    }

    /* Direct area/sector/room commands retain their node meaning and address
     * the same owners as the corresponding names in meshmap_bank. */
    for(depth = 1; depth < 4; ++depth)
    {
        snprintf(line, sizeof(line), "%s -%u -1 -1 1 1 1", bounded_nodes[depth - 1], depth + 100);
        assert(load_command(&context, commands, line, error, sizeof(error)));
        assert(banks[0]->gate.bounds.min.x == -10.0);
        for(other = 1; other < 4; ++other)
            assert(banks[other]->gate.bounds.min.x == -(double)(other + (other <= depth ? 100 : 10)));
        assert(map->gate.bounds.min.x == -14.0);
    }
    for(depth = 0; depth < 5; ++depth) memcpy(&gates[depth], node_gates[depth], sizeof(gates[depth]));
    revision = map->revision;

    /* Numeric legacy depths and combined/unknown names fail atomically with
     * an existing tree, and cannot allocate a new collection in an empty level. */
    for(pass = 0; pass < 2; ++pass)
    {
        if(pass)
        {
            meshmap_store_free(isolated.meshmaps);
            isolated.meshmaps = NULL;
        }
        for(invalid = 0; invalid < sizeof(invalid_names) / sizeof(*invalid_names); ++invalid)
            for(command = 0; command < sizeof(invalid_commands) / sizeof(*invalid_commands); ++command)
            {
                calls = event_script_calls;
                snprintf(line, sizeof(line), invalid_commands[command], invalid_names[invalid]);
                assert(!load_command(&context, commands, line, error, sizeof(error)));
                assert(error[0] && context.id == id && event_script_calls == calls);
                if(pass) assert(!isolated.meshmaps);
                else
                {
                    assert(isolated.meshmaps->map_count == 1 && isolated.meshmaps->bank_count == 4);
                    assert(meshmap_get(isolated.meshmaps, id) == map);
                    assert(map->revision == revision && !memcmp(&map->gate, &gates[4], sizeof(gates[4])));
                    for(depth = 0; depth < 4; ++depth)
                    {
                        assert(meshmap_bank_get(isolated.meshmaps, depth, id, 0) == banks[depth]);
                        assert(!memcmp(&banks[depth]->gate, &gates[depth], sizeof(gates[depth])));
                        assert(banks[depth]->present_mask == (UINT64_C(1) << slots[depth]));
                        assert(banks[depth]->active_mask == banks[depth]->present_mask);
                    }
                }
            }
        for(invalid = 0; invalid < sizeof(invalid_mesh_masks) / sizeof(*invalid_mesh_masks); ++invalid)
        {
            calls = event_script_calls;
            snprintf(line, sizeof(line), "%s", invalid_mesh_masks[invalid]);
            assert(!load_command(&context, commands, line, error, sizeof(error)));
            assert(error[0] && context.id == id && event_script_calls == calls);
            if(pass) assert(!isolated.meshmaps);
            else
            {
                assert(isolated.meshmaps->map_count == 1 && isolated.meshmaps->bank_count == 4);
                assert(meshmap_get(isolated.meshmaps, id) == map && map->revision == revision);
                for(depth = 0; depth < 4; ++depth)
                    assert(banks[depth]->active_mask == (UINT64_C(1) << slots[depth]));
            }
        }
    }

    /* Leaf bounds and leaf event declarations also work before that mesh has
     * been created. The selected address, including its mesh slot, is retained. */
    strcpy(line, "meshmap_bank mEsH -25 -2 -3 25 2 3");
    assert(load_command(&context, commands, line, error, sizeof(error)));
    map = meshmap_get(isolated.meshmaps, id);
    assert(map && isolated.meshmaps->map_count == 1 && isolated.meshmaps->bank_count == 4);
    assert(map->gate.enabled && map->gate.bounds.min.x == -25.0 && map->gate.bounds.max.z == 3.0);
    assert(!meshmap_bank_get(isolated.meshmaps, 3, id, 0)->gate.enabled);
    meshmap_store_free(isolated.meshmaps);
    isolated.meshmaps = NULL;
    strcpy(line, "meshmap_bank_script_enter MeSh data/scripts/leaf.c");
    assert(load_command(&context, commands, line, error, sizeof(error)));
    assert(meshmap_get(isolated.meshmaps, id));
    assert(event_script_depth == 4 && event_script_id == id && event_script_kind == MESHMAP_EVENT_ENTER);
    meshmap_store_free(isolated.meshmaps);
    level = previous_level;
}

int main(void)
{
    s_level fixture = {0};
    s_meshmap_authoring_context context = {0}, second = {0};
    List *commands = createLevelCommandList();
    s_meshmap *map;
    char line[MAX_ARG_LEN * 4], error[512];
    uint32_t id;
    uint64_t revision;
    unsigned i;

    level = &fixture;
    assert(!getLevelCommand(commands, "meshmap"));
    assert(getLevelCommand(commands, "meshmap_geometry") == CMD_LEVEL_MESHMAP_GEOMETRY);
    assert(getLevelCommand(commands, "MeShMaP_PoSiTiOn") == CMD_LEVEL_MESHMAP_POSITION);
    assert(getLevelCommand(commands, "MeShMaP_TeXtUrE") == CMD_LEVEL_MESHMAP_TEXTURE);
    assert(getLevelCommand(commands, "MeShMaP_DePtH") == CMD_LEVEL_MESHMAP_DEPTH);
    assert(getLevelCommand(commands, "meshmap_index") == CMD_LEVEL_MESHMAP_INDEX);
    assert(getLevelCommand(commands, "meshmap_config") == CMD_LEVEL_MESHMAP_CONFIG);
    assert(getLevelCommand(commands, "MeShMaP_CoNfIg") == CMD_LEVEL_MESHMAP_CONFIG);
    assert(!getLevelCommand(commands, "meshmap_rules"));
    assert(!getLevelCommand(commands, "meshmap_flags"));
    assert(getLevelCommand(commands, "meshmap_side") == CMD_LEVEL_MESHMAP_SIDE);
    assert(getLevelCommand(commands, "meshmap_support_group") == CMD_LEVEL_MESHMAP_SUPPORT_GROUP);
    assert(getLevelCommand(commands, "meshmap_slope_limit") == CMD_LEVEL_MESHMAP_SLOPE_LIMIT);
    assert(getLevelCommand(commands, "meshmap_layer") == CMD_LEVEL_MESHMAP_LAYER);
    assert(getLevelCommand(commands, "meshmap_mask") == CMD_LEVEL_MESHMAP_MASK);

    /* The real line adapter must receive and retain the caller's selection.
     * A second context stays at zero even when the first selected max ID. */
    strcpy(line, "meshmap_index 63 63 63 63 # select without allocating terrain");
    assert(load_command(&context, commands, line, error, sizeof(error)));
    assert(context.id == MESHMAP_ID_MAX && !level->meshmaps);
    strcpy(line, "meshmap_index 63 63 64 63");
    assert(!load_command(&context, commands, line, error, sizeof(error)));
    assert(context.id == MESHMAP_ID_MAX && !level->meshmaps);
    strcpy(line, "meshmap_position 10 nan 30");
    assert(!load_command(&context, commands, line, error, sizeof(error)));
    assert(context.id == MESHMAP_ID_MAX && !level->meshmaps);
    strcpy(line, "meshmap_config draw");
    assert(load_command(&second, commands, line, error, sizeof(error)));
    map = meshmap_get(level->meshmaps, 0);
    assert(map && map->config.flags == MESHMAP_DRAW);
    strcpy(line, "meshmap_position -10.5 20 30.25");
    assert(load_command(&context, commands, line, error, sizeof(error)));
    assert(meshmap_get(level->meshmaps, MESHMAP_ID_MAX)->config.origin.x == -10.5);
    assert(meshmap_get(level->meshmaps, MESHMAP_ID_MAX)->config.origin.y == 20);
    assert(meshmap_get(level->meshmaps, MESHMAP_ID_MAX)->config.origin.z == 30.25);
    assert(map->config.origin.x == 0 && map->config.origin.y == 0 && map->config.origin.z == 0);
    strcpy(line, "meshmap_side 1");
    assert(load_command(&context, commands, line, error, sizeof(error)));
    strcpy(line, "meshmap_support_group 7");
    assert(load_command(&context, commands, line, error, sizeof(error)));
    strcpy(line, "meshmap_slope_limit 30");
    assert(load_command(&context, commands, line, error, sizeof(error)));
    strcpy(line, "meshmap_layer -5");
    assert(load_command(&context, commands, line, error, sizeof(error)));
    assert(meshmap_get(level->meshmaps, MESHMAP_ID_MAX)->config.side == MESHMAP_SIDE_POSITIVE);
    assert(context.id == MESHMAP_ID_MAX && second.id == 0);
    strcpy(line, "meshmap_index 0 0 0 0");
    assert(load_command(&context, commands, line, error, sizeof(error)));
    assert(context.id == 0 && map == meshmap_get(level->meshmaps, 0));

    for(i = 0; i < MESHMAP_BANK_SLOTS; ++i)
    {
        assert(meshmap_pack_id(i, 0, 0, 0, &id));
        assert(meshmap_bank_get(level->meshmaps, 1, id, 1));
    }
    strcpy(line, "meshmap_mask level slots");
    for(i = 0; i < MESHMAP_BANK_SLOTS; ++i) append_slot(line, sizeof(line), i);
    assert(meshmap_bank_set_mask(&level->meshmaps->root, 0));
    assert(load_command(&context, commands, line, error, sizeof(error)));
    assert(level->meshmaps->root.active_mask == UINT64_MAX);

    /* The last token is beyond the legacy count limit. It must reach validation,
     * reject the whole declaration, and preserve the previous selection. */
    assert(meshmap_bank_set_mask(&level->meshmaps->root, UINT64_C(1) << 7));
    append_slot(line, sizeof(line), MESHMAP_BANK_SLOTS);
    assert(!load_command(&context, commands, line, error, sizeof(error)));
    assert(level->meshmaps->root.active_mask == (UINT64_C(1) << 7));
    assert(strstr(error, "slots"));

    strcpy(line, "meshmap_mask level slots");
    for(i = 0; i < MAX_ARG_LEN; ++i) append_slot(line, sizeof(line), 1);
    append_slot(line, sizeof(line), 63);
    assert(strlen(line) > MAX_ARG_LEN);
    assert(load_command(&context, commands, line, error, sizeof(error)));
    assert(level->meshmaps->root.active_mask == ((UINT64_C(1) << 1) | (UINT64_C(1) << 63)));

    strcpy(line, "meshmap_config");
    for(i = 0; i < MAX_ARG_COUNT + 10; ++i) strcat(line, " collide");
    strcat(line, " walkable");
    assert(strlen(line) > MAX_ARG_LEN);
    assert(load_command(&context, commands, line, error, sizeof(error)));
    assert(map->config.flags == (MESHMAP_COLLIDE | MESHMAP_WALKABLE));
    revision = map->revision;
    strcat(line, " typo");
    assert(!load_command(&context, commands, line, error, sizeof(error)));
    assert(map->config.flags == (MESHMAP_COLLIDE | MESHMAP_WALKABLE));
    assert(map->revision == revision);

    strcpy(line, "MESHMAP_CONFIG\t'DrAw' \"WaLkAbLe\" # all is a comment\nmeshmap_config none");
    assert(load_command(&context, commands, line, error, sizeof(error)));
    assert(map->config.flags == (MESHMAP_DRAW | MESHMAP_WALKABLE));
    strcpy(line, "meshmap_side 0");
    assert(load_command(&context, commands, line, error, sizeof(error)));
    strcpy(line, "meshmap_support_group 4294967295");
    assert(load_command(&context, commands, line, error, sizeof(error)));
    strcpy(line, "meshmap_slope_limit 45");
    assert(load_command(&context, commands, line, error, sizeof(error)));
    strcpy(line, "meshmap_layer -3");
    assert(load_command(&context, commands, line, error, sizeof(error)));
    assert(map->config.side == MESHMAP_SIDE_NEGATIVE);
    assert(map->config.support_group == MESHMAP_GROUP_NONE);
    assert(map->config.slope_limit == 45 && map->config.layer == -3);
    assert(map->config.flags == (MESHMAP_DRAW | MESHMAP_WALKABLE));
    revision = map->revision;
    strcpy(line, "meshmap_side 2");
    assert(!load_command(&context, commands, line, error, sizeof(error)));
    assert(context.id == 0 && map->revision == revision);
    strcpy(line, "meshmap_support_group 4294967296");
    assert(!load_command(&context, commands, line, error, sizeof(error)));
    strcpy(line, "meshmap_slope_limit 91");
    assert(!load_command(&context, commands, line, error, sizeof(error)));
    strcpy(line, "meshmap_layer -3 4");
    assert(!load_command(&context, commands, line, error, sizeof(error)));
    strcpy(line, "meshmap_position 1 2");
    assert(!load_command(&context, commands, line, error, sizeof(error)));
    strcpy(line, "meshmap_position 1 2 3 4");
    assert(!load_command(&context, commands, line, error, sizeof(error)));
    strcpy(line, "meshmap_position 1 2 inf");
    assert(!load_command(&context, commands, line, error, sizeof(error)));
    assert(map->revision == revision);
    assert(map->config.origin.x == 0 && map->config.origin.y == 0 && map->config.origin.z == 0);
    /* Old combined geometry syntax is rejected before attempting image IO. */
    strcpy(line, "meshmap_geometry y 0 0 0 -5 5 geometry.png");
    assert(!load_command(&context, commands, line, error, sizeof(error)));

    strcpy(line, "meshmap_depth 0 nan depth.png");
    assert(!load_command(&context, commands, line, error, sizeof(error)));
    strcpy(line, "meshmap_depth 0 1e100 depth.png");
    assert(!load_command(&context, commands, line, error, sizeof(error)));
    strcpy(line, "meshmap_depth depth.png");
    assert(!load_command(&context, commands, line, error, sizeof(error)));

    strcpy(line, "meshmap_index 12 13 14 15");
    assert(load_command(&context, commands, line, error, sizeof(error)));
    strcpy(line, "meshmap_bank_script_enter room \"data/scripts/room enter.c\"");
    assert(load_command(&context, commands, line, error, sizeof(error)));
    assert(event_script_depth == 3 && event_script_id == context.id);
    assert(event_script_kind == MESHMAP_EVENT_ENTER && !strcmp(event_script_path, "data/scripts/room enter.c"));
    assert(!meshmap_get(level->meshmaps, context.id));
    strcpy(line, "meshmap_bank_script_exit level none");
    assert(load_command(&context, commands, line, error, sizeof(error)));
    assert(event_script_depth == 0 && event_script_kind == MESHMAP_EVENT_EXIT && !event_script_path[0]);
    strcpy(line, "meshmap_script_block data/scripts/block.c");
    assert(load_command(&context, commands, line, error, sizeof(error)));
    assert(event_script_depth == 4 && event_script_kind == MESHMAP_EVENT_BLOCK);
    assert(meshmap_get(level->meshmaps, context.id));
    strcpy(line, "meshmap_script_enter none");
    assert(load_command(&context, commands, line, error, sizeof(error)));
    assert(event_script_kind == MESHMAP_EVENT_ENTER && !event_script_path[0]);
    strcpy(line, "meshmap_script_exit data/scripts/exit.c");
    assert(load_command(&context, commands, line, error, sizeof(error)));
    assert(event_script_kind == MESHMAP_EVENT_EXIT);
    strcpy(line, "meshmap_bank_script_enter 4 data/scripts/room.c");
    assert(!load_command(&context, commands, line, error, sizeof(error)));
    strcpy(line, "meshmap_script_enter");
    assert(!load_command(&context, commands, line, error, sizeof(error)));

    test_named_bank_selectors(commands);
    meshmap_store_free(level->meshmaps);
    level = NULL;
    freeCommandList(commands);
    puts("meshmap level loader: named bank kinds, local selectors, underscore commands, full numeric slot lists, long declarations and atomic rejection passed");
    return 0;
}
