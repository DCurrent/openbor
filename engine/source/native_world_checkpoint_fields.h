/*
 * OpenBOR - https://www.chronocrash.com
 * All rights reserved. See LICENSE in OpenBOR root for license details.
 *
 * Damon V. Caskey
 * 2026-12-03
 * Explicit native gameplay value manifests. Include after openbor.h. Keeping
 * ownership out of these lists prevents a future field addition from silently
 * publishing a borrowed allocation or overwriting the input component.
 */
#ifndef OPENBOR_NATIVE_WORLD_CHECKPOINT_FIELDS_H
#define OPENBOR_NATIVE_WORLD_CHECKPOINT_FIELDS_H

#define NATIVE_WORLD_ENGINE_GLOBAL_FIELDS(X) \
    X(uint64_t, _time) X(uint64_t, timeleft) X(uint64_t, go_time) \
    X(uint64_t, neon_time) \
    X(int, oldtime) X(int, timetoshow) X(int, is_total_timeover) \
    X(int, showtimeover) X(int, gosound) X(int, credits) X(int, groupmin) \
    X(int, groupmax) X(int, nojoin) X(int, level_completed) \
    X(int, level_completed_defeating_boss) X(int, tospeedup) \
    X(int, currentspawnplayer) X(int, cameratype) X(int, traveltime) \
    X(int, texttime) X(int, timevar) X(int, gfx_x_offset) X(int, gfx_y_offset) \
    X(int, gfx_y_offset_adj) X(int, shadowcolor) X(int, shadowalpha) \
    X(int, shadowopacity) X(int, native_world_scroll_phase) \
    X(float, advancex) X(float, advancey) X(float, scrolldx) X(float, scrolldy) \
    X(float, scrollminx) X(float, scrollmaxx) X(float, scrollminz) \
    X(float, scrollmaxz) X(float, blockade) X(float, bgtravelled) \
    X(float, vbgtravelled) X(s_axis_plane_vertical_int, light) \
    X(s_global_config, global_config)

/* The diagnostic mask is owned by ScriptVariant, not openbor.c. */
#define NATIVE_WORLD_GLOBAL_FIELDS(X) \
    NATIVE_WORLD_ENGINE_GLOBAL_FIELDS(X) \
    X(uint32_t, script_profiler_mask)

#define NATIVE_WORLD_GLOBAL_ARRAY_FIELDS(X) \
    X(bool, reached, MAX_PLAYERS) X(unsigned char, neontable, MAX_PAL_SIZE)

#define NATIVE_WORLD_PLAYER_VALUE_FIELDS(X) \
    X(name) X(colourmap) X(score) X(lives) X(credits) X(spawnhealth) \
    X(spawnmp) X(joining) X(hasplayed) X(weapnum) X(status) X(meta_tag)

#define NATIVE_WORLD_LEVEL_VALUE_FIELDS(X) \
    X(cameraxoffset) X(camerazoffset) X(scrolldir) X(width) X(rocking) \
    X(bgspeed) X(vbgspeed) X(scrollspeed) X(bgdir) X(mirror) X(bossescount) \
    X(numbosses) X(bossmusic) X(bossmusic_offset) X(settime) X(counter_speed) \
    X(notime) X(noreset) X(type) X(nospecial) X(nohurt) X(boss_slow) \
    X(nohit) X(force_finishlevel) X(force_gameover) X(setweap) X(facing) \
    X(maxfallspeed) X(maxtossspeed) X(gravity) X(pos) X(advancetime) \
    X(quaketime) X(quake) X(waiting) X(meta_tag)

#define NATIVE_WORLD_LEVEL_COLLECTION_FIELDS(X) \
    X(spawnpoints, numspawns) X(layers, numlayers) X(layersref, numlayersref) \
    X(panels, numpanels) X(frontpanels, numfrontpanels) X(bglayers, numbglayers) \
    X(fglayers, numfglayers) X(genericlayers, numgenericlayers) X(waters, numwaters) \
    X(textobjs, numtextobjs) X(holes, numholes) X(walls, numwalls) \
    X(basemaps, numbasemaps) X(palettes, numpalettes)

#define NATIVE_WORLD_LEVEL_OWNER_FIELDS(X) \
    X(name) X(background) X(spawn) X(meshmaps) X(meta_data)

#define NATIVE_WORLD_LEVEL_SCRIPT_FIELDS(X) \
    X(update_script) X(updated_script) X(update_logic_script) \
    X(updated_logic_script) X(key_script) X(level_script) X(endlevel_script)

#endif
