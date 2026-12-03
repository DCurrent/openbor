/*
 * Damon V. Caskey - 2026-12-03
 * Exercise production window transitions and refresh queries against SDL
 * failures. A rejected fullscreen exit must not leave recovered video hidden.
 */
#include <assert.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include "SDL.h"
#include "video_projection.h"
#include "video_settings.h"
#include "video_pointer.h"
#include "input_execution.h"
#include "types.h"

s_savedata savedata;
s_videomodes videomodes;
static char window_token;
SDL_Window *window;
static const char *windowTitle = "Projection test";
static Uint32 window_flags;
static int width, height, failures_left, hide_calls, mode_calls;
static int query_failure, query_rate;

void gpu_log(const char *format, ...) { assert(format); }
e_input_execution_mode control_input_execution_mode(void) { return INPUT_EXECUTION_FORWARD; }
void control_input_execution_fail(void) { assert(!"unexpected repeat execution"); }
const char *SDL_GetError(void) { return "injected transition failure"; }
Uint32 SDL_GetWindowFlags(SDL_Window *value) { assert(value == window); return window_flags; }
void SDL_GetWindowPosition(SDL_Window *value, int *x, int *y)
{ assert(value == window); *x = 40; *y = 60; }
void SDL_SetWindowPosition(SDL_Window *value, int x, int y)
{ assert(value == window); (void)x; (void)y; }
void SDL_HideWindow(SDL_Window *value)
{ assert(value == window); window_flags &= ~SDL_WINDOW_SHOWN; ++hide_calls; }
void SDL_ShowWindow(SDL_Window *value)
{ assert(value == window); window_flags |= SDL_WINDOW_SHOWN; }
int SDL_SetWindowFullscreen(SDL_Window *value, Uint32 flags)
{
    assert(value == window);
    if(failures_left) { --failures_left; return -1; }
    window_flags = (window_flags & ~SDL_WINDOW_FULLSCREEN_DESKTOP) | flags;
    return 0;
}
void SDL_SetWindowSize(SDL_Window *value, int w, int h)
{ assert(value == window); width = w; height = h; }
SDL_Window *SDL_CreateWindow(const char *title, int x, int y, int w, int h, Uint32 flags)
{
    assert(title == windowTitle); (void)x; (void)y;
    width = w; height = h; window_flags = flags;
    return (SDL_Window *)&window_token;
}
int SDL_GetWindowDisplayIndex(SDL_Window *value) { assert(value == window); return 0; }
int SDL_GetCurrentDisplayMode(int display, SDL_DisplayMode *mode)
{
    assert(display == 0);
    memset(mode, 0, sizeof(*mode));
    mode->refresh_rate = query_rate;
    return query_failure;
}

#include "video_projection_window.inc"

int video_set_mode(s_videomodes mode)
{
    ++mode_calls;
    return SetVideoMode(video_scaled_dimension(mode.hRes, savedata.hwscale),
        video_scaled_dimension(mode.vRes, savedata.hwscale));
}

static void reset(int fullscreen)
{
    memset(&savedata, 0, sizeof(savedata));
    memset(&videomodes, 0, sizeof(videomodes));
    savedata.hwscale = 1.0f;
    savedata.fullscreen = fullscreen;
    videomodes.hRes = 1920; videomodes.vRes = 1080; videomodes.pixel = 4;
    window = (SDL_Window *)&window_token;
    window_flags = SDL_WINDOW_SHOWN | (fullscreen ? SDL_WINDOW_FULLSCREEN_DESKTOP : 0);
    width = 1920; height = 1080;
    failures_left = hide_calls = mode_calls = query_failure = 0;
    query_rate = 60;
    video_projection_reset();
}

int main(void)
{
    reset(1);
    assert(video_projection_request(5.0 / 6.0));
    failures_left = 1;
    assert(video_projection_apply());
    assert(video_projection_status() == VIDEO_PROJECTION_STATUS_FAILED);
    assert(mode_calls == 2 && hide_calls == 1);
    assert(savedata.fullscreen == 1 && savedata.hwscale == 1.0f);
    assert((window_flags & SDL_WINDOW_SHOWN) &&
        (window_flags & SDL_WINDOW_FULLSCREEN_DESKTOP));

    reset(0);
    assert(video_projection_request(VIDEO_PROJECTION_AUTOMATIC));
    failures_left = 1;
    assert(video_projection_apply());
    assert(video_projection_status() == VIDEO_PROJECTION_STATUS_FAILED);
    assert(mode_calls == 2 && savedata.fullscreen == 0);
    assert((window_flags & SDL_WINDOW_SHOWN) &&
        !(window_flags & SDL_WINDOW_FULLSCREEN_DESKTOP));

    reset(1);
    assert(video_projection_request(5.0 / 6.0));
    assert(video_projection_apply());
    assert(video_projection_status() == VIDEO_PROJECTION_STATUS_APPLIED);
    assert(width == 1600 && height == 900 && hide_calls == 1);
    assert((window_flags & SDL_WINDOW_SHOWN) &&
        !(window_flags & SDL_WINDOW_FULLSCREEN_DESKTOP));

    query_rate = 0; assert(video_current_refresh_rate() == 60);
    query_rate = -1; assert(video_current_refresh_rate() == 60);
    query_rate = 144; assert(video_current_refresh_rate() == 144);
    query_failure = -1; assert(video_current_refresh_rate() == 60);
    window = NULL; assert(video_current_refresh_rate() == 60);
    puts("Video projection window tests passed: real fullscreen enter/exit failure recovery, visibility, 900p dimensions and unknown refresh rates.");
    return 0;
}
