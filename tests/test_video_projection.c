/*
 * Damon V. Caskey - 2026-12-03
 * Production deferred projection state, rollback and shared pointer geometry.
 * Only host mode creation and the repeat-execution context are substituted.
 */
#include <assert.h>
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include "video_projection.h"
#include "video_settings.h"
#include "video_pointer.h"
#include "input_execution.h"
#include "types.h"

s_savedata savedata;
s_videomodes videomodes;
static e_input_execution_mode execution;
static int execution_failed;
static int mode_calls, failures_left, log_calls;
static float called_scale[4];
static int called_fullscreen[4];

e_input_execution_mode control_input_execution_mode(void) { return execution; }
void control_input_execution_fail(void) { execution_failed = 1; }
void gpu_log(const char *format, ...) { assert(format); ++log_calls; }

int video_set_mode(s_videomodes mode)
{
    assert(mode.hRes == videomodes.hRes && mode.vRes == videomodes.vRes);
    assert(mode.pixel == 4 && mode_calls < 4);
    called_scale[mode_calls] = savedata.hwscale;
    called_fullscreen[mode_calls++] = savedata.fullscreen;
    if(failures_left) { --failures_left; return 0; }
    return 1;
}

static void reset(void)
{
    memset(&savedata, 0, sizeof(savedata));
    memset(&videomodes, 0, sizeof(videomodes));
    savedata.hwscale = 1.0f;
    savedata.fullscreen = VIDEO_SETTINGS_ANDROID;
    savedata.gamma = 73;
    savedata.brightness = -19;
    savedata.hwfilter = VIDEO_SCALING_HIGH_QUALITY;
    videomodes.hRes = 1920;
    videomodes.vRes = 1080;
    videomodes.pixel = 4;
    execution = INPUT_EXECUTION_FORWARD;
    execution_failed = mode_calls = failures_left = log_calls = 0;
    video_projection_reset();
}

static void assert_unrelated(void)
{
    assert(savedata.gamma == 73 && savedata.brightness == -19);
    assert(savedata.hwfilter == VIDEO_SCALING_HIGH_QUALITY);
    assert(videomodes.hRes == 1920 && videomodes.vRes == 1080 && videomodes.pixel == 4);
}

static void test_selection(void)
{
    reset();
    assert(video_projection_status() == VIDEO_PROJECTION_STATUS_IDLE);
    assert(video_projection_request(2.0 / 3.0));
    assert(video_projection_status() == VIDEO_PROJECTION_STATUS_PENDING);
    assert(video_projection_scale() == 1.0 && mode_calls == 0);
    assert(video_projection_apply());
    assert(video_projection_status() == VIDEO_PROJECTION_STATUS_APPLIED);
    assert(video_projection_scale() == (double)(float)(2.0 / 3.0));
    assert(mode_calls == 1 && savedata.fullscreen == VIDEO_SETTINGS_ANDROID);
    assert_unrelated();
    assert(video_projection_request(VIDEO_PROJECTION_AUTOMATIC));
    assert(video_projection_apply());
    assert(savedata.fullscreen == 1 && video_projection_scale() == 0.0);
    assert(savedata.hwscale == (VIDEO_SETTINGS_ANDROID ? 0.0f : (float)(2.0 / 3.0)));
    assert(video_projection_request(5.0 / 6.0));
    assert(video_projection_apply());
    assert(savedata.fullscreen == VIDEO_SETTINGS_ANDROID);
    assert(savedata.hwscale == (float)(5.0 / 6.0));
    assert_unrelated();
}

static void test_rejection_and_coalescing(void)
{
    const double invalid[] = {-1.0, 0.1, 0.2499999999, 8.000000001,
        INFINITY, -INFINITY, NAN};
    size_t index;
    reset();
    assert(video_projection_request(1.25));
    for(index = 0; index < sizeof(invalid) / sizeof(invalid[0]); ++index)
    {
        assert(!video_projection_request(invalid[index]));
        assert(video_projection_status() == VIDEO_PROJECTION_STATUS_PENDING);
        assert(video_projection_scale() == 1.0);
    }
    assert(video_projection_apply() && savedata.hwscale == 1.25f && mode_calls == 1);
    assert(video_projection_request(2.0));
    assert(video_projection_request(1.5));
    assert(video_projection_apply() && savedata.hwscale == 1.5f && mode_calls == 2);
    assert(video_projection_request(1.5));
    assert(video_projection_apply() && mode_calls == 2);
    assert(video_projection_status() == VIDEO_PROJECTION_STATUS_APPLIED);
    assert_unrelated();
}

static void test_recovery(void)
{
    s_savedata previous;
    reset();
    previous = savedata;
    assert(video_projection_request(VIDEO_PROJECTION_AUTOMATIC));
    failures_left = 1;
    assert(video_projection_apply());
    assert(mode_calls == 2 && log_calls == 1);
    assert(called_fullscreen[0] == 1 && called_fullscreen[1] == VIDEO_SETTINGS_ANDROID);
    assert(called_scale[1] == 1.0f);
    assert(memcmp(&savedata, &previous, sizeof(savedata)) == 0);
    assert(video_projection_status() == VIDEO_PROJECTION_STATUS_FAILED);
    assert(video_projection_scale() == 1.0);
    reset();
    previous = savedata;
    assert(video_projection_request(2.0));
    failures_left = 2;
    assert(!video_projection_apply());
    assert(mode_calls == 2 && log_calls == 2);
    assert(memcmp(&savedata, &previous, sizeof(savedata)) == 0);
    assert(video_projection_status() == VIDEO_PROJECTION_STATUS_FAILED);
}

static void test_lifetimes_and_repeat(void)
{
    reset();
    assert(video_projection_request(2.0));
    video_projection_reset();
    assert(video_projection_apply() && mode_calls == 0);
    assert(video_projection_status() == VIDEO_PROJECTION_STATUS_IDLE);
    assert(video_projection_request(2.0));
    videomodes.hRes = 640;
    assert(video_projection_apply() && mode_calls == 0);
    assert(video_projection_status() == VIDEO_PROJECTION_STATUS_IDLE);
    reset();
    assert(video_projection_request(1.5));
    execution = INPUT_EXECUTION_REPEAT;
    assert(!video_projection_request(2.0) && execution_failed);
    execution_failed = 0;
    assert(video_projection_apply() && execution_failed && mode_calls == 0);
    assert(video_projection_status() == VIDEO_PROJECTION_STATUS_PENDING);
    execution = INPUT_EXECUTION_FORWARD;
    assert(video_projection_apply() && savedata.hwscale == 1.5f);
    reset();
    videomodes.hRes = 0;
    assert(!video_projection_request(1.0));
    videomodes.hRes = 1920;
    videomodes.pixel = 1;
    assert(!video_projection_request(1.0));
}

static void test_exact_sizes_and_pointer(void)
{
    static const struct { float scale; int width, height; } sizes[] = {
        {.25f, 480, 270}, {.5f, 960, 540}, {2.0f / 3.0f, 1280, 720},
        {.75f, 1440, 810}, {5.0f / 6.0f, 1600, 900}, {1.0f, 1920, 1080},
        {4.0f / 3.0f, 2560, 1440}, {2.0f, 3840, 2160}
    };
    size_t index;
    for(index = 0; index < sizeof(sizes) / sizeof(sizes[0]); ++index)
    {
        s_video_scene_rectangle rectangle;
        double x, y, dx, dy;
        assert(video_scaled_dimension(1920, sizes[index].scale) == sizes[index].width);
        assert(video_scaled_dimension(1080, sizes[index].scale) == sizes[index].height);
        assert(video_scene_rectangle(1920, 1080, 2560, 1440, 0, 1,
            sizes[index].scale, &rectangle));
        assert(rectangle.width == sizes[index].width && rectangle.height == sizes[index].height);
        assert(video_pointer_coordinates(&rectangle, 1920, 1080,
            1280, 720, 2560, 1440, 640, 360, 0, 0, &x, &y, &dx, &dy));
        assert(x == 960.0 && y == 540.0 && dx == 0.0 && dy == 0.0);
        assert(video_scene_rectangle(1920, 1080, sizes[index].width,
            sizes[index].height, 0, 0, 0.0, &rectangle));
        assert(video_pointer_coordinates(&rectangle, 1920, 1080,
            sizes[index].width, sizes[index].height, sizes[index].width,
            sizes[index].height, sizes[index].width / 2.0, sizes[index].height / 2.0,
            0, 0, &x, &y, &dx, &dy));
        assert(x == 960.0 && y == 540.0);
    }
    assert(video_scaled_dimension(0, 1.0) == 0);
    assert(video_scaled_dimension(1920, NAN) == 0);
    assert(video_scaled_dimension(1920, INFINITY) == 0);
    assert(video_scaled_dimension(INT_MAX, 2.0) == 0);
    assert(video_scaled_dimension(1, 0.25) == 1);
}

int main(void)
{
    test_selection();
    test_rejection_and_coalescing();
    test_recovery();
    test_lifetimes_and_repeat();
    test_exact_sizes_and_pointer();
    printf("Video projection tests passed (%s): deferred selection, coalescing, rejection, rollback, lifecycle, repeat guards, exact sizes and pointer geometry.\n",
        VIDEO_SETTINGS_ANDROID ? "Android" : "desktop");
    return 0;
}
