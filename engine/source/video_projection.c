/*
 * OpenBOR - http://www.chronocrash.com
 * All rights reserved. See LICENSE in OpenBOR root for license details.
 *
 * Damon V. Caskey - 2026-12-03
 * Queue host presentation requests without replacing a context inside script
 * dispatch. Preserve the authored scene, input mapping and unrelated settings.
 */
#include "video_projection.h"
#include "video_settings.h"
#include "video.h"
#include "video_pointer.h"
#include "input_execution.h"
#include <math.h>

extern s_videomodes videomodes;

static e_video_projection_status projection_status;
static float projection_scale;
static int projection_fullscreen;
static s_videomodes projection_mode;

void video_projection_reset(void)
{
    projection_status = VIDEO_PROJECTION_STATUS_IDLE;
}

double video_projection_scale(void)
{
    if(!VIDEO_SETTINGS_ANDROID && savedata.fullscreen)
        return VIDEO_PROJECTION_AUTOMATIC;
    return savedata.hwscale;
}

e_video_projection_status video_projection_status(void)
{
    return projection_status;
}

int video_projection_request(double scale)
{
    /* Repetition must never enqueue an uncheckpointed host side effect. */
    if(control_input_execution_mode() == INPUT_EXECUTION_REPEAT)
    {
        control_input_execution_fail();
        return 0;
    }
    if(!isfinite(scale) || (scale != VIDEO_PROJECTION_AUTOMATIC &&
       (scale < VIDEO_SCALE_MIN || scale > VIDEO_SCALE_MAX)) ||
       videomodes.hRes <= 0 || videomodes.vRes <= 0 || videomodes.pixel != 4)
        return 0;
    if(scale != VIDEO_PROJECTION_AUTOMATIC &&
       (!video_scaled_dimension(videomodes.hRes, (float)scale) ||
        !video_scaled_dimension(videomodes.vRes, (float)scale))) return 0;

    projection_fullscreen = VIDEO_SETTINGS_ANDROID ||
        scale == VIDEO_PROJECTION_AUTOMATIC;
    /* Desktop fullscreen retains the user's previous window multiplier. */
    projection_scale = !VIDEO_SETTINGS_ANDROID && projection_fullscreen ?
        savedata.hwscale : (float)scale;
    projection_mode = videomodes;
    projection_status = VIDEO_PROJECTION_STATUS_PENDING;
    return 1;
}

int video_projection_apply(void)
{
    float previous_scale;
    int previous_fullscreen;
    if(projection_status != VIDEO_PROJECTION_STATUS_PENDING) return 1;
    if(control_input_execution_mode() == INPUT_EXECUTION_REPEAT)
    {
        control_input_execution_fail();
        return 1;
    }
    /* Initialization also clears requests. This identity check prevents a
     * stale request from changing a replacement scene if a host path bypassed
     * that lifecycle entry point. No retained scene address is dereferenced. */
    if(projection_mode.hRes != videomodes.hRes ||
       projection_mode.vRes != videomodes.vRes ||
       projection_mode.pixel != videomodes.pixel)
    {
        video_projection_reset();
        return 1;
    }
    previous_scale = savedata.hwscale;
    previous_fullscreen = savedata.fullscreen;
    if(previous_scale == projection_scale &&
       previous_fullscreen == projection_fullscreen)
    {
        projection_status = VIDEO_PROJECTION_STATUS_APPLIED;
        return 1;
    }

    savedata.hwscale = projection_scale;
    savedata.fullscreen = projection_fullscreen;
    if(video_set_mode(videomodes))
    {
        projection_status = VIDEO_PROJECTION_STATUS_APPLIED;
        return 1;
    }

    /* Failed initialization can have destroyed the previous GPU context. Restore
     * both settings together, then recreate that context before continuing. */
    savedata.hwscale = previous_scale;
    savedata.fullscreen = previous_fullscreen;
    projection_status = VIDEO_PROJECTION_STATUS_FAILED;
    gpu_log("WARNING: Requested video projection could not initialize; restoring the previous presentation.");
    if(video_set_mode(videomodes)) return 1;
    gpu_log("ERROR: Previous video projection could not be restored.");
    return 0;
}
