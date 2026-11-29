/*
 * OpenBOR - http://www.chronocrash.com
 * All rights reserved, see LICENSE in OpenBOR root for details.
 * Copyright (c) OpenBOR Team
 */
#if defined(OPENGL) || defined(ANDROID) || defined(OPENBOR_GLES)

#include <limits.h>
#include <inttypes.h>
#include <math.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "SDL.h"
#include "gpu_gl_api.h"
#include "gpu.h"
#include "gpu_shader.h"
#include "gpu_transform.h"
#include "gpu_curve.h"
#include "drawmethod_curve.h"
#include "gpu_renderer.h"
#include "depthmap.h"
#include "engine_profile.h"

#define GPU_CACHE_BUCKETS 1024
#define GPU_BLEND_TABLE_SIZE (256 * 256)
#define GPU_PALETTE_CACHE_BUCKETS 2048
#define GPU_PALETTE_NO_SLOT (-1)
#define GPU_PALETTE_HASH_SEED UINT32_C(2166136261)
#define GPU_PALETTE_HASH_MULTIPLIER UINT32_C(16777619)
#define GPU_PALETTE_HASH_MIX_FIRST UINT32_C(0x85ebca6b)
#define GPU_PALETTE_HASH_MIX_SECOND UINT32_C(0xc2b2ae35)
#define GPU_TEXTURE_UNITS 5
#define GPU_TRACKED_TEXTURE_UNITS 7
#define GPU_PLANE_TEXTURE_UNITS 6
#define GPU_DEPTH_TEXTURE_UNIT 6
#define GPU_AFFINE_COMPONENTS 256
#define GPU_COLOR_COMPONENTS 160
#define GPU_COMBINED_COMPONENTS 352
#define GPU_SHEAR_COMPONENTS 32
#define GPU_WATER_COMPONENTS 16
#define GPU_PLANE_COMPONENTS 16
#define GPU_MATERIAL_COMPONENTS 64
#if defined(OPENBOR_GLES)
#define GPU_FIXED_RASTER_CALLS 5
#else
#define GPU_FIXED_RASTER_CALLS 6
#endif
#define GPU_GEOMETRY_STATE_CALLS 7
#define GPU_GIF_QUAD_VERTICES 4
#define GPU_GIF_QUAD_INDICES 6
#define GPU_GIF_UNIFORM_CALLS 9
#define GPU_STREAM_INITIAL_QUADS 1024
#define GPU_AFFINE_PREPARED_LIMIT 8192
#define GPU_PLANE_CACHE_CAPACITY 16
#define GPU_PLANE_MAX_ROWS 16384
#define GPU_POSITION_ATTRIBUTE 0
#define GPU_TEXCOORD_ATTRIBUTE 1
#define GPU_CURVE_DEPTH_ATTRIBUTE 2
#define GPU_CURVE_CACHE_CAPACITY 8
#define GPU_LAUNCHER_GLYPH_WIDTH 5
#define GPU_LAUNCHER_GLYPH_HEIGHT 10
#define GPU_LAUNCHER_GLYPHS 160
#define GPU_LAUNCHER_ATLAS_COLUMNS 16
#define GPU_LAUNCHER_ATLAS_WIDTH (GPU_LAUNCHER_ATLAS_COLUMNS * GPU_LAUNCHER_GLYPH_WIDTH)
#define GPU_LAUNCHER_ATLAS_HEIGHT (GPU_LAUNCHER_GLYPHS / GPU_LAUNCHER_ATLAS_COLUMNS * GPU_LAUNCHER_GLYPH_HEIGHT)
#define GPU_QUERY_CAPACITY 256
#define GPU_QUERY_TOKEN_BITS 9
#define GPU_QUERY_SLOT_MASK ((UINT64_C(1) << GPU_QUERY_TOKEN_BITS) - 1)
#ifndef GL_TIMESTAMP
#define GL_TIMESTAMP 0x8E28
#endif
#ifndef GL_RGBA32F
#define GL_RGBA32F 0x8814
#endif
#if defined(OPENBOR_GLES)
/* GLES transfers engine RGBX bytes directly. Red-only textures carry indexed
 * art, masks, lookup tables and decoder planes; shaders already sample .r. */
#define GPU_PACKED_FORMAT GL_RGBA
#define GPU_PACKED_TYPE GL_UNSIGNED_BYTE
#define GPU_INDEX_FORMAT GL_RED
#define GPU_INDEX_INTERNAL_FORMAT GL_R8
#else
#if REVERSE_COLOR
#define GPU_PACKED_FORMAT GL_BGRA
#else
#define GPU_PACKED_FORMAT GL_RGBA
#endif
#define GPU_PACKED_TYPE GL_UNSIGNED_INT_8_8_8_8_REV
#define GPU_INDEX_FORMAT GL_LUMINANCE
#define GPU_INDEX_INTERNAL_FORMAT GL_LUMINANCE8
#endif

/* Use private entry points so the presentation backend's ARB shader loader
 * and its current program do not become dependencies of scene rendering. */
static PFNGLGENFRAMEBUFFERSPROC gpu_GenFramebuffers;
static PFNGLBINDFRAMEBUFFERPROC gpu_BindFramebuffer;
static PFNGLFRAMEBUFFERTEXTURE2DPROC gpu_FramebufferTexture2D;
static PFNGLCHECKFRAMEBUFFERSTATUSPROC gpu_CheckFramebufferStatus;
static PFNGLDELETEFRAMEBUFFERSPROC gpu_DeleteFramebuffers;
static PFNGLGENRENDERBUFFERSPROC gpu_GenRenderbuffers;
static PFNGLBINDRENDERBUFFERPROC gpu_BindRenderbuffer;
static PFNGLRENDERBUFFERSTORAGEPROC gpu_RenderbufferStorage;
static PFNGLFRAMEBUFFERRENDERBUFFERPROC gpu_FramebufferRenderbuffer;
static PFNGLDELETERENDERBUFFERSPROC gpu_DeleteRenderbuffers;
typedef void (APIENTRYP gpu_depth_func_fn)(GLenum function);
typedef void (APIENTRYP gpu_depth_mask_fn)(GLboolean enabled);
static gpu_depth_func_fn gpu_DepthFunc;
static gpu_depth_mask_fn gpu_DepthMask;
#if defined(OPENBOR_GLES)
typedef void (APIENTRYP gpu_clear_depth_fn)(GLfloat value);
static gpu_clear_depth_fn gpu_ClearDepthf;
#else
typedef void (APIENTRYP gpu_clear_depth_fn)(GLdouble value);
static gpu_clear_depth_fn gpu_ClearDepth;
#endif
static PFNGLCREATESHADERPROC gpu_CreateShader;
static PFNGLSHADERSOURCEPROC gpu_ShaderSource;
static PFNGLCOMPILESHADERPROC gpu_CompileShader;
static PFNGLGETSHADERIVPROC gpu_GetShaderiv;
static PFNGLGETSHADERINFOLOGPROC gpu_GetShaderInfoLog;
static PFNGLDELETESHADERPROC gpu_DeleteShader;
static PFNGLCREATEPROGRAMPROC gpu_CreateProgram;
static PFNGLATTACHSHADERPROC gpu_AttachShader;
static PFNGLLINKPROGRAMPROC gpu_LinkProgram;
static PFNGLGETPROGRAMIVPROC gpu_GetProgramiv;
static PFNGLGETPROGRAMINFOLOGPROC gpu_GetProgramInfoLog;
static PFNGLUSEPROGRAMPROC gpu_UseProgram;
static PFNGLDELETEPROGRAMPROC gpu_DeleteProgram;
static PFNGLGETUNIFORMLOCATIONPROC gpu_GetUniformLocation;
static PFNGLUNIFORM1IPROC gpu_Uniform1i;
static PFNGLUNIFORM1FPROC gpu_Uniform1f;
static PFNGLUNIFORM2FPROC gpu_Uniform2f;
static PFNGLUNIFORM3FPROC gpu_Uniform3f;
static PFNGLACTIVETEXTUREPROC gpu_ActiveTexture;
static PFNGLGENBUFFERSPROC gpu_GenBuffers;
static PFNGLBINDBUFFERPROC gpu_BindBuffer;
static PFNGLBUFFERDATAPROC gpu_BufferData;
static PFNGLBUFFERSUBDATAPROC gpu_BufferSubData;
static PFNGLDELETEBUFFERSPROC gpu_DeleteBuffers;
static PFNGLBINDATTRIBLOCATIONPROC gpu_BindAttribLocation;
static PFNGLENABLEVERTEXATTRIBARRAYPROC gpu_EnableVertexAttribArray;
static PFNGLDISABLEVERTEXATTRIBARRAYPROC gpu_DisableVertexAttribArray;
static PFNGLVERTEXATTRIBPOINTERPROC gpu_VertexAttribPointer;
/* Core 1.1 function-pointer typedefs are absent from some desktop headers. */
typedef void (APIENTRYP gpu_draw_elements_fn)(GLenum mode, GLsizei count,
                                            GLenum type, const void *indices);
static gpu_draw_elements_fn gpu_DrawElements;

typedef struct gpu_image
{
    const void *owner;
    int sprite;
    int width, height, format;
    /* Damon V. Caskey - 2026-11-29
     * Physical textures retain only the stored crop. Intrinsic-alpha sprites
     * keep their original canvas as the logical sampling/geometry domain so
     * trimmed transparent texels remain available to every filter and warp.
     * Zero-initialized screen/atlas entries never interpret packed RGBX alpha. */
    e_sprite_alpha source_alpha;
    int canvas_width, canvas_height, source_x, source_y;
    /* Exactly one side may hold newer pixels. Clearing both flags means
     * the CPU shadow and GPU texture describe the same screen version. */
    int cpu_dirty, gpu_dirty;
    /* Internal atlases also carry opaque owner keys; only real sprite/screen
     * owners provide companion metadata. Never cast an atlas key as either. */
    int depth_owner;
    GLuint texture, framebuffer, snapshot, depth_buffer;
    /* GIF frame indices are reusable decoder input, owned by this canvas. */
    GLuint gif_indices;
    int gif_width, gif_height;
    struct gpu_image *next;
} gpu_image;

typedef struct gpu_movie_source
{
    const void *owner;
    uint64_t generation;
    int width, height, uploaded;
    GLuint texture[3];
    struct gpu_movie_source *next;
} gpu_movie_source;

typedef struct gpu_movie_uniforms
{
    GLint target_size, source_size, y, u, v;
    GLint resample, black_filter, gamma, brightness;
} gpu_movie_uniforms;

typedef enum gpu_gif_mode
{
    GPU_GIF_INDEXED,
    GPU_GIF_MERGE
} gpu_gif_mode;

typedef enum gpu_gif_texture_unit
{
    GPU_GIF_FIRST_UNIT,
    GPU_GIF_SECOND_UNIT,
    GPU_GIF_THIRD_UNIT,
    GPU_GIF_PALETTE_UNIT
} gpu_gif_texture_unit;

typedef struct gpu_gif_uniforms
{
    GLint target_size, source_size, first, second, third, palette;
    GLint palette_row, mode, transparent;
} gpu_gif_uniforms;

typedef struct gpu_output_filter_uniforms
{
    GLint target_size, source_size, source, mode;
} gpu_output_filter_uniforms;

typedef struct gpu_uniforms
{
    GLint target_size, source_size, curve_geometry;
    GLint source_alpha, source_texture_size, source_texture_offset;
    GLint source, palette, mask, destination, tables;
    GLint palette_row;
    GLint indexed, masked, color_key, fill, has_destination, wrap, resample;
    GLint blend_mode, tint_mode, table_mask;
    GLint fill_color, tint_color, channels;
    GLint chroma_enabled, substitute_enabled, primitive_source;
    GLint chroma_keys[DRAWMETHOD_COLOR_SLOTS];
    GLint substitute_match[DRAWMETHOD_COLOR_SLOTS], substitute_value[DRAWMETHOD_COLOR_SLOTS];
    GLint affine_approximate_x, affine_approximate_y, affine_approximate_d;
    GLint affine_anchor, affine_pivot;
    GLint affine_x[8], affine_y[8], affine_d[8];
    GLint shear_origin, shear_extent, shear_shift, shear_source, shear_step, shear_clip;
    GLint water_origin, water_wave, water_anchor;
    GLint plane_rows, plane_origin, plane_info;
    GLint depth_texture, depth_mapped, depth_transform, depth_uv_scale, depth_uv_offset, depth_coverage;
} gpu_uniforms;

typedef struct gpu_uniform_value
{
    int valid;
    GLint integer;
    GLfloat vector[3];
} gpu_uniform_value;

typedef struct gpu_material_state
{
    gpu_uniform_value target_size, source_size, curve_geometry;
    gpu_uniform_value source_alpha, source_texture_size, source_texture_offset;
    gpu_uniform_value source, palette, mask, destination, tables;
    gpu_uniform_value palette_row;
    gpu_uniform_value indexed, masked, color_key, fill, has_destination, wrap, resample;
    gpu_uniform_value blend_mode, tint_mode, table_mask;
    gpu_uniform_value fill_color, tint_color, channels;
    gpu_uniform_value chroma_enabled, substitute_enabled, primitive_source;
    gpu_uniform_value chroma_keys[DRAWMETHOD_COLOR_SLOTS];
    gpu_uniform_value substitute_match[DRAWMETHOD_COLOR_SLOTS], substitute_value[DRAWMETHOD_COLOR_SLOTS];
    gpu_uniform_value affine_approximate_x, affine_approximate_y, affine_approximate_d;
    gpu_uniform_value affine_anchor, affine_pivot;
    gpu_uniform_value affine_x[8], affine_y[8], affine_d[8];
    gpu_uniform_value shear_origin, shear_extent, shear_shift, shear_source, shear_step, shear_clip;
    gpu_uniform_value water_origin, water_wave, water_anchor;
    gpu_uniform_value plane_rows, plane_origin, plane_info;
    gpu_uniform_value depth_texture, depth_mapped, depth_transform, depth_uv_scale, depth_uv_offset, depth_coverage;
} gpu_material_state;

typedef struct gpu_state_cache
{
    /* Validity belongs to the current context and renderer ownership period,
     * never to numeric GL names alone. Unknown state is restored on demand. */
    int active_unit_valid, active_unit;
    unsigned texture_valid;
    GLuint textures[GPU_TRACKED_TEXTURE_UNITS];
    int framebuffer_valid, program_valid;
    GLuint framebuffer, program;
    int viewport_valid, viewport_width, viewport_height;
    int scissor_enabled_valid, scissor_enabled, scissor_rectangle_valid;
    int scissor_rectangle[4];
    int raster_valid, color_mask_valid, clear_color_valid;
    int depth_valid, depth_enabled, depth_write;
    int geometry_valid;
    gpu_material_state material;
} gpu_state_cache;

typedef struct gpu_palette_entry
{
    /* Own the exact values instead of retaining a caller's palette pointer.
     * Scripts may mutate or release that allocation before the next draw. */
    uint32_t colors[GPU_PALETTE_COLORS];
    uint32_t hash;
    int hash_next;
    int lru_previous, lru_next;
} gpu_palette_entry;

/* Retain validated geometry and shader state for each affine repeat. One
 * entry costs a few hundred bytes, so bound residency while preserving the
 * original two-pass path for unusually large repeat grids or low memory. */
typedef struct gpu_prepared_affine
{
    gpu_affine_sampling sampling;
    gpu_vertex vertices[4];
    int result;
} gpu_prepared_affine;

/* Plane recurrences depend on source dimensions and scale settings, not the
 * current pixels, draw position or scrolling phase. Own that compact data and
 * its immutable GPU texture so moving or capturing an image does not rebuild it. */
typedef struct gpu_plane_map
{
    int occupied, source_width, source_height, perspective, valid_rows;
    float begin, end;
    size_t capacity;
    gpu_plane_row *rows;
    GLuint texture;
    uint64_t last_used;
} gpu_plane_map;

/* Damon V. Caskey - 2026-11-20
 * Eight geometry-only entries bound retained curve preparation. Material,
 * source image identity, texture phase and resampling never enter the key. */
typedef struct gpu_cached_curve
{
    int occupied, result;
    uint64_t age;
    gpu_transform_parameters parameters;
    s_drawmethod method;
    gpu_curve_mesh mesh;
} gpu_cached_curve;
static gpu_cached_curve curve_cache[GPU_CURVE_CACHE_CAPACITY];
static uint64_t curve_cache_clock;
static float *curve_depths;
static size_t curve_depth_capacity, curve_depth_gpu_capacity;
static GLuint curve_depth_buffer;

static void gpu_clear_curve_cache(void)
{
    int i;
    for(i = 0; i < GPU_CURVE_CACHE_CAPACITY; ++i) gpu_curve_free(&curve_cache[i].mesh);
    memset(curve_cache, 0, sizeof(curve_cache));
    curve_cache_clock = 0;
    free(curve_depths);
    curve_depths = NULL;
    curve_depth_capacity = curve_depth_gpu_capacity = 0;
}

static gpu_image *image_cache[GPU_CACHE_BUCKETS];
/* Owners are detached immediately, but paused contexts may defer GL deletion.
 * These lists hold no source pointers and are discarded on context loss. */
static gpu_image *retired_images;
static gpu_vertex *vertex_buffer;
static int *quad_wraps;
static size_t quad_count, quad_capacity;
static gpu_prepared_affine *affine_preparations;
static size_t affine_preparation_capacity;
static gpu_plane_map plane_maps[GPU_PLANE_CACHE_CAPACITY];
static uint64_t plane_map_clock;
static int plane_cache_warning, plane_upload_warning;
static GLuint vertex_buffer_object, index_buffer_object;
static size_t stream_capacity, index_capacity, stream_cursor;
static float bounds_left, bounds_top, bounds_right, bounds_bottom;
static GLuint program, white_texture, palette_texture, table_texture;
static gpu_uniforms uniforms, depth_uniforms;
static GLuint depth_program;
static int depth_program_attempted, compiling_depth_material, maximum_texture_units;
/* One explicit pass owns a local drawing-Z interval. Double precision here
 * preserves small offsets even when the creator uses a large integer layer. */
static struct
{
    s_screen *target;
    double maximum, span, layer;
} depth_pass;
static void gpu_resolve_material_uniforms(GLuint selected, gpu_uniforms *locations);
static gpu_state_cache gl_state;
static gpu_renderer_stats stats;
static GLint maximum_texture_size;
static int initialized, tables_dirty = 1, table_mask, affine_supported, color_rules_supported, shear_supported;
static SDL_GLContext renderer_context;
/* SDL/EGL handles can reuse addresses after replacement. Generation, unlike
 * the handle value, distinguishes every successfully initialized lifetime. */
static uint64_t renderer_generation;
static int (*context_guard)(void);
static int context_guard_busy, context_warning;
static int water_supported, plane_supported;
static gpu_palette_entry palette_cache[GPU_PALETTE_CACHE_CAPACITY];
static int palette_buckets[GPU_PALETTE_CACHE_BUCKETS];
static int palette_cache_count;
static int palette_lru_head = GPU_PALETTE_NO_SLOT;
static int palette_lru_tail = GPU_PALETTE_NO_SLOT;
static int palette_selected_slot = GPU_PALETTE_NO_SLOT;
static const unsigned char *table_pointers[MAX_BLENDINGS];
static ep_fallback native_failure = EP_FALLBACK_OTHER;
static gpu_movie_source *movie_sources;
static gpu_movie_source *retired_movie_sources;
static GLuint movie_program;
static gpu_movie_uniforms movie_uniforms;
static int movie_program_attempted, movie_present_warning;
static GLuint gif_program;
static gpu_gif_uniforms gif_uniforms;
static int gif_program_attempted;
/* Presentation filters never acquire a CPU-backed screen identity. Their
 * single reusable intermediate remains private to this graphics context. */
static GLuint output_filter_program, output_filter_texture, output_filter_framebuffer;
static gpu_output_filter_uniforms output_filter_uniforms;
static int output_filter_width, output_filter_height;
static int output_filter_program_attempted, output_filter_warning;
/* Font pixels are immutable source data, outside the CPU-backed screen cache. */
static gpu_image launcher_font_image;
static const unsigned char *launcher_font_rows;
static int launcher_text_warning;

/* Private declarations keep optional timer entry points independent from the
 * GL 2.1 presentation loader and from newer typedefs in platform GL headers. */
typedef void (APIENTRYP gpu_query_generate_fn)(GLsizei count, GLuint *ids);
typedef void (APIENTRYP gpu_query_delete_fn)(GLsizei count, const GLuint *ids);
typedef void (APIENTRYP gpu_query_counter_fn)(GLuint id, GLenum target);
typedef void (APIENTRYP gpu_query_info_fn)(GLenum target, GLenum name, GLint *value);
typedef void (APIENTRYP gpu_query_available_fn)(GLuint id, GLenum name, GLint *value);
typedef void (APIENTRYP gpu_query_result_fn)(GLuint id, GLenum name, uint64_t *value);

typedef enum gpu_query_state
{
    GPU_QUERY_FREE,
    GPU_QUERY_OPEN,
    GPU_QUERY_PENDING
} gpu_query_state;

typedef struct gpu_query_pair
{
    GLuint begin;
    GLuint end;
    uint64_t token;
    uint64_t frame_id;
    ep_gpu_kind kind;
    gpu_query_state state;
} gpu_query_pair;

static gpu_query_generate_fn query_generate;
static gpu_query_delete_fn query_delete;
static gpu_query_counter_fn query_counter;
static gpu_query_info_fn query_info;
static gpu_query_available_fn query_available;
static gpu_query_result_fn query_result;
static gpu_query_pair query_pairs[GPU_QUERY_CAPACITY];
static unsigned query_free[GPU_QUERY_CAPACITY];
static unsigned query_pending[GPU_QUERY_CAPACITY];
static unsigned query_free_count, query_pending_head, query_pending_count;
static int query_objects_created;
static uint64_t query_generation;
static gpu_query_stats query_stats;
static void gpu_release_retired_resources(void);

/*
 * Damon V. Caskey
 * 2026-11-20
 * Let the platform restore or reject its owning context before scene work.
 * Preservation and teardown suppress recursive recovery while they walk live
 * screens; the original context must still be current for those operations.
 */
void gpu_gl_set_context_guard(int (*guard)(void))
{
    context_guard = guard;
}

static int gpu_context_ready(void)
{
    if(context_guard && !context_guard_busy)
    {
        int ready;
        context_guard_busy = 1;
        ready = context_guard();
        context_guard_busy = 0;
        if(!ready) return 0;
    }
    if(!initialized || !renderer_context ||
       SDL_GL_GetCurrentContext() != renderer_context)
    {
        if(!context_warning)
        {
            context_warning = 1;
            gpu_log("WARNING: Native scene operation rejected: its owning graphics context is unavailable.");
        }
        return 0;
    }
    gpu_release_retired_resources();
    return 1;
}

/*
 * Damon V. Caskey
 * 2026-11-12
 * 2026-11-13 - Keep disabled timing diagnostics readable in the engine log.
 * Stop optional timestamp sampling after unusable results or a setup error,
 * leaving native drawing and CPU profiling available for the current context.
 */
static void gpu_query_disable(const char *reason, GLenum observed_error)
{
    /* Detach first so any later generic scope begins become explicit skipped
     * samples. Keep existing query objects until teardown, without waiting for
     * their results or changing the renderer's framebuffer/material state. */
    engine_profile_set_gpu_backend(NULL);
    query_stats.enabled = 0;
    query_stats.errors++;
    engine_profile_log("GPU Timing\n"
                       "\tStatus:                            Disabled\n"
                       "\tReason:                            %s\n"
                       "\tObserved OpenGL error:             %u\n"
                       "\tPending queries:                   %u",
                       reason, (unsigned)observed_error, query_stats.pending);
}

/*
 * Damon V. Caskey
 * 2026-11-12
 *
 * Reserve a timestamp pair for one recorded engine scope. Saturation drops
 * measurement work instead of waiting for the GPU or recycling live results.
 */
static uint64_t gpu_query_begin(uint64_t frame_id, ep_gpu_kind kind)
{
    gpu_query_pair *pair;
    unsigned index;
    if(!query_stats.enabled || !frame_id || (unsigned)kind >= EP_GPU_COUNT)
    {
        return 0;
    }

    /* Tokens encode a slot and a generation that survives context recreation.
     * Old scope ends therefore cannot accidentally close a newly allocated
     * scope at the same slot. Exhaustion is handled like a full query ring. */
    if(!query_free_count || query_generation == (UINT64_MAX >> GPU_QUERY_TOKEN_BITS))
    {
        query_stats.dropped++;
        engine_profile_count(EP_COUNT_GPU_QUERY_DROPPED, 1);
        return 0;
    }
    index = query_free[--query_free_count];
    pair = &query_pairs[index];
    pair->token = (++query_generation << GPU_QUERY_TOKEN_BITS) | (index + 1);
    pair->frame_id = frame_id;
    pair->kind = kind;
    pair->state = GPU_QUERY_OPEN;
    query_stats.pending++;

    /* Timestamp commands do not open a GL query target, so scene, queue and
     * presentation scopes can nest. Leave the shared GL error state untouched:
     * a diagnostic scope must not consume an earlier renderer error. */
    query_counter(pair->begin, GL_TIMESTAMP);
    query_stats.issued++;
    engine_profile_count(EP_COUNT_GPU_QUERY_PAIRS, 1);
    return pair->token;
}

/*
 * Damon V. Caskey
 * 2026-11-12
 *
 * End a live timestamp scope and queue its pair for later nonblocking polling.
 */
static void gpu_query_end(uint64_t handle)
{
    unsigned slot = (unsigned)(handle & GPU_QUERY_SLOT_MASK);
    gpu_query_pair *pair;
    if(!query_stats.enabled || !slot || slot > GPU_QUERY_CAPACITY)
    {
        return;
    }
    pair = &query_pairs[slot - 1];
    if(pair->token != handle || pair->state != GPU_QUERY_OPEN)
    {
        return;
    }

    /* End-order FIFO matches the order of timestamp commands in the GL
     * stream. If its oldest end is unavailable, later ends can be left for
     * the next poll without scanning every pending pair. */
    query_counter(pair->end, GL_TIMESTAMP);
    pair->state = GPU_QUERY_PENDING;
    query_pending[(query_pending_head + query_pending_count) % GPU_QUERY_CAPACITY] = slot - 1;
    query_pending_count++;
}

/*
 * Damon V. Caskey
 * 2026-11-12
 *
 * Consume only timestamp pairs whose two endpoints are already available.
 * Results keep their originating frame ID even when collection is delayed.
 */
static void gpu_query_poll(void)
{
    if(!query_stats.enabled)
    {
        return;
    }

    /* Readiness checks precede every 64-bit result request. Unavailable work
     * remains in the ring; there is no flush, completion wait, or reuse of an
     * object whose prior measurement is still in flight. */
    while(query_pending_count)
    {
        unsigned index = query_pending[query_pending_head];
        gpu_query_pair *pair = &query_pairs[index];
        GLint begin_ready = 0, end_ready = 0;
        uint64_t begin_ns = UINT64_MAX, end_ns = UINT64_MAX;
        query_available(pair->begin, GL_QUERY_RESULT_AVAILABLE, &begin_ready);
        query_available(pair->end, GL_QUERY_RESULT_AVAILABLE, &end_ready);
        if(!begin_ready || !end_ready)
        {
            query_stats.deferred++;
            return;
        }
        query_result(pair->begin, GL_QUERY_RESULT, &begin_ns);
        query_result(pair->end, GL_QUERY_RESULT, &end_ns);

        /* Availability failures leave their initialized flags false. Result
         * failures must not turn an unwritten output into a believable elapsed
         * time either. Sentinels and ordering protect the measurement without
         * consuming error flags owned by the surrounding renderer. */
        if(begin_ns == UINT64_MAX || end_ns == UINT64_MAX || end_ns < begin_ns)
        {
            gpu_query_disable("Invalid timestamp result", GL_NO_ERROR);
            return;
        }

        /* These values measure elapsed GPU command spans, including possible
         * idle time between CPU submissions. The core decides whether the
         * original frame is still reportable or must count as a late result. */
        engine_profile_gpu_result(pair->frame_id, pair->kind, end_ns - begin_ns);
        pair->state = GPU_QUERY_FREE;
        pair->token = 0;
        query_free[query_free_count++] = index;
        query_pending_head = (query_pending_head + 1) % GPU_QUERY_CAPACITY;
        query_pending_count--;
        query_stats.pending--;
        query_stats.completed++;
    }
}

static const ep_gpu_backend query_backend =
{
    gpu_query_begin, gpu_query_end, gpu_query_poll
};

/*
 * Damon V. Caskey
 * 2026-11-12
 * 2026-11-13 - Present optional timing capabilities as labeled fields.
 * Enable optional timestamp pairs only when the current desktop context
 * supplies a complete 64-bit timer-query implementation.
 */
static void gpu_query_init(void)
{
    const char *setting = getenv("OPENBOR_PROFILE_GPU");
    const char *version;
    GLuint ids[GPU_QUERY_CAPACITY * 2];
    GLint counter_bits = 0;
    int major = 0, minor = 0;
    unsigned index;
    GLenum error;

    /* CPU profiling and native drawing remain independent of timer support.
     * GL 2.1 contexts without ARB_timer_query simply report an unsupported
     * optional measurement path, retaining all ordinary rendering behavior. */
    memset(&query_stats, 0, sizeof(query_stats));
    memset(query_pairs, 0, sizeof(query_pairs));
    query_free_count = query_pending_head = query_pending_count = 0;
    query_objects_created = 0;
    engine_profile_set_gpu_backend(NULL);
    if(!engine_profile_enabled() || (setting && !strcmp(setting, "0")))
    {
        engine_profile_log("GPU Timing\n"
                           "\tStatus:                            Disabled\n"
                           "\tReason:                            %s",
                           engine_profile_enabled() ? "OPENBOR_PROFILE_GPU=0" : "OPENBOR_PROFILE=0");
        return;
    }
#if defined(OPENBOR_GLES)
    /* Timestamp queries are a desktop diagnostic. GLES rendering remains
     * fully available without assuming a timer extension or ignoring its
     * disjoint-clock rules. CPU profiling retains all ordinary counters. */
    engine_profile_log("GPU Timing\n"
                       "\tStatus:                            Unavailable\n"
                       "\tReason:                            GLES timestamp profiling is not enabled");
    return;
#endif
    version = (const char *)glGetString(GL_VERSION);
    if(version)
    {
        sscanf(version, "%d.%d", &major, &minor);
    }
    if(!(major > 3 || (major == 3 && minor >= 3)) &&
       !SDL_GL_ExtensionSupported("GL_ARB_timer_query"))
    {
        engine_profile_log("GPU Timing\n"
                           "\tStatus:                            Unavailable\n"
                           "\tReason:                            OpenGL 3.3 or GL_ARB_timer_query is required");
        return;
    }

    /* Resolve optional symbols separately from mandatory drawing functions.
     * Missing timer entry points must never disable the native renderer. */
    query_generate = (gpu_query_generate_fn)SDL_GL_GetProcAddress("glGenQueries");
    query_delete = (gpu_query_delete_fn)SDL_GL_GetProcAddress("glDeleteQueries");
    query_counter = (gpu_query_counter_fn)SDL_GL_GetProcAddress("glQueryCounter");
    query_info = (gpu_query_info_fn)SDL_GL_GetProcAddress("glGetQueryiv");
    query_available = (gpu_query_available_fn)SDL_GL_GetProcAddress("glGetQueryObjectiv");
    query_result = (gpu_query_result_fn)SDL_GL_GetProcAddress("glGetQueryObjectui64v");
    if(!query_generate || !query_delete || !query_counter || !query_info ||
       !query_available || !query_result)
    {
        engine_profile_log("GPU Timing\n"
                           "\tStatus:                            Unavailable\n"
                           "\tReason:                            Required timer functions are missing");
        return;
    }
    query_info(GL_TIMESTAMP, GL_QUERY_COUNTER_BITS, &counter_bits);
    error = glGetError();
    if(error != GL_NO_ERROR || counter_bits != 64)
    {
        engine_profile_log("GPU Timing\n"
                           "\tStatus:                            Unavailable\n"
                           "\tReason:                            Usable 64-bit timestamp counter required\n"
                           "\tReported counter width:            %d bits\n"
                           "\tOpenGL error:                      %u",
                           counter_bits, (unsigned)error);
        return;
    }
    query_stats.supported = 1;

    /* Allocate a bounded pool once per context. Query storage can stay busy
     * across several frames; exhaustion drops samples rather than delaying
     * drawing. Generations intentionally survive this initialization. */
    memset(ids, 0, sizeof(ids));
    query_generate(GPU_QUERY_CAPACITY * 2, ids);
    error = glGetError();
    if(error != GL_NO_ERROR)
    {
        query_delete(GPU_QUERY_CAPACITY * 2, ids);
        gpu_query_disable("GPU timer allocation failed", error);
        return;
    }
    for(index = 0; index < GPU_QUERY_CAPACITY; index++)
    {
        query_pairs[index].begin = ids[index * 2];
        query_pairs[index].end = ids[index * 2 + 1];
        query_free[index] = GPU_QUERY_CAPACITY - index - 1;
    }
    query_free_count = GPU_QUERY_CAPACITY;
    query_objects_created = 1;
    query_stats.enabled = 1;
    engine_profile_set_gpu_backend(&query_backend);
    engine_profile_log("GPU Timing\n"
                       "\tStatus:                            Enabled\n"
                       "\tSupported:                         Yes\n"
                       "\tTimestamp counter:                 64 bits\n"
                       "\tQuery capacity:                    %d pairs\n"
                       "\tMeasurement:                       Elapsed GPU command span\n"
                       "\tGPU idle time:                     May be included in elapsed time\n"
                       "\tResult collection:                 Nonblocking",
                       GPU_QUERY_CAPACITY);
}

/*
 * Damon V. Caskey
 * 2026-11-12
 * 2026-11-13 - Put each lifecycle counter on its own labeled line.
 * Release optional query objects while their context still exists, abandoning
 * unavailable samples rather than forcing completion during a mode change.
 */
static void gpu_query_shutdown(void)
{
    GLuint ids[GPU_QUERY_CAPACITY * 2];
    unsigned index;

    /* Accept any results already ready, then detach callbacks before deleting
     * names. Pending/open handles are invalidated; a future context receives
     * fresh tokens even if the driver happens to recycle the same GL names. */
    gpu_query_poll();
    engine_profile_set_gpu_backend(NULL);
    query_stats.enabled = 0;
    query_stats.abandoned += query_stats.pending;
    if(query_objects_created)
    {
        for(index = 0; index < GPU_QUERY_CAPACITY; index++)
        {
            ids[index * 2] = query_pairs[index].begin;
            ids[index * 2 + 1] = query_pairs[index].end;
        }
        query_delete(GPU_QUERY_CAPACITY * 2, ids);
    }
    if(query_stats.supported)
    {
        engine_profile_log("GPU Timing - Shutdown\n"
                           "\tQueries issued:                    %" PRIu64 "\n"
                           "\tQueries completed:                 %" PRIu64 "\n"
                           "\tQueries dropped:                   %" PRIu64 "\n"
                           "\tDeferred polls:                    %" PRIu64 "\n"
                           "\tErrors:                            %" PRIu64 "\n"
                           "\tQueries abandoned:                 %" PRIu64,
                           query_stats.issued, query_stats.completed, query_stats.dropped,
                           query_stats.deferred, query_stats.errors, query_stats.abandoned);
    }
    memset(query_pairs, 0, sizeof(query_pairs));
    query_free_count = query_pending_head = query_pending_count = 0;
    query_objects_created = 0;
    query_stats.pending = 0;
}

/*
 * Damon V. Caskey
 * 2026-11-12
 * Report an unrecoverable error after a GPU operation has begun. Retrying
 * the operation in software after partial drawing would blend it twice.
 */
static void gpu_fatal(const char *operation)
{
    engine_profile_log("kind=renderer state=fatal operation=\"%s\"", operation);
    fprintf(stderr, "GPU renderer: %s failed; refusing to use stale image data.\n", operation);
    abort();
}

/*
 * Damon V. Caskey
 * 2026-11-12
 * 2026-11-13 - Report every missing required entry point in the startup log.
 * 2026-11-14 - Require buffered geometry and explicit vertex attributes.
 * Obtain shader/FBO entry points from SDL's current context. EXT FBO names
 * retain support for the engine's existing desktop compatibility context.
 */
static int gpu_load_functions(void)
{
    int available = 1;
    /* Resolve the complete dispatch set before registering the backend.
     * Missing entry points leave native RGB32 drawing unavailable. */
#define GPU_LOAD(name, type) \
    do \
    { \
        gpu_##name = (type)SDL_GL_GetProcAddress("gl" #name); \
        if(!gpu_##name) \
        { \
            gpu_log("WARNING: Required OpenGL entry point gl" #name " is missing."); \
            available = 0; \
        } \
    } while(0)
#define GPU_LOAD_FBO(name, type) \
    do \
    { \
        gpu_##name = (type)SDL_GL_GetProcAddress("gl" #name); \
        if(!gpu_##name) \
        { \
            gpu_##name = (type)SDL_GL_GetProcAddress("gl" #name "EXT"); \
        } \
        if(!gpu_##name) \
        { \
            gpu_log("WARNING: Required OpenGL entry point gl" #name " is missing (including its EXT alternative)."); \
            available = 0; \
        } \
    } while(0)
    GPU_LOAD_FBO(GenFramebuffers, PFNGLGENFRAMEBUFFERSPROC);
    GPU_LOAD_FBO(BindFramebuffer, PFNGLBINDFRAMEBUFFERPROC);
    GPU_LOAD_FBO(FramebufferTexture2D, PFNGLFRAMEBUFFERTEXTURE2DPROC);
    GPU_LOAD_FBO(CheckFramebufferStatus, PFNGLCHECKFRAMEBUFFERSTATUSPROC);
    GPU_LOAD_FBO(DeleteFramebuffers, PFNGLDELETEFRAMEBUFFERSPROC);
    GPU_LOAD_FBO(GenRenderbuffers, PFNGLGENRENDERBUFFERSPROC);
    GPU_LOAD_FBO(BindRenderbuffer, PFNGLBINDRENDERBUFFERPROC);
    GPU_LOAD_FBO(RenderbufferStorage, PFNGLRENDERBUFFERSTORAGEPROC);
    GPU_LOAD_FBO(FramebufferRenderbuffer, PFNGLFRAMEBUFFERRENDERBUFFERPROC);
    GPU_LOAD_FBO(DeleteRenderbuffers, PFNGLDELETERENDERBUFFERSPROC);
    GPU_LOAD(DepthFunc, gpu_depth_func_fn);
    GPU_LOAD(DepthMask, gpu_depth_mask_fn);
#if defined(OPENBOR_GLES)
    GPU_LOAD(ClearDepthf, gpu_clear_depth_fn);
#else
    GPU_LOAD(ClearDepth, gpu_clear_depth_fn);
#endif
    GPU_LOAD(CreateShader, PFNGLCREATESHADERPROC);
    GPU_LOAD(ShaderSource, PFNGLSHADERSOURCEPROC);
    GPU_LOAD(CompileShader, PFNGLCOMPILESHADERPROC);
    GPU_LOAD(GetShaderiv, PFNGLGETSHADERIVPROC);
    GPU_LOAD(GetShaderInfoLog, PFNGLGETSHADERINFOLOGPROC);
    GPU_LOAD(DeleteShader, PFNGLDELETESHADERPROC);
    GPU_LOAD(CreateProgram, PFNGLCREATEPROGRAMPROC);
    GPU_LOAD(AttachShader, PFNGLATTACHSHADERPROC);
    GPU_LOAD(LinkProgram, PFNGLLINKPROGRAMPROC);
    GPU_LOAD(GetProgramiv, PFNGLGETPROGRAMIVPROC);
    GPU_LOAD(GetProgramInfoLog, PFNGLGETPROGRAMINFOLOGPROC);
    GPU_LOAD(UseProgram, PFNGLUSEPROGRAMPROC);
    GPU_LOAD(DeleteProgram, PFNGLDELETEPROGRAMPROC);
    GPU_LOAD(GetUniformLocation, PFNGLGETUNIFORMLOCATIONPROC);
    GPU_LOAD(Uniform1i, PFNGLUNIFORM1IPROC);
    GPU_LOAD(Uniform1f, PFNGLUNIFORM1FPROC);
    GPU_LOAD(Uniform2f, PFNGLUNIFORM2FPROC);
    GPU_LOAD(Uniform3f, PFNGLUNIFORM3FPROC);
    GPU_LOAD(ActiveTexture, PFNGLACTIVETEXTUREPROC);
    GPU_LOAD(GenBuffers, PFNGLGENBUFFERSPROC);
    GPU_LOAD(BindBuffer, PFNGLBINDBUFFERPROC);
    GPU_LOAD(BufferData, PFNGLBUFFERDATAPROC);
    GPU_LOAD(BufferSubData, PFNGLBUFFERSUBDATAPROC);
    GPU_LOAD(DeleteBuffers, PFNGLDELETEBUFFERSPROC);
    GPU_LOAD(BindAttribLocation, PFNGLBINDATTRIBLOCATIONPROC);
    GPU_LOAD(EnableVertexAttribArray, PFNGLENABLEVERTEXATTRIBARRAYPROC);
    GPU_LOAD(DisableVertexAttribArray, PFNGLDISABLEVERTEXATTRIBARRAYPROC);
    GPU_LOAD(VertexAttribPointer, PFNGLVERTEXATTRIBPOINTERPROC);
    GPU_LOAD(DrawElements, gpu_draw_elements_fn);
#undef GPU_LOAD_FBO
#undef GPU_LOAD
    return available;
}

/*
 * Damon V. Caskey
 * 2026-11-12
 * 2026-11-13 - Select optional affine arithmetic without raising legacy limits.
 * 2026-11-14 - Select color rules independently from optional affine support.
 * 2026-11-14 - Select exact legacy shear independently from other features.
 * 2026-11-15 - Select water sampling and compact plane maps independently.
 * Compile one scene shader, preserving the driver's diagnostic on failure.
 */
static GLuint gpu_compile_shader(GLenum type, const char *source)
{
    GLuint shader = gpu_CreateShader(type);
    GLint success = 0;
    char message[4096], defines[512];
    const char *parts[2];
    if(!shader)
    {
        gpu_log("WARNING: %s %s shader allocation failed.", affine_supported ? "affine" : "material",
                type == GL_VERTEX_SHADER ? "vertex" : "fragment");
        return 0;
    }

    /* Both APIs compile the same equations. Only language declarations change;
     * GLES3 supplies explicit high precision and fragment output semantics. */
#if defined(OPENBOR_GLES)
    snprintf(defines, sizeof(defines),
             "#version 300 es\nprecision highp float;\nprecision highp int;\nprecision highp sampler2D;\n"
             "%s#define texture2D texture\n"
             "#define GPU_AFFINE %d\n#define GPU_COLOR_RULES %d\n#define GPU_SHEAR %d\n#define GPU_WATER %d\n#define GPU_PLANE %d\n#define GPU_DRAW_DEPTH %d\n",
             type == GL_VERTEX_SHADER ? "#define attribute in\n#define varying out\n" :
             "#define varying in\nout highp vec4 openborFragment;\n#define gl_FragColor openborFragment\n",
             affine_supported, color_rules_supported, shear_supported,
             water_supported, plane_supported, compiling_depth_material);
#else
    snprintf(defines, sizeof(defines), "#version 120\n#define GPU_AFFINE %d\n#define GPU_COLOR_RULES %d\n#define GPU_SHEAR %d\n#define GPU_WATER %d\n#define GPU_PLANE %d\n#define GPU_DRAW_DEPTH %d\n",
             affine_supported, color_rules_supported, shear_supported,
             water_supported, plane_supported, compiling_depth_material);
#endif
    parts[0] = defines;
    parts[1] = strchr(source, '\n') + 1;
    gpu_ShaderSource(shader, 2, parts, NULL);
    gpu_CompileShader(shader);
    gpu_GetShaderiv(shader, GL_COMPILE_STATUS, &success);
    if(!success)
    {
        /* Keep the driver's explanation before releasing the failed object,
         * so startup can report why this native shader variant is unusable. */
        message[0] = '\0';
        gpu_GetShaderInfoLog(shader, sizeof(message), NULL, message);
        message[sizeof(message) - 1] = '\0';
        gpu_log("WARNING: %s %s shader compilation failed.",
                affine_supported ? "affine" : "material",
                type == GL_VERTEX_SHADER ? "vertex" : "fragment");
        gpu_log("\tDriver diagnostic:\n%s", message[0] ? message : "not provided");
        fprintf(stderr, "GPU renderer shader: %s\n", message);
        gpu_DeleteShader(shader);
        return 0;
    }
    return shader;
}

/*
 * Damon V. Caskey
 * 2026-11-12
 * Forget context-local GL assumptions before another rendering owner takes
 * control, or after resource destruction/recovery makes those values uncertain.
 */
void gpu_gl_invalidate_state(void)
{
    /* No GL queries or synchronization are needed. The next native operation
     * restores each required value, including the private program's uniforms. */
    memset(&gl_state, 0, sizeof(gl_state));
}

/*
 * Damon V. Caskey
 * 2026-11-14
 * Bind the compact vertex stream and its fixed attribute layout once per
 * ownership period. Explicit shader locations keep the layout suitable for
 * desktop GL and a future GLES backend.
 */
static void gpu_bind_geometry(void)
{
    if(gl_state.geometry_valid)
    {
        stats.state_reuses += GPU_GEOMETRY_STATE_CALLS;
        return;
    }
    gpu_BindBuffer(GL_ARRAY_BUFFER, vertex_buffer_object);
    gpu_BindBuffer(GL_ELEMENT_ARRAY_BUFFER, index_buffer_object);
    gpu_EnableVertexAttribArray(GPU_POSITION_ATTRIBUTE);
    gpu_EnableVertexAttribArray(GPU_TEXCOORD_ATTRIBUTE);
    /* External owners may leave the optional depth attribute enabled. Curve
     * uploads enable it explicitly after restoring this common layout. */
    gpu_DisableVertexAttribArray(GPU_CURVE_DEPTH_ATTRIBUTE);
    gpu_VertexAttribPointer(GPU_POSITION_ATTRIBUTE, 2, GL_FLOAT, GL_FALSE,
                            sizeof(gpu_vertex), (const void *)offsetof(gpu_vertex, x));
    gpu_VertexAttribPointer(GPU_TEXCOORD_ATTRIBUTE, 2, GL_FLOAT, GL_FALSE,
                            sizeof(gpu_vertex), (const void *)offsetof(gpu_vertex, u));
    gl_state.geometry_valid = 1;
    stats.state_changes += GPU_GEOMETRY_STATE_CALLS;
}

/*
 * Damon V. Caskey
 * 2026-11-14
 * Reject an incomplete buffer update before drawing. Discard capacity claims
 * so a later attempt rebuilds both stores instead of trusting failed storage.
 */
static int gpu_geometry_failure(void)
{
    stream_capacity = index_capacity = stream_cursor = 0;
    native_failure = EP_FALLBACK_RESOURCE;
    gpu_gl_invalidate_state();
    while(glGetError() != GL_NO_ERROR)
    {
        /* Consume allocation/update errors before returning the rejection. */
    }
    return 0;
}

/*
 * Damon V. Caskey
 * 2026-11-14
 * Allocate reusable vertex storage and ordered quad-to-triangle indices.
 * Grow only for a draw larger than the retained stream; ordinary draws append.
 */
static int gpu_reserve_geometry(size_t required)
{
    size_t capacity = stream_capacity ? stream_capacity : GPU_STREAM_INITIAL_QUADS;
    size_t quad;
    GLuint *indices;
    const size_t maximum = (size_t)INT_MAX / 6;

    /* Bound draw counts, vertex indices, and signed GL byte offsets before
     * multiplying. Four vertices per quad fit GLuint under this count limit. */
    if(required > maximum)
    {
        return gpu_geometry_failure();
    }
    while(capacity < required)
    {
        capacity = capacity > maximum / 2 ? required : capacity * 2;
    }
    if(capacity > (size_t)PTRDIFF_MAX / (4 * sizeof(gpu_vertex)) ||
       capacity > (size_t)PTRDIFF_MAX / (6 * sizeof(GLuint)))
    {
        return gpu_geometry_failure();
    }
    if(!vertex_buffer_object || !index_buffer_object)
    {
        if(!vertex_buffer_object) gpu_GenBuffers(1, &vertex_buffer_object);
        if(!index_buffer_object) gpu_GenBuffers(1, &index_buffer_object);
        if(!vertex_buffer_object || !index_buffer_object || glGetError() != GL_NO_ERROR)
        {
            return gpu_geometry_failure();
        }
    }
    gpu_bind_geometry();

    /* New storage lets earlier queued draws retain their previous contents.
     * No explicit GPU wait or overwrite of an in-use vertex range is needed. */
    if(stream_capacity < capacity)
    {
        gpu_BufferData(GL_ARRAY_BUFFER, (GLsizeiptr)(capacity * 4 * sizeof(gpu_vertex)),
                       NULL, GL_STREAM_DRAW);
        if(glGetError() != GL_NO_ERROR) return gpu_geometry_failure();
        stream_capacity = capacity;
        stream_cursor = 0;
    }
    if(index_capacity < capacity)
    {
        indices = (GLuint *)malloc(capacity * 6 * sizeof(*indices));
        if(!indices) return gpu_geometry_failure();
        /* Shared diagonals belong to exactly one triangle. Preserve each
         * quad's perimeter order and the original order between quads. */
        for(quad = 0; quad < capacity; ++quad)
        {
            GLuint vertex = (GLuint)(quad * 4);
            indices[quad * 6] = vertex;
            indices[quad * 6 + 1] = vertex + 1;
            indices[quad * 6 + 2] = vertex + 2;
            indices[quad * 6 + 3] = vertex;
            indices[quad * 6 + 4] = vertex + 2;
            indices[quad * 6 + 5] = vertex + 3;
        }
        gpu_BufferData(GL_ELEMENT_ARRAY_BUFFER, (GLsizeiptr)(capacity * 6 * sizeof(*indices)),
                       indices, GL_STATIC_DRAW);
        free(indices);
        if(glGetError() != GL_NO_ERROR) return gpu_geometry_failure();
        index_capacity = capacity;
    }
    return 1;
}

/*
 * Damon V. Caskey
 * 2026-11-14
 * Append one draw's vertices before any destination write. Reaching the end
 * orphans the stream, retaining queued draws without a per-draw allocation.
 */
static int gpu_upload_geometry(size_t *first_quad)
{
    if(!gpu_reserve_geometry(quad_count)) return 0;
    if(quad_count > stream_capacity - stream_cursor)
    {
        gpu_BufferData(GL_ARRAY_BUFFER, (GLsizeiptr)(stream_capacity * 4 * sizeof(gpu_vertex)),
                       NULL, GL_STREAM_DRAW);
        if(glGetError() != GL_NO_ERROR) return gpu_geometry_failure();
        stream_cursor = 0;
    }
    gpu_BufferSubData(GL_ARRAY_BUFFER, (GLintptr)(stream_cursor * 4 * sizeof(gpu_vertex)),
                      (GLsizeiptr)(quad_count * 4 * sizeof(gpu_vertex)), vertex_buffer);
    if(glGetError() != GL_NO_ERROR) return gpu_geometry_failure();
    *first_quad = stream_cursor;
    stream_cursor += quad_count;
    return 1;
}

/* Damon V. Caskey - 2026-11-20
 * Curves add homogeneous depth without enlarging ordinary 16-byte vertices.
 * The auxiliary stream shares the existing indexed vertex offsets. */
static int gpu_upload_curve_depth(size_t first_quad, const float *weights)
{
    if(!curve_depth_buffer) gpu_GenBuffers(1, &curve_depth_buffer);
    if(!curve_depth_buffer) return gpu_geometry_failure();
    gpu_BindBuffer(GL_ARRAY_BUFFER, curve_depth_buffer);
    if(curve_depth_gpu_capacity < stream_capacity || first_quad == 0)
    {
        gpu_BufferData(GL_ARRAY_BUFFER, (GLsizeiptr)(stream_capacity * 4 * sizeof(float)),
                       NULL, GL_STREAM_DRAW);
        curve_depth_gpu_capacity = stream_capacity;
    }
    gpu_BufferSubData(GL_ARRAY_BUFFER, (GLintptr)(first_quad * 4 * sizeof(float)),
                      (GLsizeiptr)(quad_count * 4 * sizeof(float)), weights);
    gpu_EnableVertexAttribArray(GPU_CURVE_DEPTH_ATTRIBUTE);
    gpu_VertexAttribPointer(GPU_CURVE_DEPTH_ATTRIBUTE, 1, GL_FLOAT, GL_FALSE,
                            sizeof(float), (const void *)0);
    gpu_BindBuffer(GL_ARRAY_BUFFER, vertex_buffer_object);
    if(glGetError() != GL_NO_ERROR)
    {
        gpu_DisableVertexAttribArray(GPU_CURVE_DEPTH_ATTRIBUTE);
        curve_depth_gpu_capacity = 0;
        return gpu_geometry_failure();
    }
    stats.curve_depth_upload_bytes += quad_count * 4 * sizeof(float);
    return 1;
}

/*
 * Damon V. Caskey
 * 2026-11-14
 * Release partially initialized or live geometry buffers while their context
 * exists, clearing array state before names can be reused by another owner.
 */
static void gpu_release_geometry(void)
{
    gpu_clear_curve_cache();
    if(curve_depth_buffer)
    {
        gpu_DisableVertexAttribArray(GPU_CURVE_DEPTH_ATTRIBUTE);
        gpu_DeleteBuffers(1, &curve_depth_buffer);
        curve_depth_buffer = 0;
    }
    if(vertex_buffer_object || index_buffer_object)
    {
        gpu_DisableVertexAttribArray(GPU_POSITION_ATTRIBUTE);
        gpu_DisableVertexAttribArray(GPU_TEXCOORD_ATTRIBUTE);
        gpu_BindBuffer(GL_ARRAY_BUFFER, 0);
        gpu_BindBuffer(GL_ELEMENT_ARRAY_BUFFER, 0);
        if(vertex_buffer_object) gpu_DeleteBuffers(1, &vertex_buffer_object);
        if(index_buffer_object) gpu_DeleteBuffers(1, &index_buffer_object);
    }
    vertex_buffer_object = index_buffer_object = 0;
    stream_capacity = index_capacity = stream_cursor = 0;
    gl_state.geometry_valid = 0;
}

/*
 * Damon V. Caskey
 * 2026-11-12
 * Select a texture unit only when it differs from the known active unit.
 */
static void gpu_select_texture_unit(int unit)
{
    if(gl_state.active_unit_valid && gl_state.active_unit == unit)
    {
        stats.state_reuses++;
        return;
    }
    gpu_ActiveTexture(GL_TEXTURE0 + unit);
    gl_state.active_unit = unit;
    gl_state.active_unit_valid = 1;
    stats.state_changes++;
}

/*
 * Damon V. Caskey
 * 2026-11-12
 * Establish a sampler binding without disturbing the active unit on a hit.
 * Texture edits use gpu_edit_texture() because they also require an active unit.
 */
static void gpu_bind_texture(int unit, GLuint texture)
{
    unsigned bit = 1u << unit;
    if((gl_state.texture_valid & bit) && gl_state.textures[unit] == texture)
    {
        stats.state_reuses++;
        return;
    }

    /* Sampling does not depend on the current active unit. Only a changed
     * binding needs to select that unit before issuing its GL call. */
    gpu_select_texture_unit(unit);
    glBindTexture(GL_TEXTURE_2D, texture);
    gl_state.textures[unit] = texture;
    gl_state.texture_valid |= bit;
    stats.state_changes++;
}

/*
 * Damon V. Caskey
 * 2026-11-12
 * Select both the active unit and texture for allocation, upload, or copying.
 */
static void gpu_edit_texture(int unit, GLuint texture)
{
    /* A cached binding does not imply that its unit remains active. Uploads
     * and texture-copy commands always operate on the currently active unit. */
    gpu_select_texture_unit(unit);
    gpu_bind_texture(unit, texture);
}

/*
 * Damon V. Caskey
 * 2026-11-12
 * Share framebuffer tracking across drawing, allocation, copies and readbacks.
 */
static void gpu_bind_framebuffer(GLuint framebuffer)
{
    if(gl_state.framebuffer_valid && gl_state.framebuffer == framebuffer)
    {
        stats.state_reuses++;
        return;
    }
    gpu_BindFramebuffer(GL_FRAMEBUFFER, framebuffer);
    gl_state.framebuffer = framebuffer;
    gl_state.framebuffer_valid = 1;
    stats.state_changes++;
}

/*
 * Damon V. Caskey
 * 2026-11-12
 * Restore the private scene program only when its current binding is unknown
 * or different. External program changes invalidate this shared assumption.
 */
static void gpu_use_program(GLuint selected)
{
    if(gl_state.program_valid && gl_state.program == selected)
    {
        stats.state_reuses++;
        return;
    }
    /* Material uniforms belong to the selected program. */
    memset(&gl_state.material, 0, sizeof(gl_state.material));
    gpu_UseProgram(selected);
    gl_state.program = selected;
    gl_state.program_valid = 1;
    stats.state_changes++;
}

/*
 * Damon V. Caskey
 * 2026-11-12
 * Set the native target's zero-origin viewport only when its dimensions change.
 */
static void gpu_set_viewport(int width, int height)
{
    if(gl_state.viewport_valid && gl_state.viewport_width == width &&
       gl_state.viewport_height == height)
    {
        stats.state_reuses++;
        return;
    }
    glViewport(0, 0, width, height);
    gl_state.viewport_width = width;
    gl_state.viewport_height = height;
    gl_state.viewport_valid = 1;
    stats.state_changes++;
}

/*
 * Damon V. Caskey
 * 2026-11-12
 * Track scissor enable separately from its rectangle so clears and draws can
 * alternate without invalidating unrelated material or raster state.
 */
static void gpu_set_scissor_enabled(int enabled)
{
    if(gl_state.scissor_enabled_valid && gl_state.scissor_enabled == enabled)
    {
        stats.state_reuses++;
        return;
    }
    if(enabled)
    {
        glEnable(GL_SCISSOR_TEST);
    }
    else
    {
        glDisable(GL_SCISSOR_TEST);
    }
    gl_state.scissor_enabled = enabled;
    gl_state.scissor_enabled_valid = 1;
    stats.state_changes++;
}

/*
 * Damon V. Caskey
 * 2026-11-12
 * Preserve exact per-draw clipping while avoiding an identical scissor call.
 */
static void gpu_set_scissor_rectangle(const int rectangle[4])
{
    if(gl_state.scissor_rectangle_valid &&
       memcmp(gl_state.scissor_rectangle, rectangle, sizeof(gl_state.scissor_rectangle)) == 0)
    {
        stats.state_reuses++;
        return;
    }
    glScissor(rectangle[0], rectangle[1], rectangle[2], rectangle[3]);
    memcpy(gl_state.scissor_rectangle, rectangle, sizeof(gl_state.scissor_rectangle));
    gl_state.scissor_rectangle_valid = 1;
    stats.state_changes++;
}

/*
 * Damon V. Caskey
 * 2026-11-12
 * Restore the scene's fixed raster policy once per ownership period. Shader
 * composition owns blending; culling and legacy tests stay disabled.
 */
/* Keep depth writes independent from the material's ordinary raster state.
 * Transparent fragments still test existing depth while leaving it intact. */
static void gpu_set_depth_raster(int enabled, int write)
{
    if(!gl_state.depth_valid || gl_state.depth_enabled != enabled)
    {
        if(enabled) glEnable(GL_DEPTH_TEST); else glDisable(GL_DEPTH_TEST);
        gpu_DepthFunc(GL_LEQUAL);
        gl_state.depth_enabled = enabled;
        stats.state_changes += 2;
    }
    if(!gl_state.depth_valid || gl_state.depth_write != write)
    {
        gpu_DepthMask(write ? GL_TRUE : GL_FALSE);
        gl_state.depth_write = write;
        ++stats.state_changes;
    }
    gl_state.depth_valid = 1;
}

static void gpu_set_draw_raster(int depth)
{
    if(gl_state.raster_valid)
    {
        stats.state_reuses += GPU_FIXED_RASTER_CALLS - 1;
    }
    else
    {
        glDisable(GL_BLEND);
        glDisable(GL_CULL_FACE);
#if !defined(OPENBOR_GLES)
        glDisable(GL_ALPHA_TEST);
#endif
        glDisable(GL_STENCIL_TEST);
        glDisable(GL_DITHER);
        gl_state.raster_valid = 1;
        stats.state_changes += GPU_FIXED_RASTER_CALLS - 1;
    }
    gpu_set_depth_raster(depth, depth);
}
/*
 * Damon V. Caskey
 * 2026-11-12
 * Enable complete color writes for both clear and draw operations without
 * incorrectly marking the rest of the native raster configuration as known.
 */
static void gpu_set_color_mask(void)
{
    if(gl_state.color_mask_valid)
    {
        stats.state_reuses++;
        return;
    }
    glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    gl_state.color_mask_valid = 1;
    stats.state_changes++;
}

/*
 * Damon V. Caskey
 * 2026-11-12
 * Retain the native opaque-black clear color independently of draw state.
 */
static void gpu_set_clear_color(void)
{
    if(gl_state.clear_color_valid)
    {
        stats.state_reuses++;
        return;
    }
    glClearColor(0.0f, 0.0f, 0.0f, 1.0f);
    gl_state.clear_color_valid = 1;
    stats.state_changes++;
}

/*
 * Damon V. Caskey
 * 2026-11-12
 * Update a scalar integer material value only when its exact value changes.
 */
static void gpu_uniform_integer(GLint location, gpu_uniform_value *cached, GLint value)
{
    if(cached->valid && cached->integer == value)
    {
        stats.state_reuses++;
        return;
    }
    gpu_Uniform1i(location, value);
    cached->integer = value;
    cached->valid = 1;
    stats.state_changes++;
}

/*
 * Damon V. Caskey
 * 2026-11-12
 * Update a scalar floating-point material value without approximating equality.
 */
static void gpu_uniform_float(GLint location, gpu_uniform_value *cached, GLfloat value)
{
    if(cached->valid && cached->vector[0] == value)
    {
        stats.state_reuses++;
        return;
    }
    gpu_Uniform1f(location, value);
    cached->vector[0] = value;
    cached->valid = 1;
    stats.state_changes++;
}

/*
 * Damon V. Caskey
 * 2026-11-12
 * Update both dimensions together when a source or target size changes.
 */
static void gpu_uniform_pair(GLint location, gpu_uniform_value *cached, GLfloat x, GLfloat y)
{
    if(cached->valid && cached->vector[0] == x && cached->vector[1] == y)
    {
        stats.state_reuses++;
        return;
    }
    gpu_Uniform2f(location, x, y);
    cached->vector[0] = x;
    cached->vector[1] = y;
    cached->valid = 1;
    stats.state_changes++;
}

/*
 * Damon V. Caskey
 * 2026-11-12
 * Keep independent channel values exact while reusing an unchanged vector.
 */
static void gpu_uniform_vector(GLint location, gpu_uniform_value *cached,
                               GLfloat x, GLfloat y, GLfloat z)
{
    if(cached->valid && cached->vector[0] == x && cached->vector[1] == y && cached->vector[2] == z)
    {
        stats.state_reuses++;
        return;
    }
    gpu_Uniform3f(location, x, y, z);
    cached->vector[0] = x;
    cached->vector[1] = y;
    cached->vector[2] = z;
    cached->valid = 1;
    stats.state_changes++;
}

/*
 * Damon V. Caskey
 * 2026-11-12
 * Allocate a reusable texture with tightly packed rows and no mipmaps.
 */
static GLuint gpu_new_texture(int width, int height, GLenum internal_format,
                              GLenum format, GLenum type, const void *pixels)
{
    GLuint texture = 0;
    ep_scope upload_scope = engine_profile_span_begin();
    glGenTextures(1, &texture);
    gpu_edit_texture(0, texture);
    /* Texture sampling belongs to the object, not the active binding. Set
     * it once; the presenter must restore NEAREST after borrowing a target. */
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    glPixelStorei(GL_UNPACK_ROW_LENGTH, 0);
    glPixelStorei(GL_UNPACK_SKIP_ROWS, 0);
    glPixelStorei(GL_UNPACK_SKIP_PIXELS, 0);
    glTexImage2D(GL_TEXTURE_2D, 0, internal_format, width, height, 0, format, type, pixels);
    if(glGetError() != GL_NO_ERROR)
    {
        engine_profile_span_end(upload_scope, EP_SPAN_UPLOAD);
        native_failure = EP_FALLBACK_RESOURCE;
        gpu_gl_invalidate_state();
        glDeleteTextures(1, &texture);
        return 0;
    }
    engine_profile_span_end(upload_scope, EP_SPAN_UPLOAD);

    /* Null input allocates storage without transferring CPU image pixels.
     * Count initial sprite uploads separately from later screen refreshes;
     * both contribute to the same image-transfer total and byte measure. */
    if(pixels)
    {
        engine_profile_count(EP_COUNT_IMAGE_UPLOADS, 1);
        engine_profile_count(EP_COUNT_IMAGE_UPLOAD_BYTES,
                             (uint64_t)width * height * (format == GPU_INDEX_FORMAT ? 1 : 4));
    }
    return texture;
}

/*
 * Damon V. Caskey
 * 2026-11-15
 * Verify floating row textures by allocating the actual sampled format.
 * Missing support only retains native row geometry; ordinary drawing stays
 * available and sine-water sampling does not depend on this texture format.
 */
static int gpu_probe_plane_texture(void)
{
    GLuint texture = gpu_new_texture(1, 1, GL_RGBA32F, GL_RGBA, GL_FLOAT, NULL);
    if(!texture)
    {
        gpu_log("WARNING: Floating plane-row textures unavailable; retaining CPU row geometry with native pixel rendering.");
        return 0;
    }
    gpu_gl_invalidate_state();
    glDeleteTextures(1, &texture);
    return 1;
}

/*
 * Damon V. Caskey
 * 2026-11-15
 * Release context-owned plane maps and their bounded CPU preparation cache.
 * Stored rows contain values only; no script or image allocation is retained.
 */
static void gpu_release_plane_maps(void)
{
    int slot;
    gpu_gl_invalidate_state();
    for(slot = 0; slot < GPU_PLANE_CACHE_CAPACITY; ++slot)
    {
        if(plane_maps[slot].texture)
        {
            glDeleteTextures(1, &plane_maps[slot].texture);
        }
        free(plane_maps[slot].rows);
    }
    memset(plane_maps, 0, sizeof(plane_maps));
    plane_map_clock = 0;
}

/*
 * Damon V. Caskey
 * 2026-11-15
 * Reuse the exact plane scale/source-row recurrence independently of scrolling,
 * placement and image pixels. Bound cache size and evict the least recent map;
 * allocation failure leaves native row geometry available for the same draw.
 */
static gpu_plane_map *gpu_prepare_plane_map(const gpu_transform_parameters *parameters,
                                           const s_drawmethod *method)
{
    gpu_plane_map *entry = NULL;
    gpu_plane_row *replacement;
    int slot;
    if(parameters->source_width <= 0 || parameters->source_height <= 0 ||
       parameters->source_height > GPU_PLANE_MAX_ROWS ||
       !isfinite(method->water.beginsize) || !isfinite(method->water.endsize) ||
       method->water.beginsize <= 0.0f || method->water.endsize < 0.0f)
    {
        return NULL;
    }

    /* Sixteen small keys avoid hashing raw float bytes or retaining pointers
     * to mutable drawmethods. Equality matches the recurrence's actual inputs. */
    for(slot = 0; slot < GPU_PLANE_CACHE_CAPACITY; ++slot)
    {
        gpu_plane_map *candidate = &plane_maps[slot];
        if(candidate->occupied &&
           candidate->source_width == parameters->source_width &&
           candidate->source_height == parameters->source_height &&
           candidate->begin == method->water.beginsize &&
           candidate->end == method->water.endsize &&
           candidate->perspective == (int)method->water.perspective)
        {
            candidate->last_used = ++plane_map_clock;
            ++stats.plane_map_reuses;
            engine_profile_count(EP_COUNT_PLANE_MAP_REUSES, 1);
            return candidate;
        }
        if(!entry || (!candidate->occupied && entry->occupied) ||
           (candidate->occupied == entry->occupied && candidate->last_used < entry->last_used))
        {
            entry = candidate;
        }
    }

    /* Grow before eviction so failed allocation preserves the old cache entry.
     * Each entry owns at most 16,384 rows of sixteen bytes each. */
    if(entry->capacity < (size_t)parameters->source_height)
    {
        replacement = (gpu_plane_row *)realloc(entry->rows,
                       (size_t)parameters->source_height * sizeof(*replacement));
        if(!replacement)
        {
            if(!plane_cache_warning)
            {
                plane_cache_warning = 1;
                gpu_log("WARNING: Plane row-map cache allocation failed; retaining CPU row geometry with native pixel rendering.");
            }
            return NULL;
        }
        entry->rows = replacement;
        entry->capacity = parameters->source_height;
    }
    if(entry->texture)
    {
        gpu_gl_invalidate_state();
        glDeleteTextures(1, &entry->texture);
        entry->texture = 0;
    }
    entry->source_width = parameters->source_width;
    entry->source_height = parameters->source_height;
    entry->begin = method->water.beginsize;
    entry->end = method->water.endsize;
    entry->perspective = method->water.perspective;
    entry->valid_rows = gpu_transform_prepare_plane_rows(parameters, method, entry->rows);
    entry->last_used = ++plane_map_clock;
    entry->occupied = 1;
    ++stats.plane_map_builds;
    stats.plane_rows_prepared += entry->valid_rows;
    engine_profile_count(EP_COUNT_PLANE_MAP_BUILDS, 1);
    engine_profile_count(EP_COUNT_PLANE_ROWS_PREPARED, entry->valid_rows);
    return entry;
}

/*
 * Damon V. Caskey
 * 2026-11-15
 * Upload a prepared plane map once, separate from image-pixel transfers.
 * Failure occurs before destination writes and permits native row geometry;
 * successful maps remain immutable until cache eviction or context shutdown.
 */
static int gpu_upload_plane_map(gpu_plane_map *entry)
{
    ep_scope upload_scope;
    uint64_t bytes;
    if(entry->texture)
    {
        return 1;
    }
    if(entry->valid_rows <= 0)
    {
        return 0;
    }
    entry->texture = gpu_new_texture(1, entry->valid_rows, GL_RGBA32F, GL_RGBA, GL_FLOAT, NULL);
    if(entry->texture)
    {
        upload_scope = engine_profile_span_begin();
        gpu_edit_texture(5, entry->texture);
        glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
        glPixelStorei(GL_UNPACK_ROW_LENGTH, 0);
        glPixelStorei(GL_UNPACK_SKIP_ROWS, 0);
        glPixelStorei(GL_UNPACK_SKIP_PIXELS, 0);
        glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, 1, entry->valid_rows,
                        GL_RGBA, GL_FLOAT, entry->rows);
        if(glGetError() == GL_NO_ERROR)
        {
            engine_profile_span_end(upload_scope, EP_SPAN_UPLOAD);
            bytes = (uint64_t)entry->valid_rows * sizeof(*entry->rows);
            ++stats.plane_map_uploads;
            stats.plane_map_upload_bytes += bytes;
            engine_profile_count(EP_COUNT_PLANE_MAP_UPLOADS, 1);
            engine_profile_count(EP_COUNT_PLANE_MAP_UPLOAD_BYTES, bytes);
            return 1;
        }
        engine_profile_span_end(upload_scope, EP_SPAN_UPLOAD);
        gpu_gl_invalidate_state();
        glDeleteTextures(1, &entry->texture);
        entry->texture = 0;
    }
    if(!plane_upload_warning)
    {
        plane_upload_warning = 1;
        gpu_log("WARNING: Plane row-map upload failed; retaining CPU row geometry with native pixel rendering.");
    }
    return 0;
}

/*
 * Damon V. Caskey
 * 2026-11-12
 * Hash image identity without dereferencing an allocation that may already
 * be on its destruction or re-encoding path.
 */
static size_t gpu_image_bucket(const void *owner)
{
    uintptr_t value = (uintptr_t)owner;
    return ((value >> 4) ^ (value >> 14)) & (GPU_CACHE_BUCKETS - 1);
}

/*
 * Damon V. Caskey
 * 2026-11-12
 * Find a cached GPU resource by stable CPU object identity and object kind.
 */
static gpu_image *gpu_find_image(const void *owner, int sprite)
{
    gpu_image *image;
    for(image = image_cache[gpu_image_bucket(owner)]; image; image = image->next)
    {
        if(image->owner == owner && image->sprite == sprite)
        {
            return image;
        }
    }
    return NULL;
}

/*
 * Damon V. Caskey
 * 2026-11-12
 * Release GPU handles. OpenGL defers physical destruction until previously
 * submitted commands using those handles are complete; no CPU wait is needed.
 */
static void gpu_delete_image(gpu_image *image)
{
    /* Deleting a bound object can change GL state, and its numeric name may
     * be recycled. Forget cached assumptions before either can be observed. */
    gpu_gl_invalidate_state();
    if(depth_pass.target == image->owner) depth_pass.target = NULL;
    if(image->depth_buffer) gpu_DeleteRenderbuffers(1, &image->depth_buffer);
    if(image->framebuffer)
    {
        gpu_DeleteFramebuffers(1, &image->framebuffer);
    }
    if(image->snapshot)
    {
        glDeleteTextures(1, &image->snapshot);
    }
    if(image->texture)
    {
        glDeleteTextures(1, &image->texture);
    }
    if(image->gif_indices)
    {
        glDeleteTextures(1, &image->gif_indices);
        --stats.gif_frame_resources;
    }
    free(image);
}

/*
 * Damon V. Caskey
 * 2026-11-20
 * Drain ownerless resources only after the platform verifies this context.
 * This preserves prompt identity eviction during suspension without leaking
 * GPU allocations across repeated pause/free/resume cycles.
 */
static void gpu_release_retired_resources(void)
{
    while(retired_images)
    {
        gpu_image *entry = retired_images;
        retired_images = entry->next;
        gpu_delete_image(entry);
    }
    while(retired_movie_sources)
    {
        gpu_movie_source *entry = retired_movie_sources;
        retired_movie_sources = entry->next;
        gpu_gl_invalidate_state();
        glDeleteTextures(3, entry->texture);
        free(entry);
    }
}

/*
 * Damon V. Caskey
 * 2026-11-12
 * Detach an image before its owner address can be reused for another object.
 */
static void gpu_forget_image(const void *owner, int sprite)
{
    gpu_image **link = &image_cache[gpu_image_bucket(owner)];
    /* Evict pass identity even while its GL names must wait for a context.
     * The caller may free/reuse this owner before retirement is drained. */
    if(!sprite && depth_pass.target == owner) depth_pass.target = NULL;
    while(*link)
    {
        gpu_image *image = *link;
        if(image->owner == owner && image->sprite == sprite)
        {
            /* Updating the incoming link also handles the bucket head. The
             * remaining collision chain stays reachable after this removal. */
            SDL_GLContext owner_context = renderer_context;
            uint64_t owner_generation = renderer_generation;
            *link = image->next;
            /* Remove identity before recovery can preserve other owners.
             * The freed object never needs readback. Old numeric names must
             * not be deleted after a guard creates a replacement context. */
            if(gpu_context_ready() && renderer_context == owner_context &&
               renderer_generation == owner_generation)
                gpu_delete_image(image);
            else if(renderer_context == owner_context && renderer_generation == owner_generation)
            {
                image->owner = NULL;
                image->next = retired_images;
                retired_images = image;
            }
            else
                free(image);
            return;
        }
        link = &image->next;
    }
}

/*
 * Damon V. Caskey
 * 2026-11-12
 * Upload a CPU-owned screen version only after an actual software mutation.
 * Unchanged GPU textures bypass the transfer and remain ready for sampling.
 */
static int gpu_upload_screen(gpu_image *image, s_screen *screen)
{
    GLenum format = image->format == PIXEL_32 ? GPU_PACKED_FORMAT : GPU_INDEX_FORMAT;
    GLenum type = image->format == PIXEL_32 ? GPU_PACKED_TYPE : GL_UNSIGNED_BYTE;
    ep_scope upload_scope;
    if(!image->cpu_dirty)
    {
        return 1;
    }

    /* CPU mutations own the complete screen version. Reset unpack state
     * explicitly because uploads share a context with presentation code. */
    upload_scope = engine_profile_span_begin();
    gpu_edit_texture(0, image->texture);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    glPixelStorei(GL_UNPACK_ROW_LENGTH, 0);
    glPixelStorei(GL_UNPACK_SKIP_ROWS, 0);
    glPixelStorei(GL_UNPACK_SKIP_PIXELS, 0);
    glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, image->width, image->height,
                   format, type, screen->data);
    if(glGetError() != GL_NO_ERROR)
    {
        engine_profile_span_end(upload_scope, EP_SPAN_UPLOAD);
        native_failure = EP_FALLBACK_RESOURCE;
        gpu_gl_invalidate_state();
        return 0;
    }
    engine_profile_span_end(upload_scope, EP_SPAN_UPLOAD);
    engine_profile_count(EP_COUNT_IMAGE_UPLOADS, 1);
    engine_profile_count(EP_COUNT_IMAGE_UPLOAD_BYTES,
                         (uint64_t)image->width * image->height * (image->format == PIXEL_32 ? 4 : 1));

    /* Both copies now describe the same pixels; transfer ownership only
     * after the driver has accepted the upload. */
    image->cpu_dirty = image->gpu_dirty = 0;
    stats.uploads++;
    return 1;
}

/*
 * Damon V. Caskey
 * 2026-11-12
 * Lazily allocate a screen texture and, for RGB targets, its framebuffer.
 * Reject oversized or unsupported images before changing their contents.
 */
static gpu_image *gpu_screen_image(s_screen *screen, int upload)
{
    gpu_image *image;
    size_t bucket;

    /* Validate the storage contract before allocating or exposing a cache
     * entry. Indexed screens are sources; RGB screens can also be targets. */
    if(!screen || screen->width <= 0 || screen->height <= 0 ||
       screen->width > maximum_texture_size || screen->height > maximum_texture_size ||
       (screen->pixelformat != PIXEL_32 && screen->pixelformat != PIXEL_x8))
    {
        native_failure = screen && screen->pixelformat != PIXEL_32 && screen->pixelformat != PIXEL_x8
                       ? EP_FALLBACK_SOURCE_FORMAT : EP_FALLBACK_IMAGE_SIZE;
        return NULL;
    }
    image = gpu_find_image(screen, 0);
    if(image && (image->width != screen->width || image->height != screen->height ||
                 image->format != screen->pixelformat))
    {
        native_failure = EP_FALLBACK_RESOURCE;
        return NULL;
    }
    if(!image)
    {
        image = (gpu_image *)calloc(1, sizeof(*image));
        if(!image)
        {
            native_failure = EP_FALLBACK_RESOURCE;
            return NULL;
        }
        image->owner = screen;
        image->depth_owner = 1;
        image->width = screen->width;
        image->height = screen->height;
        image->format = screen->pixelformat;
        image->cpu_dirty = 1;
        image->texture = gpu_new_texture(image->width, image->height,
            image->format == PIXEL_32 ? GL_RGBA8 : GPU_INDEX_INTERNAL_FORMAT,
            image->format == PIXEL_32 ? GL_RGBA : GPU_INDEX_FORMAT, GL_UNSIGNED_BYTE, NULL);
        if(!image->texture)
        {
            gpu_delete_image(image);
            return NULL;
        }
        if(image->format == PIXEL_32)
        {
            /* Rendering writes directly into the texture attached here.
             * Later screen draws can sample that texture without readback. */
            gpu_GenFramebuffers(1, &image->framebuffer);
            gpu_bind_framebuffer(image->framebuffer);
            gpu_FramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0,
                                     GL_TEXTURE_2D, image->texture, 0);
            if(gpu_CheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE)
            {
                native_failure = EP_FALLBACK_RESOURCE;
                gpu_bind_framebuffer(0);
                gpu_delete_image(image);
                return NULL;
            }
        }

        /* Publish only fully usable resources, so a later lookup cannot
         * find an image whose framebuffer failed during construction. */
        bucket = gpu_image_bucket(screen);
        image->next = image_cache[bucket];
        image_cache[bucket] = image;
    }
    if(upload && !gpu_upload_screen(image, screen))
    {
        return NULL;
    }
    return image;
}

/* Damon V. Caskey - 2026-11-28
 * Depth companions use a second material program. Ordinary draws retain a
 * shader without fragment-depth output and their existing fast path. */
static void gpu_resolve_material_uniforms(GLuint selected, gpu_uniforms *locations)
{
    int digit;
#define GPU_UNIFORM(member, name) locations->member = gpu_GetUniformLocation(selected, name)
    GPU_UNIFORM(depth_texture, "drawingDepthTexture");
    GPU_UNIFORM(depth_mapped, "drawingDepthMapped");
    GPU_UNIFORM(depth_transform, "drawingDepthTransform");
    GPU_UNIFORM(depth_uv_scale, "drawingDepthUVScale");
    GPU_UNIFORM(depth_uv_offset, "drawingDepthUVOffset");
    GPU_UNIFORM(depth_coverage, "drawingDepthCoverage");
    GPU_UNIFORM(target_size, "targetSize");
    GPU_UNIFORM(source_size, "sourceSize");
    GPU_UNIFORM(source_alpha, "sourceAlpha");
    GPU_UNIFORM(source_texture_size, "sourceTextureSize");
    GPU_UNIFORM(source_texture_offset, "sourceTextureOffset");
    GPU_UNIFORM(source, "sourceTexture");
    GPU_UNIFORM(palette, "paletteTexture");
    GPU_UNIFORM(palette_row, "paletteRow");
    GPU_UNIFORM(mask, "maskTexture");
    GPU_UNIFORM(destination, "destinationTexture");
    GPU_UNIFORM(tables, "blendTableTexture");
    GPU_UNIFORM(indexed, "indexedSource");
    GPU_UNIFORM(masked, "maskEnabled");
    GPU_UNIFORM(color_key, "colorKey");
    GPU_UNIFORM(fill, "fillEnabled");
    GPU_UNIFORM(has_destination, "hasDestination");
    GPU_UNIFORM(wrap, "wrapSource");
    GPU_UNIFORM(resample, "resampleMode");
    GPU_UNIFORM(curve_geometry, "curveGeometry");
    GPU_UNIFORM(blend_mode, "blendMode");
    GPU_UNIFORM(tint_mode, "tintMode");
    GPU_UNIFORM(table_mask, "blendTableMask");
    GPU_UNIFORM(fill_color, "fillColor");
    GPU_UNIFORM(tint_color, "tintColor");
    GPU_UNIFORM(channels, "channelOpacity");
    GPU_UNIFORM(chroma_enabled, "chromaEnabled");
    GPU_UNIFORM(substitute_enabled, "substituteEnabled");
    GPU_UNIFORM(primitive_source, "primitiveSource");
    for(digit = 0; digit < DRAWMETHOD_COLOR_SLOTS; ++digit)
    {
        char name[32];
        snprintf(name, sizeof(name), "chromaKeys[%d]", digit);
        GPU_UNIFORM(chroma_keys[digit], name);
        snprintf(name, sizeof(name), "substituteMatch[%d]", digit);
        GPU_UNIFORM(substitute_match[digit], name);
        snprintf(name, sizeof(name), "substituteValue[%d]", digit);
        GPU_UNIFORM(substitute_value[digit], name);
    }
    GPU_UNIFORM(affine_approximate_x, "affineApproximateX");
    GPU_UNIFORM(affine_approximate_y, "affineApproximateY");
    GPU_UNIFORM(affine_approximate_d, "affineApproximateD");
    GPU_UNIFORM(affine_anchor, "affineAnchor");
    GPU_UNIFORM(affine_pivot, "affinePivot");
    GPU_UNIFORM(shear_origin, "shearOrigin");
    GPU_UNIFORM(shear_extent, "shearExtent");
    GPU_UNIFORM(shear_shift, "shearShift");
    GPU_UNIFORM(shear_source, "shearSource");
    GPU_UNIFORM(shear_step, "shearStep");
    GPU_UNIFORM(shear_clip, "shearClip");
    GPU_UNIFORM(water_origin, "waterOrigin");
    GPU_UNIFORM(water_wave, "waterWave");
    GPU_UNIFORM(water_anchor, "waterAnchor");
    GPU_UNIFORM(plane_rows, "planeRowsTexture");
    GPU_UNIFORM(plane_origin, "planeOrigin");
    GPU_UNIFORM(plane_info, "planeInfo");
    for(digit = 0; digit < 8; ++digit)
    {
        char name[32];
        snprintf(name, sizeof(name), "affineX[%d]", digit);
        GPU_UNIFORM(affine_x[digit], name);
        snprintf(name, sizeof(name), "affineY[%d]", digit);
        GPU_UNIFORM(affine_y[digit], name);
        snprintf(name, sizeof(name), "affineD[%d]", digit);
        GPU_UNIFORM(affine_d[digit], name);
    }
#undef GPU_UNIFORM
}

static int gpu_depth_program_ready(void)
{
    GLuint vertex, fragment;
    GLint linked = 0;
    char message[4096];
    if(depth_program) return 1;
    if(depth_program_attempted) return 0;
    depth_program_attempted = 1;
    if(maximum_texture_units <= GPU_DEPTH_TEXTURE_UNIT) return 0;
    compiling_depth_material = 1;
    vertex = gpu_compile_shader(GL_VERTEX_SHADER, gpu_vertex_shader_source);
    fragment = gpu_compile_shader(GL_FRAGMENT_SHADER, gpu_fragment_shader_source);
    compiling_depth_material = 0;
    if(vertex && fragment)
    {
        depth_program = gpu_CreateProgram();
        if(depth_program)
        {
            gpu_AttachShader(depth_program, vertex);
            gpu_AttachShader(depth_program, fragment);
            gpu_BindAttribLocation(depth_program, GPU_POSITION_ATTRIBUTE, "vertexPosition");
            gpu_BindAttribLocation(depth_program, GPU_TEXCOORD_ATTRIBUTE, "vertexTexcoord");
            gpu_BindAttribLocation(depth_program, GPU_CURVE_DEPTH_ATTRIBUTE, "vertexDepth");
            gpu_LinkProgram(depth_program);
            gpu_GetProgramiv(depth_program, GL_LINK_STATUS, &linked);
        }
    }
    if(vertex) gpu_DeleteShader(vertex);
    if(fragment) gpu_DeleteShader(fragment);
    if(!linked)
    {
        if(depth_program)
        {
            message[0] = '\0';
            gpu_GetProgramInfoLog(depth_program, sizeof(message), NULL, message);
            gpu_log("WARNING: Native drawing-depth program link failed: %s", message);
            gpu_DeleteProgram(depth_program);
        }
        depth_program = 0;
        gpu_log("WARNING: Native drawing-depth shader could not be prepared.");
        return 0;
    }
    gpu_resolve_material_uniforms(depth_program, &depth_uniforms);
    return 1;
}

static int gpu_begin_depth_body(s_screen *screen, double minimum, double maximum)
{
    gpu_image *target;
    double span;
    int exponent;
    if(!screen || screen->pixelformat != PIXEL_32 || depth_pass.target ||
       !isfinite(minimum) || !isfinite(maximum) || minimum > maximum ||
       !isfinite(maximum - minimum) || !gpu_depth_program_ready()) return 0;
    span = ceil(maximum) - floor(minimum) + 2.0;
    if(!isfinite(span)) return 0;
    if(frexp(span, &exponent) == 0.5) --exponent;
    span = ldexp(1.0, exponent);
    if(!isfinite(span)) return 0;
    target = gpu_screen_image(screen, 1);
    if(!target) return 0;
    gpu_bind_framebuffer(target->framebuffer);
    if(!target->depth_buffer)
    {
        gpu_GenRenderbuffers(1, &target->depth_buffer);
        gpu_BindRenderbuffer(GL_RENDERBUFFER, target->depth_buffer);
        gpu_RenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH_COMPONENT24, target->width, target->height);
        gpu_FramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, target->depth_buffer);
        gpu_BindRenderbuffer(GL_RENDERBUFFER, 0);
        if(glGetError() != GL_NO_ERROR ||
           gpu_CheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE)
        {
            gpu_FramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, 0);
            if(target->depth_buffer) gpu_DeleteRenderbuffers(1, &target->depth_buffer);
            target->depth_buffer = 0;
            gpu_gl_invalidate_state();
            return 0;
        }
    }
    gpu_set_scissor_enabled(0);
    gpu_set_depth_raster(1, 1);
#if defined(OPENBOR_GLES)
    gpu_ClearDepthf(1.0f);
#else
    gpu_ClearDepth(1.0);
#endif
    glClear(GL_DEPTH_BUFFER_BIT);
    if(glGetError() != GL_NO_ERROR)
    {
        gpu_set_depth_raster(0, 0);
        gpu_gl_invalidate_state();
        return 0;
    }
    depth_pass.target = screen;
    /* Power-of-two normalization keeps integer drawing layers and the default
     * sample-32768 offsets exact before the hardware depth conversion. */
    depth_pass.maximum = ceil(maximum);
    depth_pass.span = span;
    depth_pass.layer = 0.0;
    ++stats.depth_passes;
    return 1;
}

static int gpu_begin_depth(s_screen *screen, double minimum, double maximum)
{
    int result;
    if(!gpu_context_ready()) return 0;
    ++context_guard_busy;
    result = gpu_begin_depth_body(screen, minimum, maximum);
    --context_guard_busy;
    return result;
}

static void gpu_set_drawing_layer(double layer)
{
    if(depth_pass.target && isfinite(layer)) depth_pass.layer = layer;
}

static void gpu_end_depth(s_screen *screen)
{
    if(depth_pass.target == screen)
    {
        depth_pass.target = NULL;
        if(initialized && SDL_GL_GetCurrentContext() == renderer_context)
            gpu_set_depth_raster(0, 0);
    }
}

static int gpu_active_depth(const s_screen *screen)
{
    return initialized && SDL_GL_GetCurrentContext() == renderer_context &&
           depth_pass.target && (!screen || screen == depth_pass.target);
}

/*
 * Damon V. Caskey
 * 2026-11-12
 * 2026-11-29 - Cache packed RGB sprites alongside indexed RLE artwork.
 * Indexed sprites decode once into a one-byte texture, retaining separate
 * draw-time palette selection. RGB sprites already own tightly packed engine
 * color words and upload directly into RGBA8 storage using the platform's
 * established byte order. Only explicitly marked sprite assets use the fourth
 * byte as intrinsic coverage; ordinary RGB screens retain their RGBX contract.
 * Both textures retain sprite identity until release or re-encoding; the CPU
 * sprite payload remains available to reconstruct a replacement GL context.
 */
static gpu_image *gpu_sprite_image(s_sprite *sprite)
{
    gpu_image *image;
    unsigned char *decoded = NULL;
    const void *pixels;
    int x, y, format, canvas_width, canvas_height, source_x, source_y;
    e_sprite_alpha source_alpha;
    size_t bucket, pixel_count;
    if(!sprite || !pixel_format_supported(sprite->pixelformat))
    {
        native_failure = EP_FALLBACK_SOURCE_FORMAT;
        return NULL;
    }
    if(sprite->width <= 0 || sprite->height <= 0 ||
       sprite->width > maximum_texture_size || sprite->height > maximum_texture_size)
    {
        native_failure = EP_FALLBACK_IMAGE_SIZE;
        return NULL;
    }
    format = pixel_format_indexed(sprite->pixelformat) ? PIXEL_x8 : PIXEL_32;
    source_alpha = format == PIXEL_32 ? sprite->source_alpha : SPRITE_ALPHA_OPAQUE;
    if(source_alpha < SPRITE_ALPHA_OPAQUE || source_alpha > SPRITE_ALPHA_PARTIAL)
    {
        native_failure = EP_FALLBACK_SOURCE_FORMAT;
        return NULL;
    }
    canvas_width = source_alpha ? sprite->canvas_width : sprite->width;
    canvas_height = source_alpha ? sprite->canvas_height : sprite->height;
    source_x = source_alpha ? sprite->offsetx : 0;
    source_y = source_alpha ? sprite->offsety : 0;
    if(canvas_width < sprite->width || canvas_height < sprite->height ||
       source_x < 0 || source_y < 0 || source_x > canvas_width - sprite->width ||
       source_y > canvas_height - sprite->height)
    {
        native_failure = EP_FALLBACK_IMAGE_SIZE;
        return NULL;
    }
    image = gpu_find_image(sprite, 1);
    if(image)
    {
        if(image->width != sprite->width || image->height != sprite->height ||
           image->format != format || image->source_alpha != source_alpha ||
           image->canvas_width != canvas_width || image->canvas_height != canvas_height ||
           image->source_x != source_x || image->source_y != source_y)
        {
            native_failure = EP_FALLBACK_RESOURCE;
            return NULL;
        }
        return image;
    }
    if((size_t)sprite->width > SIZE_MAX / (size_t)sprite->height)
    {
        native_failure = EP_FALLBACK_IMAGE_SIZE;
        return NULL;
    }
    pixel_count = (size_t)sprite->width * sprite->height;
    if(format == PIXEL_32 && pixel_count > SIZE_MAX / sizeof(uint32_t))
    {
        native_failure = EP_FALLBACK_IMAGE_SIZE;
        return NULL;
    }
    pixels = sprite->data;
    if(format == PIXEL_x8)
    {
        decoded = (unsigned char *)calloc(pixel_count, 1);
        if(!decoded)
        {
            native_failure = EP_FALLBACK_RESOURCE;
            return NULL;
        }
        /* Each row offset is relative to its own table entry. Zero-filled
         * gaps retain indexed transparency while runs supply visible indices.
         * Packed RGB never enters this byte-RLE decoder. */
        for(y = 0; y < sprite->height; y++)
        {
            const unsigned char *line = (const unsigned char *)&sprite->data[y] + sprite->data[y];
            x = 0;
            while(*line != 0xff)
            {
                int skip = *line++;
                int run = *line++;
                if(skip > sprite->width - x || run > sprite->width - x - skip)
                {
                    native_failure = EP_FALLBACK_OTHER;
                    free(decoded);
                    return NULL;
                }
                x += skip;
                memcpy(decoded + (size_t)y * sprite->width + x, line, (size_t)run);
                line += run;
                x += run;
            }
        }
        pixels = decoded;
    }
    image = (gpu_image *)calloc(1, sizeof(*image));
    if(!image)
    {
        native_failure = EP_FALLBACK_RESOURCE;
        free(decoded);
        return NULL;
    }
    image->owner = sprite;
    image->depth_owner = 1;
    image->sprite = 1;
    image->width = sprite->width;
    image->height = sprite->height;
    image->format = format;
    image->source_alpha = source_alpha;
    image->canvas_width = canvas_width;
    image->canvas_height = canvas_height;
    image->source_x = source_x;
    image->source_y = source_y;
    image->texture = gpu_new_texture(image->width, image->height,
                                     format == PIXEL_32 ? GL_RGBA8 : GPU_INDEX_INTERNAL_FORMAT,
                                     format == PIXEL_32 ? GPU_PACKED_FORMAT : GPU_INDEX_FORMAT,
                                     format == PIXEL_32 ? GPU_PACKED_TYPE : GL_UNSIGNED_BYTE, pixels);
    free(decoded);
    if(!image->texture)
    {
        gpu_delete_image(image);
        return NULL;
    }
    /* The decoded staging buffer is finished after upload. Keep the texture
     * associated with sprite identity until release or re-encoding. */
    bucket = gpu_image_bucket(sprite);
    image->next = image_cache[bucket];
    image_cache[bucket] = image;
    stats.uploads++;
    return image;
}

/* Damon V. Caskey - 2026-11-29
 * Geometry and filters must see the same authored canvas after alpha trimming.
 * The separate physical dimensions continue to size uploads and mask samples. */
static int gpu_source_width(const gpu_image *source)
{
    return source->source_alpha ? source->canvas_width : source->width;
}

static int gpu_source_height(const gpu_image *source)
{
    return source->source_alpha ? source->canvas_height : source->height;
}

/*
 * Damon V. Caskey
 * 2026-11-12
 * Read a newer GPU screen back exactly once for explicit CPU access. The
 * unused packed alpha byte is cleared to retain the engine's RGB contract.
 */
static int gpu_read_screen_body(s_screen *screen)
{
    gpu_image *image = gpu_find_image(screen, 0);
    size_t i, count;
    unsigned *pixels;
    ep_scope readback_scope;
    if(!image || !image->gpu_dirty)
    {
        return 1;
    }

    /* This is the synchronization boundary for CPU consumers. Repeated CPU
     * reads reuse the populated shadow until another GPU draw changes it. */
    readback_scope = engine_profile_span_begin();
    gpu_bind_framebuffer(image->framebuffer);
    glPixelStorei(GL_PACK_ALIGNMENT, 1);
    glPixelStorei(GL_PACK_ROW_LENGTH, 0);
    glPixelStorei(GL_PACK_SKIP_ROWS, 0);
    glPixelStorei(GL_PACK_SKIP_PIXELS, 0);
    glReadPixels(0, 0, image->width, image->height, GPU_PACKED_FORMAT,
                 GPU_PACKED_TYPE, screen->data);
    if(glGetError() != GL_NO_ERROR)
    {
        engine_profile_span_end(readback_scope, EP_SPAN_READBACK);
        gpu_gl_invalidate_state();
        return 0;
    }
    count = (size_t)image->width * image->height;
    pixels = (unsigned *)screen->data;
    for(i = 0; i < count; i++)
    {
        pixels[i] &= 0x00ffffffu;
    }
    /* Wall time includes the existing blocking readback and RGB-shadow scrub.
     * Byte counts describe the whole transfer even for a single-pixel caller. */
    engine_profile_span_end(readback_scope, EP_SPAN_READBACK);
    engine_profile_count(EP_COUNT_READBACKS, 1);
    engine_profile_count(EP_COUNT_READBACK_BYTES, (uint64_t)count * sizeof(*pixels));
    image->gpu_dirty = 0;
    stats.readbacks++;
    return 1;
}

static int gpu_read_screen(s_screen *screen)
{
    gpu_image *image = gpu_find_image(screen, 0);
    int result;
    /* The current CPU shadow needs no context, including while suspended after
     * its lifecycle checkpoint. Never retain this cache pointer across the
     * guard: recovery can replace the entire cache before a required read. */
    if(!image || !image->gpu_dirty) return 1;
    if(!gpu_context_ready()) return 0;
    ++context_guard_busy;
    result = gpu_read_screen_body(screen);
    --context_guard_busy;
    return result;
}

/*
 * Damon V. Caskey
 * 2026-11-12
 * Record CPU ownership after a synchronized software writer changes pixels.
 */
static void gpu_dirty_screen(s_screen *screen)
{
    gpu_image *image = gpu_find_image(screen, 0);
    if(image)
    {
        image->cpu_dirty = 1;
        image->gpu_dirty = 0;
    }
}

/*
 * Damon V. Caskey
 * 2026-11-12
 * Evict a screen by identity without downloading its discarded contents.
 */
static void gpu_free_screen(s_screen *screen)
{
    gpu_forget_image(screen, 0);
}

/*
 * Damon V. Caskey
 * 2026-11-12
 * Evict a sprite or mask by identity, including before in-place re-encoding.
 */
static void gpu_free_sprite(s_sprite *sprite)
{
    gpu_forget_image(sprite, 1);
}

/*
 * Damon V. Caskey
 * 2026-11-20
 * Remove a disposable private target before abandoning a lost context. Its
 * pixels can be regenerated from retained sources, so neither preservation nor
 * GL deletion is appropriate. Its CPU owner may remain allocated, but callers
 * must reconstruct all discarded contents before publishing another frame.
 */
void gpu_gl_discard_screen(s_screen *screen)
{
    gpu_image **link = &image_cache[gpu_image_bucket(screen)];
    if(depth_pass.target == screen) depth_pass.target = NULL;
    while(*link)
    {
        gpu_image *entry = *link;
        if(!entry->sprite && entry->owner == screen)
        {
            *link = entry->next;
            if(entry->gif_indices) --stats.gif_frame_resources;
            free(entry);
            gpu_gl_invalidate_state();
            return;
        }
        link = &entry->next;
    }
}

/*
 * Damon V. Caskey
 * 2026-11-12
 * Mark blend lookup textures obsolete after engine table replacement.
 */
static void gpu_dirty_tables(void)
{
    tables_dirty = 1;
}

/*
 * Damon V. Caskey
 * 2026-11-12
 *
 * Forget all palette residency after context replacement or an uncertain
 * upload. Unreachable old CPU snapshots need not be cleared or reallocated.
 */
static void gpu_reset_palette_cache(void)
{
    int bucket;

    /* Only entries reachable through a bucket or the selected-slot shortcut
     * can be reused. Emptying those roots invalidates every previous row. */
    for(bucket = 0; bucket < GPU_PALETTE_CACHE_BUCKETS; bucket++)
    {
        palette_buckets[bucket] = GPU_PALETTE_NO_SLOT;
    }
    palette_cache_count = 0;
    palette_lru_head = GPU_PALETTE_NO_SLOT;
    palette_lru_tail = GPU_PALETTE_NO_SLOT;
    palette_selected_slot = GPU_PALETTE_NO_SLOT;
}

/*
 * Damon V. Caskey
 * 2026-11-12
 *
 * Hash the complete palette for bounded bucket lookup. Exact content checks
 * resolve collisions; this process-local word hash is not an identity token.
 */
static uint32_t gpu_palette_hash(const unsigned char *palette)
{
    uint32_t hash = GPU_PALETTE_HASH_SEED;
    unsigned color;

    /* memcpy permits palettes supplied at an unaligned address and avoids
     * aliasing assumptions. Word-at-a-time mixing shortens the dependency
     * chain compared with separately hashing each of the palette's bytes. */
    for(color = 0; color < GPU_PALETTE_COLORS; color++)
    {
        uint32_t value;
        memcpy(&value, palette + color * sizeof(value), sizeof(value));
        hash = (hash ^ value) * GPU_PALETTE_HASH_MULTIPLIER;
    }

    /* Diffuse upper color-channel bits into low bucket bits. Without this
     * final mixing, palettes that differ only in upper bytes could collect
     * in one bucket even when their full word hashes differ. */
    hash ^= hash >> 16;
    hash *= GPU_PALETTE_HASH_MIX_FIRST;
    hash ^= hash >> 13;
    hash *= GPU_PALETTE_HASH_MIX_SECOND;
    hash ^= hash >> 16;
    return hash;
}

/*
 * Damon V. Caskey
 * 2026-11-12
 *
 * Detach one resident slot from the recency list before promotion or reuse.
 * Hash membership is independent and remains unchanged by a cache hit.
 */
static void gpu_palette_unlink_lru(int slot)
{
    gpu_palette_entry *entry = &palette_cache[slot];

    /* Repair both neighbors, including either end of the list. A slot is
     * always resident when this helper is called, so its links are current. */
    if(entry->lru_previous != GPU_PALETTE_NO_SLOT)
    {
        palette_cache[entry->lru_previous].lru_next = entry->lru_next;
    }
    else
    {
        palette_lru_head = entry->lru_next;
    }
    if(entry->lru_next != GPU_PALETTE_NO_SLOT)
    {
        palette_cache[entry->lru_next].lru_previous = entry->lru_previous;
    }
    else
    {
        palette_lru_tail = entry->lru_previous;
    }
}

/*
 * Damon V. Caskey
 * 2026-11-12
 *
 * Place a detached or newly populated slot at the most-recently-used end.
 */
static void gpu_palette_link_front(int slot)
{
    gpu_palette_entry *entry = &palette_cache[slot];

    /* New slots and promoted hits use the same list insertion. The first
     * resident entry owns both endpoints; subsequent insertions keep tail. */
    entry->lru_previous = GPU_PALETTE_NO_SLOT;
    entry->lru_next = palette_lru_head;
    if(palette_lru_head != GPU_PALETTE_NO_SLOT)
    {
        palette_cache[palette_lru_head].lru_previous = slot;
    }
    else
    {
        palette_lru_tail = slot;
    }
    palette_lru_head = slot;
}

/*
 * Damon V. Caskey
 * 2026-11-12
 *
 * Select an exact resident palette match and retain hot rows in constant
 * recency-list time. No GL calls or uploads are required on this path.
 */
static void gpu_palette_select(int slot)
{
    /* Consecutive matching draws already use the list head. Other hits
     * move only their own links; no full-cache scan or age counter is needed. */
    if(palette_lru_head != slot)
    {
        gpu_palette_unlink_lru(slot);
        gpu_palette_link_front(slot);
    }
    palette_selected_slot = slot;
    stats.palette_cache_hits++;
    engine_profile_count(EP_COUNT_PALETTE_CACHE_HITS, 1);
}

/*
 * Damon V. Caskey
 * 2026-11-12
 *
 * Remove an evicted row from both lookup and recency structures. Collision
 * chains retain their remaining entries even when the removed row is inside.
 */
static void gpu_palette_remove(int slot)
{
    gpu_palette_entry *entry = &palette_cache[slot];
    unsigned bucket = entry->hash & (GPU_PALETTE_CACHE_BUCKETS - 1);
    int *link = &palette_buckets[bucket];

    /* Follow links by address so removing a chain head or interior entry
     * uses the same update and never discards a colliding neighbor. */
    while(*link != GPU_PALETTE_NO_SLOT && *link != slot)
    {
        link = &palette_cache[*link].hash_next;
    }
    if(*link == slot)
    {
        *link = entry->hash_next;
    }
    gpu_palette_unlink_lru(slot);
    if(palette_selected_slot == slot)
    {
        palette_selected_slot = GPU_PALETTE_NO_SLOT;
    }
}

/*
 * Damon V. Caskey
 * 2026-11-12
 *
 * Resolve a palette by current contents and upload only cache misses. Each
 * atlas row retains its own snapshot across draws and frames until evicted.
 */
static int gpu_set_palette(const unsigned char *palette)
{
    uint32_t hash;
    unsigned bucket;
    int slot;
    gpu_palette_entry *entry;
    ep_scope lookup_scope, upload_scope;

    if(!palette)
    {
        native_failure = EP_FALLBACK_PALETTE;
        return 0;
    }

    /* Consecutive identical values need no hash traversal. Compare contents
     * even when callers reuse one address so in-place edits remain visible. */
    lookup_scope = engine_profile_span_begin();
    if(palette_selected_slot != GPU_PALETTE_NO_SLOT &&
       !memcmp(palette_cache[palette_selected_slot].colors, palette, GPU_PALETTE_BYTES))
    {
        gpu_palette_select(palette_selected_slot);
        engine_profile_span_end(lookup_scope, EP_SPAN_PALETTE_LOOKUP);
        return 1;
    }

    /* Values, not pointer identity, determine residency. Matching hashes
     * still require an exact full-palette comparison, including entry zero. */
    hash = gpu_palette_hash(palette);
    bucket = hash & (GPU_PALETTE_CACHE_BUCKETS - 1);
    for(slot = palette_buckets[bucket]; slot != GPU_PALETTE_NO_SLOT;
        slot = palette_cache[slot].hash_next)
    {
        entry = &palette_cache[slot];
        if(entry->hash == hash && !memcmp(entry->colors, palette, GPU_PALETTE_BYTES))
        {
            gpu_palette_select(slot);
            engine_profile_span_end(lookup_scope, EP_SPAN_PALETTE_LOOKUP);
            return 1;
        }
    }
    stats.palette_cache_misses++;
    engine_profile_count(EP_COUNT_PALETTE_CACHE_MISSES, 1);
    slot = palette_cache_count < GPU_PALETTE_CACHE_CAPACITY
         ? palette_cache_count : palette_lru_tail;
    engine_profile_span_end(lookup_scope, EP_SPAN_PALETTE_LOOKUP);

    /* Fill unused rows first, then replace the least-recently-used row.
     * Ordered GL commands preserve earlier draws that sampled an evicted
     * row; the new contents apply only to subsequent draw submissions. */
    upload_scope = engine_profile_span_begin();
    gpu_edit_texture(1, palette_texture);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    glPixelStorei(GL_UNPACK_ROW_LENGTH, 0);
    glPixelStorei(GL_UNPACK_SKIP_ROWS, 0);
    glPixelStorei(GL_UNPACK_SKIP_PIXELS, 0);
    glTexSubImage2D(GL_TEXTURE_2D, 0, 0, slot, GPU_PALETTE_COLORS, 1, GPU_PACKED_FORMAT,
                   GPU_PACKED_TYPE, palette);
    if(glGetError() != GL_NO_ERROR)
    {
        engine_profile_span_end(upload_scope, EP_SPAN_UPLOAD);

        /* A pending driver error does not prove the upload left its row
         * unchanged. Forget all lookup roots, including the fast path, so
         * later draws cannot reuse a CPU snapshot with uncertain GPU data. */
        gpu_reset_palette_cache();
        native_failure = EP_FALLBACK_RESOURCE;
        gpu_gl_invalidate_state();
        return 0;
    }
    engine_profile_span_end(upload_scope, EP_SPAN_UPLOAD);
    engine_profile_count(EP_COUNT_PALETTE_UPLOADS, 1);
    engine_profile_count(EP_COUNT_PALETTE_UPLOAD_BYTES, GPU_PALETTE_BYTES);
    stats.palette_uploads++;
    stats.uploads++;

    /* Publish the new contents only after a successful transfer. Old rows
     * remain immutable snapshots until selected as victims; returning to an
     * earlier palette value can therefore hit even after in-place edits. */
    if(palette_cache_count == GPU_PALETTE_CACHE_CAPACITY)
    {
        gpu_palette_remove(slot);
        stats.palette_cache_evictions++;
        engine_profile_count(EP_COUNT_PALETTE_CACHE_EVICTIONS, 1);
    }
    else
    {
        palette_cache_count++;
    }
    entry = &palette_cache[slot];
    memcpy(entry->colors, palette, GPU_PALETTE_BYTES);
    entry->hash = hash;
    entry->hash_next = palette_buckets[bucket];
    palette_buckets[bucket] = slot;
    gpu_palette_link_front(slot);
    palette_selected_slot = slot;
    return 1;
}

/*
 * Damon V. Caskey
 * 2026-11-12
 * 2026-11-15 - Remove the obsolete 16-bit scene blend-table exception.
 * Preserve channel lookup blends on the GPU. Cached table values are reused
 * across draws and refreshed after replacement or explicit invalidation.
 */
static int gpu_set_tables(void)
{
    int i;
    ep_scope upload_scope;

    /* Pointer replacement catches newly allocated tables; the explicit
     * invalidation callback also covers edits to an existing allocation. */
    for(i = 0; i < MAX_BLENDINGS; i++)
    {
        if(table_pointers[i] != blendtables[i])
        {
            tables_dirty = 1;
        }
    }
    if(!tables_dirty)
    {
        return 1;
    }
    table_mask = 0;
    upload_scope = engine_profile_span_begin();
    gpu_edit_texture(4, table_texture);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    glPixelStorei(GL_UNPACK_ROW_LENGTH, 0);
    /* Each mode occupies one 256-row slice. The presence mask lets the
     * shader choose between a custom lookup and its built-in blend equation. */
    for(i = 0; i < MAX_BLENDINGS; i++)
    {
        if(blendtables[i])
        {
            glTexSubImage2D(GL_TEXTURE_2D, 0, 0, i * 256, 256, 256,
                           GPU_INDEX_FORMAT, GL_UNSIGNED_BYTE, blendtables[i]);
            if(glGetError() != GL_NO_ERROR)
            {
                engine_profile_span_end(upload_scope, EP_SPAN_UPLOAD);
                native_failure = EP_FALLBACK_RESOURCE;
                gpu_gl_invalidate_state();
                return 0;
            }
            engine_profile_count(EP_COUNT_TABLE_UPLOADS, 1);
            engine_profile_count(EP_COUNT_TABLE_UPLOAD_BYTES, GPU_BLEND_TABLE_SIZE);
            table_mask |= 1 << i;
            stats.uploads++;
        }
        table_pointers[i] = blendtables[i];
    }
    engine_profile_span_end(upload_scope, EP_SPAN_UPLOAD);
    tables_dirty = 0;
    return 1;
}

/*
 * Damon V. Caskey
 * 2026-11-12
 * Convert packed engine RGB into normalized shader channel values without
 * assigning transparency to the unused high byte.
 */
static void gpu_uniform_color(GLint location, gpu_uniform_value *cached, unsigned color)
{
    /* The packed alpha byte is outside the engine RGB contract. Comparing
     * the effective color also avoids repeat normalization of unchanged RGB. */
    color &= 0x00ffffffu;
    if(cached->valid && cached->integer == (GLint)color)
    {
        stats.state_reuses++;
        return;
    }
#if REVERSE_COLOR
    gpu_Uniform3f(location, ((color >> 16) & 255) / 255.0f,
                  ((color >> 8) & 255) / 255.0f, (color & 255) / 255.0f);
#else
    gpu_Uniform3f(location, (color & 255) / 255.0f,
                  ((color >> 8) & 255) / 255.0f, ((color >> 16) & 255) / 255.0f);
#endif
    cached->integer = (GLint)color;
    cached->valid = 1;
    stats.state_changes++;
}

/*
 * Damon V. Caskey
 * 2026-11-14
 * Upload exact RGB byte values for chroma and Substitute comparisons.
 * Keeping keys in byte space avoids per-fragment normalization/rounding.
 */
static void gpu_uniform_color_bytes(GLint location, gpu_uniform_value *cached, unsigned color)
{
    /* The unused high byte cannot change a color match or cache identity. */
    color &= 0x00ffffffu;
    if(cached->valid && cached->integer == (GLint)color)
    {
        stats.state_reuses++;
        return;
    }
#if REVERSE_COLOR
    gpu_Uniform3f(location, (float)((color >> 16) & 255),
                  (float)((color >> 8) & 255), (float)(color & 255));
#else
    gpu_Uniform3f(location, (float)(color & 255),
                  (float)((color >> 8) & 255), (float)((color >> 16) & 255));
#endif
    cached->integer = (GLint)color;
    cached->valid = 1;
    stats.state_changes++;
}

/*
 * Damon V. Caskey
 * 2026-11-12
 * 2026-11-14 - Keep vertices contiguous and sampling metadata separate.
 * Collect geometry before touching the target. Parameter or allocation
 * failure then rejects the operation without leaving a partial GPU draw.
 */
static int gpu_collect_quad(const gpu_vertex vertices[4], int wrap, void *unused)
{
    int i;
    (void)unused;
    if(quad_count == quad_capacity)
    {
        /* Grow geometrically and retain the allocation between draws. Size
         * checks reject an oversized request without changing its target. */
        size_t maximum = (size_t)INT_MAX / 6;
        size_t capacity = quad_capacity ? quad_capacity * 2 : 64;
        gpu_vertex *replacement;
        int *replacement_wraps;
        if(capacity > maximum) capacity = maximum;
        if(capacity <= quad_capacity || capacity > SIZE_MAX / (4 * sizeof(*vertex_buffer)))
        {
            native_failure = EP_FALLBACK_RESOURCE;
            return 0;
        }
        replacement = (gpu_vertex *)realloc(vertex_buffer, capacity * 4 * sizeof(*vertex_buffer));
        if(!replacement)
        {
            native_failure = EP_FALLBACK_RESOURCE;
            return 0;
        }
        vertex_buffer = replacement;
        replacement_wraps = (int *)realloc(quad_wraps, capacity * sizeof(*quad_wraps));
        if(!replacement_wraps)
        {
            native_failure = EP_FALLBACK_RESOURCE;
            return 0;
        }
        quad_wraps = replacement_wraps;
        quad_capacity = capacity;
    }
    if(!quad_count)
    {
        bounds_left = bounds_right = vertices[0].x;
        bounds_top = bounds_bottom = vertices[0].y;
    }
    /* Track one conservative rectangle for clipping and destination copies.
     * Reject non-finite coordinates before submitting any collected geometry. */
    for(i = 0; i < 4; i++)
    {
        if(!isfinite(vertices[i].x) || !isfinite(vertices[i].y) ||
           !isfinite(vertices[i].u) || !isfinite(vertices[i].v))
        {
            native_failure = EP_FALLBACK_TRANSFORM;
            return 0;
        }
        if(vertices[i].x < bounds_left)
        {
            bounds_left = vertices[i].x;
        }
        if(vertices[i].x > bounds_right)
        {
            bounds_right = vertices[i].x;
        }
        if(vertices[i].y < bounds_top)
        {
            bounds_top = vertices[i].y;
        }
        if(vertices[i].y > bounds_bottom)
        {
            bounds_bottom = vertices[i].y;
        }
    }
    memcpy(vertex_buffer + quad_count * 4, vertices, 4 * sizeof(*vertex_buffer));
    quad_wraps[quad_count++] = wrap;
    return 1;
}

/*
 * Damon V. Caskey
 * 2026-11-12
 * Intersect geometry and explicit clipping with target bounds before any
 * float-to-int conversion. Large offscreen transforms cannot overflow a cast.
 */
static int gpu_draw_bounds(gpu_image *target, const s_drawmethod *method, int rectangle[4])
{
    double left = fmax(0.0, floor(bounds_left));
    double top = fmax(0.0, floor(bounds_top));
    double right = fmin((double)target->width, ceil(bounds_right));
    double bottom = fmin((double)target->height, ceil(bounds_bottom));
    if(method->clipw > 0 && method->cliph > 0)
    {
        left = fmax(left, method->clipx);
        top = fmax(top, method->clipy);
        right = fmin(right, (double)method->clipx + method->clipw);
        bottom = fmin(bottom, (double)method->clipy + method->cliph);
    }
    if(right <= left || bottom <= top)
    {
        return 0;
    }

    /* Surviving coordinates are bounded by the target dimensions, making
     * these integer values safe for both scissoring and texture copies. */
    rectangle[0] = (int)left;
    rectangle[1] = (int)top;
    rectangle[2] = (int)(right - left);
    rectangle[3] = (int)(bottom - top);
    return 1;
}

/*
 * Damon V. Caskey
 * 2026-11-12
 * Snapshot the previous destination entirely on the GPU. Ordinary blending
 * copies only the affected rectangle; self-drawing snapshots the whole source
 * so a transform can read outside its destination rectangle without feedback.
 */
static int gpu_snapshot_target(gpu_image *target, const int rectangle[4], int self_draw)
{
    int x = self_draw ? 0 : rectangle[0];
    int y = self_draw ? 0 : rectangle[1];
    int width = self_draw ? target->width : rectangle[2];
    int height = self_draw ? target->height : rectangle[3];
    ep_scope copy_scope;
    if(!target->snapshot)
    {
        target->snapshot = gpu_new_texture(target->width, target->height,
                                           GL_RGBA8, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
        if(!target->snapshot)
        {
            return 0;
        }
    }

    /* Matching source/destination offsets preserve screen-space addressing.
     * Blends sample only the copied rectangle; self-draws need the whole image. */
    copy_scope = engine_profile_span_begin();
    gpu_bind_framebuffer(target->framebuffer);
    gpu_edit_texture(3, target->snapshot);
    glCopyTexSubImage2D(GL_TEXTURE_2D, 0, x, y, x, y, width, height);
    if(glGetError() != GL_NO_ERROR)
    {
        engine_profile_span_end(copy_scope, EP_SPAN_DEST_COPY);
        native_failure = EP_FALLBACK_RESOURCE;
        gpu_gl_invalidate_state();
        return 0;
    }
    engine_profile_span_end(copy_scope, EP_SPAN_DEST_COPY);
    engine_profile_count(EP_COUNT_DEST_COPIES, 1);
    engine_profile_count(EP_COUNT_DEST_COPY_BYTES, (uint64_t)width * height * 4);
    if(self_draw)
    {
        engine_profile_count(EP_COUNT_SELF_COPIES, 1);
    }
    stats.destination_copies++;
    return 1;
}

/*
 * Damon V. Caskey
 * 2026-11-12
 * 2026-11-13 - Supply independent affine sample state for either source format.
 * 2026-11-14 - Bind supported chroma and Substitute without changing draw eligibility.
 * 2026-11-14 - Upload a contiguous vertex stream and submit indexed triangles.
 * 2026-11-14 - Supply exact legacy shear state through the common material path.
 * 2026-11-15 - Sample water and cached plane rows through the same materials.
 * 2026-11-15 - Reconstruct selected filters and composite fractional key coverage.
 * Render a prepared image draw in painter order. Source palette/tint work
 * stays in the shader; destination-dependent effects sample a separate GPU
 * snapshot, never the attachment currently being written.
 */
static int gpu_render_quads(gpu_image *target, gpu_image *source, gpu_image *mask,
                            const unsigned char *palette, const s_drawmethod *method,
                            int source_is_sprite, int primitive, unsigned color,
                            const gpu_affine_sampling *affine, const gpu_shear_sampling *shear,
                            const gpu_water_sampling *water, const gpu_plane_sampling *plane,
                            GLuint plane_texture, const float *curve_weights, int mesh_geometry)
{
    int rectangle[4], i, wrap, geometry_ready, coverage_pass;
    int depth_enabled = depth_pass.target && target->owner == depth_pass.target;
    const gpu_uniforms *draw_uniforms = depth_enabled ? &depth_uniforms : &uniforms;
    const s_depthmap *depth_map = method->depth_source;
    gpu_image *depth_image = NULL;
    float depth_scale_x = 1.0f, depth_scale_y = 1.0f, depth_offset_x = 0.0f, depth_offset_y = 0.0f;
    double adjust0 = 0.0, adjust65535 = 0.0;
    int split_coverage, translucent;
    int indexed = source && source->format == PIXEL_x8;
    int masked = mask != NULL;
    int source_alpha = source && source->source_alpha != SPRITE_ALPHA_OPAQUE;
    int partial_alpha = source && source->source_alpha == SPRITE_ALPHA_PARTIAL;
    int blend_mode = method->alpha > 0 ? method->alpha : 0;
    int resample = primitive ? DC_RESAMPLE_NEAREST : method->resample;
    /* Damon V. Caskey - 2026-11-29
     * Indexed sprites reserve index zero for coverage. Packed RGB sprites
     * have no reserved color: black stays visible unless the caller requests
     * background transparency or a matching chroma rule. Authored PNG alpha
     * supplies independent coverage; unmarked packed high bytes stay unused. */
    int color_key = !primitive && ((source_is_sprite && indexed) ||
                    (method->config & DRAWMETHOD_CONFIG_BACKGROUND_TRANSPARENCY));
    int needs_destination;
    int self_draw = source == target;
    int fill = primitive || method->fillcolor != 0;
    /* Optional color rules never move an ordinary draw to software. Indexed
     * fill can proceed without a palette, but cannot resolve source chroma. */
    unsigned chroma_enabled = color_rules_supported && (!indexed || palette)
                            ? method->colors.chroma_enabled & DRAWMETHOD_COLOR_MASK : 0;
    unsigned substitute_enabled = color_rules_supported
                                ? method->colors.substitute_enabled & DRAWMETHOD_COLOR_MASK : 0;
    GLuint texture = source ? source->texture : white_texture;
    size_t q, batches = 0, stream_first = 0;
    uint64_t previous_state_changes = stats.state_changes;
    uint64_t previous_state_reuses = stats.state_reuses;
    ep_scope state_scope, submit_scope;

    /* Filtered key edges contain fractional coverage even without an explicit
     * blend mode. Opaque filtered copies retain the snapshot-free fast path;
     * partial coverage always reads the completed destination on the GPU.
     * Damon V. Caskey - 2026-11-29: nearest binary PNG cutouts only discard,
     * while partial PNG alpha and reconstructed cutout edges need that same
     * destination snapshot even when no blend mode was explicitly selected. */
    needs_destination = masked || blend_mode != 0 || partial_alpha ||
                        (resample != DC_RESAMPLE_NEAREST &&
                         (color_key || chroma_enabled || source_alpha));

    if(depth_enabled && source && source->owner && source->depth_owner)
    {
        if(source->sprite)
        {
            const s_sprite *sprite = (const s_sprite *)source->owner;
            if(!depth_map) depth_map = sprite->depth;
            if(depth_map && depth_map->image)
            {
                depth_scale_x = 1.0f / depth_map->image->width;
                depth_scale_y = 1.0f / depth_map->image->height;
                /* Intrinsic-alpha coordinates already address the original
                 * canvas. Legacy cropped sources still need their crop added. */
                depth_offset_x = source_alpha ? 0.0f : sprite->offsetx * depth_scale_x;
                depth_offset_y = source_alpha ? 0.0f : sprite->offsety * depth_scale_y;
            }
        }
        else
        {
            if(!depth_map) depth_map = ((const s_screen *)source->owner)->depth;
            depth_scale_x = 1.0f / source->width;
            depth_scale_y = 1.0f / source->height;
        }
    }
    if(depth_enabled && depth_map)
    {
        if(!depth_map->image || !(depth_image = gpu_screen_image(depth_map->image, 1))) return 0;
        adjust0 = method->depth.override ? method->depth.adjust0 : depth_map->adjust0;
        adjust65535 = method->depth.override ? method->depth.adjust65535 : depth_map->adjust65535;
        if(!isfinite(adjust0) || !isfinite(adjust65535)) return 0;
    }
    /* Masks override blend modes. Fully covered mask pixels remain opaque;
     * filtered coverage gets a separate no-write draw for its soft edge.
     * Damon V. Caskey - 2026-11-29: intrinsic PNG alpha joins this per-fragment
     * split instead of making every texel translucent. Its opaque interiors
     * retain depth writes while fractional coverage only tests existing depth. */
    translucent = !masked && blend_mode != 0;
    split_coverage = depth_enabled && !translucent &&
                     (masked || partial_alpha ||
                      (resample != DC_RESAMPLE_NEAREST &&
                       (color_key || chroma_enabled || source_alpha)));

    /* Finish resource preparation before touching destination pixels. Empty
     * or fully clipped geometry is already a successful, completed draw. */
    if(!quad_count || !gpu_draw_bounds(target, method, rectangle))
    {
        return 1;
    }
    if(resample < DC_RESAMPLE_NEAREST || resample >= DC_RESAMPLE_END)
    {
        native_failure = EP_FALLBACK_TRANSFORM;
        return 0;
    }
    if(blend_mode > MAX_BLENDINGS || method->tintmode > MAX_BLENDINGS)
    {
        native_failure = EP_FALLBACK_BLEND;
        return 0;
    }
    if(indexed && !palette && !fill)
    {
        native_failure = EP_FALLBACK_PALETTE;
        return 0;
    }
    if(indexed && palette && !gpu_set_palette(palette))
    {
        return 0;
    }
    if((blend_mode || method->tintmode) && !gpu_set_tables())
    {
        return 0;
    }

    /* Storage/update failure must still leave the destination untouched.
     * Include stream preparation in CPU submission timing, separate from
     * material setup and the existing GPU-to-GPU snapshot measurement. */
    submit_scope = engine_profile_span_begin();
    geometry_ready = gpu_upload_geometry(&stream_first);
    if(geometry_ready && curve_weights)
        geometry_ready = gpu_upload_curve_depth(stream_first, curve_weights);
    engine_profile_span_end(submit_scope, EP_SPAN_GPU_SUBMIT);
    if(!geometry_ready)
    {
        return 0;
    }

    /* Sampling a separate pre-draw image gives blending and overlapping
     * self-copies a stable source throughout rasterization. */
    if((needs_destination || self_draw) && !gpu_snapshot_target(target, rectangle, self_draw))
    {
        return 0;
    }
    if(self_draw)
    {
        texture = target->snapshot;
    }

    /* Reassert only unknown or changed state. Internal resource operations
     * use these same setters; an external owner invalidates them at handoff.
     * The material shader still computes final RGB and destination blending. */
    state_scope = engine_profile_span_begin();
    gpu_bind_framebuffer(target->framebuffer);
    gpu_set_viewport(target->width, target->height);
    gpu_set_scissor_enabled(1);
    gpu_set_scissor_rectangle(rectangle);
    gpu_set_draw_raster(depth_enabled);
    gpu_set_color_mask();
    gpu_use_program(depth_enabled ? depth_program : program);
    gpu_uniform_integer(draw_uniforms->curve_geometry, &gl_state.material.curve_geometry, curve_weights != NULL);
    gpu_bind_texture(0, texture);
    gpu_bind_texture(1, palette_texture);
    gpu_bind_texture(2, masked ? mask->texture : white_texture);
    gpu_bind_texture(3, needs_destination ? target->snapshot : white_texture);
    gpu_bind_texture(4, table_texture);
    if(plane)
    {
        gpu_bind_texture(5, plane_texture);
    }
    if(depth_enabled) gpu_bind_texture(GPU_DEPTH_TEXTURE_UNIT, depth_image ? depth_image->texture : white_texture);
    gpu_select_texture_unit(0);

    /* Keep geometry in engine pixel units and pass the existing drawmethod
     * as material state. Palette, mask and blend tables remain independent
     * textures so changing a color effect preserves the cached source image. */
    if(depth_enabled)
    {
        double middle = adjust0 + (adjust65535 - adjust0) * 32768.0 / 65535.0;
        double base = ((depth_pass.maximum - depth_pass.layer) - middle + 1.0) / depth_pass.span;
        double step = -(adjust65535 - adjust0) / (65535.0 * depth_pass.span);
        gpu_uniform_integer(draw_uniforms->depth_texture, &gl_state.material.depth_texture, GPU_DEPTH_TEXTURE_UNIT);
        gpu_uniform_integer(draw_uniforms->depth_mapped, &gl_state.material.depth_mapped, depth_image != NULL);
        gpu_uniform_pair(draw_uniforms->depth_transform, &gl_state.material.depth_transform, (float)base, (float)step);
        gpu_uniform_pair(draw_uniforms->depth_uv_scale, &gl_state.material.depth_uv_scale, depth_scale_x, depth_scale_y);
        gpu_uniform_pair(draw_uniforms->depth_uv_offset, &gl_state.material.depth_uv_offset, depth_offset_x, depth_offset_y);
    }
    gpu_uniform_pair(draw_uniforms->target_size, &gl_state.material.target_size,
                      (float)target->width, (float)target->height);
    gpu_uniform_pair(draw_uniforms->source_size, &gl_state.material.source_size,
                      source ? (float)gpu_source_width(source) : 1.0f,
                      source ? (float)gpu_source_height(source) : 1.0f);
    gpu_uniform_integer(draw_uniforms->source_alpha, &gl_state.material.source_alpha, source_alpha);
    gpu_uniform_pair(draw_uniforms->source_texture_size, &gl_state.material.source_texture_size,
                      source ? (float)source->width : 1.0f, source ? (float)source->height : 1.0f);
    gpu_uniform_pair(draw_uniforms->source_texture_offset, &gl_state.material.source_texture_offset,
                      source_alpha ? (float)source->source_x : 0.0f,
                      source_alpha ? (float)source->source_y : 0.0f);
    gpu_uniform_integer(draw_uniforms->source, &gl_state.material.source, 0);
    gpu_uniform_integer(draw_uniforms->palette, &gl_state.material.palette, 1);
    /* Palette selection changes a row coordinate rather than replacing a
     * shared 1 KiB texture on every alternating indexed draw. Non-indexed
     * draws ignore it; indexed fills retain their source-coverage behavior. */
    gpu_uniform_float(draw_uniforms->palette_row, &gl_state.material.palette_row,
                       ((float)(palette_selected_slot == GPU_PALETTE_NO_SLOT
                                ? 0 : palette_selected_slot) + 0.5f) / GPU_PALETTE_CACHE_CAPACITY);
    gpu_uniform_integer(draw_uniforms->mask, &gl_state.material.mask, 2);
    gpu_uniform_integer(draw_uniforms->destination, &gl_state.material.destination, 3);
    gpu_uniform_integer(draw_uniforms->tables, &gl_state.material.tables, 4);
    if(plane)
    {
        gpu_uniform_integer(draw_uniforms->plane_rows, &gl_state.material.plane_rows, 5);
    }
    gpu_uniform_integer(draw_uniforms->indexed, &gl_state.material.indexed, indexed);
    gpu_uniform_integer(draw_uniforms->masked, &gl_state.material.masked, masked);
    gpu_uniform_integer(draw_uniforms->color_key, &gl_state.material.color_key, color_key);
    gpu_uniform_integer(draw_uniforms->resample, &gl_state.material.resample, resample);
    gpu_uniform_integer(draw_uniforms->fill, &gl_state.material.fill, fill);
    gpu_uniform_integer(draw_uniforms->has_destination, &gl_state.material.has_destination, needs_destination);
    gpu_uniform_integer(draw_uniforms->blend_mode, &gl_state.material.blend_mode, blend_mode);
    gpu_uniform_integer(draw_uniforms->tint_mode, &gl_state.material.tint_mode, (int)method->tintmode);
    gpu_uniform_integer(draw_uniforms->table_mask, &gl_state.material.table_mask, table_mask);
    gpu_uniform_color(draw_uniforms->fill_color, &gl_state.material.fill_color, primitive ? color : method->fillcolor);
    gpu_uniform_color(draw_uniforms->tint_color, &gl_state.material.tint_color, method->tintcolor);
    gpu_uniform_vector(draw_uniforms->channels, &gl_state.material.channels, method->channelr / 255.0f,
                        method->channelg / 255.0f, method->channelb / 255.0f);
    if(color_rules_supported)
    {
        /* Effective masks are independent from RGB zero. Only active slots
         * require values; disabling all rules does not add texture reads or
         * destination copies. Ignored chroma also clears any earlier mask. */
        gpu_uniform_integer(draw_uniforms->chroma_enabled, &gl_state.material.chroma_enabled,
                            (int)chroma_enabled);
        gpu_uniform_integer(draw_uniforms->substitute_enabled, &gl_state.material.substitute_enabled,
                            (int)substitute_enabled);
        if(chroma_enabled)
        {
            gpu_uniform_integer(draw_uniforms->primitive_source, &gl_state.material.primitive_source, primitive);
        }
        if(chroma_enabled || substitute_enabled)
        {
            for(i = 0; i < DRAWMETHOD_COLOR_SLOTS; ++i)
            {
                if(chroma_enabled & (1u << i))
                {
                    gpu_uniform_color_bytes(draw_uniforms->chroma_keys[i], &gl_state.material.chroma_keys[i],
                                            method->colors.chroma[i]);
                }
                if(substitute_enabled & (1u << i))
                {
                    gpu_uniform_color_bytes(draw_uniforms->substitute_match[i], &gl_state.material.substitute_match[i],
                                            method->colors.substitute[i].match);
                    gpu_uniform_color_bytes(draw_uniforms->substitute_value[i], &gl_state.material.substitute_value[i],
                                            method->colors.substitute[i].replacement);
                }
            }
        }
    }
    if(shear)
    {
        /* Legacy shear owns exact row coverage and clipping-adjusted source
         * phases. Its uniforms are independent of explicit affine matrices. */
        gpu_uniform_vector(draw_uniforms->shear_origin, &gl_state.material.shear_origin,
                           shear->origin[0], shear->origin[1], shear->origin[2]);
        gpu_uniform_vector(draw_uniforms->shear_extent, &gl_state.material.shear_extent,
                           shear->extent[0], shear->extent[1], shear->extent[2]);
        gpu_uniform_pair(draw_uniforms->shear_shift, &gl_state.material.shear_shift,
                         shear->shift[0], shear->shift[1]);
        gpu_uniform_pair(draw_uniforms->shear_source, &gl_state.material.shear_source,
                         shear->source[0], shear->source[1]);
        gpu_uniform_pair(draw_uniforms->shear_step, &gl_state.material.shear_step,
                         shear->step[0], shear->step[1]);
        gpu_uniform_pair(draw_uniforms->shear_clip, &gl_state.material.shear_clip,
                         shear->clip[0], shear->clip[1]);
    }
    if(water)
    {
        /* One inverse-mapped quad evaluates wave phase/displacement per row
         * in the shader; no CPU-generated strip geometry is submitted. */
        gpu_uniform_vector(draw_uniforms->water_origin, &gl_state.material.water_origin,
                           water->origin[0], water->origin[1], water->origin[2]);
        gpu_uniform_vector(draw_uniforms->water_wave, &gl_state.material.water_wave,
                           water->wave[0], water->wave[1], water->wave[2]);
        gpu_uniform_float(draw_uniforms->water_anchor, &gl_state.material.water_anchor, water->anchor);
    }
    if(plane)
    {
        /* The cached recurrence contains only intrinsic source-row data.
         * Position and scrolling remain small independent uniform updates. */
        gpu_uniform_vector(draw_uniforms->plane_origin, &gl_state.material.plane_origin,
                           plane->origin[0], plane->origin[1], plane->origin[2]);
        gpu_uniform_pair(draw_uniforms->plane_info, &gl_state.material.plane_info,
                         plane->info[0], plane->info[1]);
    }
    if(affine)
    {
        /* Geometry and color remain separate. These small per-draw values
         * select affine texels for indexed and direct-color materials alike. */
        gpu_uniform_vector(draw_uniforms->affine_approximate_x, &gl_state.material.affine_approximate_x,
                           affine->approximate_x[0], affine->approximate_x[1], affine->approximate_x[2]);
        gpu_uniform_vector(draw_uniforms->affine_approximate_y, &gl_state.material.affine_approximate_y,
                           affine->approximate_y[0], affine->approximate_y[1], affine->approximate_y[2]);
        gpu_uniform_float(draw_uniforms->affine_approximate_d, &gl_state.material.affine_approximate_d,
                          affine->approximate_denominator);
        gpu_uniform_pair(draw_uniforms->affine_anchor, &gl_state.material.affine_anchor,
                         affine->anchor[0], affine->anchor[1]);
        gpu_uniform_pair(draw_uniforms->affine_pivot, &gl_state.material.affine_pivot,
                         affine->pivot[0], affine->pivot[1]);
        for(i = 0; i < 8; ++i)
        {
            gpu_uniform_vector(draw_uniforms->affine_x[i], &gl_state.material.affine_x[i],
                               affine->x[i][0], affine->x[i][1], affine->x[i][2]);
            gpu_uniform_vector(draw_uniforms->affine_y[i], &gl_state.material.affine_y[i],
                               affine->y[i][0], affine->y[i][1], affine->y[i][2]);
            gpu_uniform_float(draw_uniforms->affine_d[i], &gl_state.material.affine_d[i],
                              affine->denominator[i]);
        }
    }
    engine_profile_span_end(state_scope, EP_SPAN_GPU_STATE);

    /* Adjacent row strips share state and one indexed triangle submission.
     * Keep each wrap run and draw boundary in original painter order. The
     * fixed index pattern reuses the four vertices without CPU expansion. */
    submit_scope = engine_profile_span_begin();
    for(coverage_pass = 0; coverage_pass < (split_coverage ? 2 : 1); ++coverage_pass)
    {
        if(depth_enabled)
        {
            int phase = split_coverage ? coverage_pass + 1 : 0;
            gpu_set_depth_raster(1, !translucent && coverage_pass == 0);
            gpu_uniform_integer(draw_uniforms->depth_coverage, &gl_state.material.depth_coverage, phase);
        }
        for(q = 0; q < quad_count;)
        {
            size_t end = q + 1;
            wrap = quad_wraps[q];
            while(end < quad_count && quad_wraps[end] == wrap) ++end;
            gpu_uniform_integer(draw_uniforms->wrap, &gl_state.material.wrap, wrap);
            gpu_DrawElements(GL_TRIANGLES, (GLsizei)((end - q) * 6), GL_UNSIGNED_INT,
                             (const void *)(uintptr_t)((stream_first + q) * 6 * sizeof(GLuint)));
            batches++;
            q = end;
        }
    }
    if(glGetError() != GL_NO_ERROR)
    {
        gpu_fatal("scene draw");
    }
    /* Submission time includes stream upload and driver error checks. Quad
     * and batch counts retain their meaning: one plane image may emit many
     * logical row quads while sharing one indexed triangle draw. */
    engine_profile_span_end(submit_scope, EP_SPAN_GPU_SUBMIT);
    engine_profile_count(EP_COUNT_NATIVE_DRAWS, 1);
    if(curve_weights)
    {
        gpu_DisableVertexAttribArray(GPU_CURVE_DEPTH_ATTRIBUTE);
        if(mesh_geometry)
        {
            ++stats.mesh_draws;
            stats.mesh_triangles += quad_count;
        }
        else ++stats.curve_draws;
    }
    if(water)
    {
        ++stats.water_draws;
        engine_profile_count(EP_COUNT_NATIVE_WATER_DRAWS, 1);
    }
    if(plane)
    {
        ++stats.plane_draws;
        engine_profile_count(EP_COUNT_NATIVE_PLANE_DRAWS, 1);
    }
    if(chroma_enabled)
    {
        engine_profile_count(EP_COUNT_NATIVE_CHROMA_DRAWS, 1);
    }
    if(substitute_enabled)
    {
        engine_profile_count(EP_COUNT_NATIVE_SUBSTITUTE_DRAWS, 1);
    }
    engine_profile_count(EP_COUNT_NATIVE_QUADS, quad_count);
    engine_profile_count(EP_COUNT_NATIVE_BATCHES, batches);
    /* Aggregate once per completed draw rather than adding profiling calls
     * to every cached setter. These counts include preparation and wrap state;
     * the existing setup timer intentionally retains its narrower boundary. */
    engine_profile_count(EP_COUNT_GPU_STATE_CHANGES, stats.state_changes - previous_state_changes);
    engine_profile_count(EP_COUNT_GPU_STATE_REUSES, stats.state_reuses - previous_state_reuses);

    /* Subsequent GPU consumers can use the texture immediately. Its CPU
     * shadow becomes current only when an explicit reader synchronizes it. */
    target->gpu_dirty = 1;
    target->cpu_dirty = 0;
    if(depth_enabled)
    {
        ++stats.depth_draws;
        if(depth_image) ++stats.depth_mapped_draws;
    }
    stats.draws++;
    return 1;
}

/* Damon V. Caskey - 2026-11-20
 * Retain geometry independently of palette, sampling and texture motion.
 * Every field in the key is initialized, including unused struct padding. */
static gpu_cached_curve *gpu_prepare_curve(const gpu_transform_parameters *parameters,
                                           const s_drawmethod *method)
{
    s_drawmethod key;
    gpu_cached_curve *slot = NULL;
    int i;
    if(!drawmethod_curve_valid(&method->curve)) return NULL;
    memset(&key, 0, sizeof(key));
    key.config = method->config & (DRAWMETHOD_CONFIG_ENABLED | DRAWMETHOD_CONFIG_CURVE |
        DRAWMETHOD_CONFIG_AFFINE | DRAWMETHOD_CONFIG_FLIP_X | DRAWMETHOD_CONFIG_FLIP_Y |
        DRAWMETHOD_CONFIG_FLIP_ROTATE);
    key.scalex = method->scalex;
    key.scaley = method->scaley;
    key.rotate = method->rotate;
    key.shiftx = method->shiftx;
    key.centerx = method->centerx;
    key.centery = method->centery;
    key.clipx = method->clipx;
    key.clipy = method->clipy;
    key.clipw = method->clipw;
    key.cliph = method->cliph;
    key.affine = method->affine;
    key.curve = method->curve;
    key.curve.scrollx = key.curve.scrolly = 0.0f;
    key.curve.wrap = 0;
    key.xrepeat = key.yrepeat = 1;
    for(i = 0; i < GPU_CURVE_CACHE_CAPACITY; ++i)
    {
        gpu_cached_curve *entry = &curve_cache[i];
        if(entry->occupied && !memcmp(parameters, &entry->parameters, sizeof(*parameters)) &&
           !memcmp(&key, &entry->method, sizeof(key)))
        {
            entry->age = ++curve_cache_clock;
            ++stats.curve_mesh_reuses;
            return entry;
        }
        if(!slot || !entry->occupied || (slot->occupied && entry->age < slot->age)) slot = entry;
    }
    slot->occupied = 0;
    slot->parameters = *parameters;
    slot->method = key;
    slot->result = gpu_curve_build(parameters, &key, &slot->mesh);
    if(slot->result == GPU_TRANSFORM_FAILED) return NULL;
    slot->occupied = 1;
    slot->age = ++curve_cache_clock;
    ++stats.curve_mesh_builds;
    return slot;
}

static int gpu_collect_curve(const gpu_curve_mesh *mesh, const s_drawmethod *method,
                              int source_width, int source_height)
{
    size_t q, i;
    float scrollx = method->curve.scrollx, scrolly = method->curve.scrolly;
    int wrap = method->curve.wrap ? GPU_SAMPLE_CURVE_REPEAT : GPU_SAMPLE_CONTINUOUS;
    if(mesh->quad_count > curve_depth_capacity)
    {
        float *replacement;
        if(mesh->quad_count > SIZE_MAX / (4 * sizeof(float))) return 0;
        replacement = (float *)realloc(curve_depths, mesh->quad_count * 4 * sizeof(float));
        if(!replacement) return 0;
        curve_depths = replacement;
        curve_depth_capacity = mesh->quad_count;
    }
    if(method->curve.wrap)
    {
        scrollx = fmodf(scrollx, (float)source_width);
        scrolly = fmodf(scrolly, (float)source_height);
    }
    quad_count = 0;
    for(q = 0; q < mesh->quad_count; ++q)
    {
        gpu_vertex vertices[4];
        for(i = 0; i < 4; ++i)
        {
            const gpu_curve_vertex *v = &mesh->vertices[q * 4 + i];
            vertices[i] = (gpu_vertex){v->x, v->y, v->u + scrollx, v->v + scrolly};
            curve_depths[q * 4 + i] = v->w;
        }
        if(!gpu_collect_quad(vertices, wrap, NULL)) return 0;
    }
    return 1;
}

/*
 * Damon V. Caskey - 2026-11-27
 * Native terrain arrives as already projected triangles. Expand each to the
 * stream's established [a,b,c,c] quad so the shared index buffer emits exactly
 * its triangle and one degenerate triangle. Material, palette, resampling and
 * target ownership remain in the common renderer. Validate and collect the
 * entire list before its first target write.
 */
static int gpu_mesh_draw_body(s_screen *dest, s_screen *artwork,
                              const gpu_mesh_vertex *vertices, size_t triangles,
                              const s_drawmethod *drawmethod)
{
    const s_drawmethod *method = drawmethod && (drawmethod->config & DRAWMETHOD_CONFIG_ENABLED)
                               ? drawmethod : &plainmethod;
    s_drawmethod inherited;
    gpu_image *target, *source;
    const unsigned char *palette;
    size_t triangle, corner;
    ep_scope geometry_scope;
    int collected = 1, result;
    if(drawmethod && method == &plainmethod && drawmethod->depth_source)
    {
        inherited = plainmethod;
        inherited.depth_source = drawmethod->depth_source;
        method = &inherited;
    }
    native_failure = EP_FALLBACK_OTHER;
    if(!dest || !artwork || !vertices || dest->pixelformat != PIXEL_32 ||
       (artwork->pixelformat != PIXEL_x8 && artwork->pixelformat != PIXEL_32) ||
       triangles > (size_t)INT_MAX / 6 || triangles > SIZE_MAX / (4 * sizeof(float)))
        goto failed;
    if(!triangles) return 1;
    if(triangles > curve_depth_capacity)
    {
        float *replacement = (float *)realloc(curve_depths, triangles * 4 * sizeof(float));
        if(!replacement) goto failed;
        curve_depths = replacement;
        curve_depth_capacity = triangles;
    }
    geometry_scope = engine_profile_span_begin();
    quad_count = 0;
    for(triangle = 0; triangle < triangles && collected; ++triangle)
    {
        gpu_vertex quad[4];
        for(corner = 0; corner < 4; ++corner)
        {
            const gpu_mesh_vertex *vertex = &vertices[triangle * 3 + (corner < 3 ? corner : 2)];
            if(!isfinite(vertex->w) || vertex->w <= 0.0f)
            {
                collected = 0;
                break;
            }
            quad[corner] = (gpu_vertex){vertex->x, vertex->y, vertex->u, vertex->v};
            curve_depths[triangle * 4 + corner] = vertex->w;
        }
        if(collected) collected = gpu_collect_quad(quad, GPU_SAMPLE_CONTINUOUS, NULL);
    }
    engine_profile_span_end(geometry_scope, EP_SPAN_GPU_GEOMETRY);
    if(!collected) goto failed;
    target = gpu_screen_image(dest, 1);
    source = gpu_screen_image(artwork, 1);
    if(!target || !source) goto failed;
    palette = method->table ? method->table : artwork->palette;
    result = gpu_render_quads(target, source, NULL, palette, method, 0, 0, 0,
                              NULL, NULL, NULL, NULL, 0, curve_depths, 1);
    if(!result)
    {
        gpu_DisableVertexAttribArray(GPU_CURVE_DEPTH_ATTRIBUTE);
        goto failed;
    }
    return 1;
failed:
    engine_profile_fallback(native_failure);
    ++stats.fallback_draws;
    return 0;
}

static int gpu_mesh_draw(s_screen *dest, s_screen *source,
                         const gpu_mesh_vertex *vertices, size_t triangles,
                         const s_drawmethod *method)
{
    int result;
    if(!gpu_context_ready()) return 0;
    ++context_guard_busy;
    result = gpu_mesh_draw_body(dest, source, vertices, triangles, method);
    --context_guard_busy;
    return result;
}

static int gpu_render_curve_image(gpu_image *target, gpu_image *source, gpu_image *mask,
                                   const unsigned char *palette, int x, int y,
                                   gpu_transform_parameters *parameters,
                                   const s_drawmethod *method)
{
    int i, j, submitted = 0;
    ep_scope scope = engine_profile_span_begin();
    /* Preflight repeated geometry before the first destination write. A cache
     * miss builds vertices only; no source pixels are read or transformed. */
    for(j = 0; j < method->yrepeat; ++j)
    {
        for(i = 0; i < method->xrepeat; ++i)
        {
            parameters->x = (int)((long long)x + (long long)i * method->xspan);
            parameters->y = (int)((long long)y + (long long)j * method->yspan);
            if(!gpu_prepare_curve(parameters, method))
            {
                engine_profile_span_end(scope, EP_SPAN_GPU_GEOMETRY);
                native_failure = EP_FALLBACK_TRANSFORM;
                return 0;
            }
        }
    }
    engine_profile_span_end(scope, EP_SPAN_GPU_GEOMETRY);
    for(j = 0; j < method->yrepeat; ++j)
    {
        for(i = 0; i < method->xrepeat; ++i)
        {
            gpu_cached_curve *entry;
            ep_scope scope = engine_profile_span_begin();
            parameters->x = (int)((long long)x + (long long)i * method->xspan);
            parameters->y = (int)((long long)y + (long long)j * method->yspan);
            entry = gpu_prepare_curve(parameters, method);
            if(!entry || !gpu_collect_curve(&entry->mesh, method,
                                             gpu_source_width(source), gpu_source_height(source)))
            {
                engine_profile_span_end(scope, EP_SPAN_GPU_GEOMETRY);
                if(submitted) gpu_fatal("repeated curve preparation");
                native_failure = EP_FALLBACK_RESOURCE;
                return 0;
            }
            engine_profile_span_end(scope, EP_SPAN_GPU_GEOMETRY);
            if(!gpu_render_quads(target, source, mask, palette, method,
                                  parameters->is_sprite, 0, 0,
                                  NULL, NULL, NULL, NULL, 0, curve_depths, 0))
            {
                gpu_DisableVertexAttribArray(GPU_CURVE_DEPTH_ATTRIBUTE);
                if(submitted) gpu_fatal("repeated curve draw");
                return 0;
            }
            if(quad_count) submitted = 1;
        }
    }
    return 1;
}

/*
 * Damon V. Caskey
 * 2026-11-13
 *
 * Accept already validated transform output without retaining or drawing it.
 * Affine repeats use this callback to prove that every instance is supported
 * before any earlier instance can change the target.
 */
static int gpu_preflight_quad(const gpu_vertex vertices[4], int wrap, void *userdata)
{
    /* The transform validates coordinates before emission. This pass needs
     * only its result, so it neither allocates a batch nor touches GPU state. */
    (void)vertices;
    (void)wrap;
    (void)userdata;
    return 1;
}

/*
 * Damon V. Caskey
 * 2026-11-15
 * Retain the exact quad emitted by affine preflight alongside its sampling
 * values, allowing the submission pass to skip a second matrix preparation.
 */
static int gpu_save_affine_quad(const gpu_vertex vertices[4], int wrap, void *userdata)
{
    gpu_prepared_affine *entry = (gpu_prepared_affine *)userdata;
    if(wrap != GPU_SAMPLE_AFFINE)
    {
        return 0;
    }
    memcpy(entry->vertices, vertices, sizeof(entry->vertices));
    return 1;
}

/*
 * Damon V. Caskey
 * 2026-11-15
 * Grow preparation storage on demand and reuse it across subsequent draws.
 * Large grids or allocation failure retain validation and recomputation;
 * either path continues to rasterize every accepted draw on the GPU.
 */
static int gpu_reserve_affine_preparations(size_t count)
{
    size_t capacity;
    gpu_prepared_affine *replacement;
    if(count > GPU_AFFINE_PREPARED_LIMIT)
    {
        return 0;
    }
    if(count <= affine_preparation_capacity)
    {
        return 1;
    }
    capacity = affine_preparation_capacity ? affine_preparation_capacity : 8;
    while(capacity < count)
    {
        capacity *= 2;
    }
    replacement = (gpu_prepared_affine *)realloc(affine_preparations,
                                                capacity * sizeof(*replacement));
    if(!replacement)
    {
        return 0;
    }
    affine_preparations = replacement;
    affine_preparation_capacity = capacity;
    return 1;
}

/*
 * Damon V. Caskey
 * 2026-11-12
 * 2026-11-13 - Preflight all affine repeats before the first target write.
 * 2026-11-14 - Prepare shader shear independently for each repeated instance.
 * 2026-11-15 - Reuse validated affine quads and sampling across both passes.
 * 2026-11-15 - Reuse plane recurrence maps and move bounded waves to sampling.
 * Apply existing repeat/span semantics using the same prepared source image.
 * Collect each instance before drawing, and reject overflowing spans before
 * submission so a rejected repeat never leaves a partially drawn image.
 */
static int gpu_render_image(gpu_image *target, gpu_image *source, gpu_image *mask,
                            const unsigned char *palette, int x, int y,
                            int centerx, int centery, int sprite,
                            const s_drawmethod *drawmethod)
{
    const s_drawmethod *method = drawmethod && (drawmethod->config & DRAWMETHOD_CONFIG_ENABLED)
                              ? drawmethod : &plainmethod;
    s_drawmethod inherited;
    gpu_transform_parameters parameters;
    gpu_plane_map *plane_map = NULL;
    long long final_x, final_y;
    int i, j, submitted = 0;
    int use_affine = (method->config & DRAWMETHOD_CONFIG_AFFINE) != 0;
    int use_curve = (method->config & DRAWMETHOD_CONFIG_CURVE) != 0;
    int reuse_affine = 0;
    if(drawmethod && method == &plainmethod && drawmethod->depth_source)
    {
        inherited = plainmethod;
        inherited.depth_source = drawmethod->depth_source;
        method = &inherited;
    }
    if(use_affine && !use_curve && !affine_supported)
    {
        native_failure = EP_FALLBACK_TRANSFORM;
        return 0;
    }
    if(method->xrepeat <= 0 || method->yrepeat <= 0)
    {
        return 1;
    }

    /* Each coordinate advances monotonically by its span. Checking the last
     * instance in wider arithmetic also bounds all intermediate instances. */
    final_x = (long long)x + (long long)(method->xrepeat - 1) * method->xspan;
    final_y = (long long)y + (long long)(method->yrepeat - 1) * method->yspan;
    if(final_x < INT_MIN || final_x > INT_MAX || final_y < INT_MIN || final_y > INT_MAX)
    {
        native_failure = EP_FALLBACK_TRANSFORM;
        return 0;
    }
    parameters.source_width = gpu_source_width(source);
    parameters.source_height = gpu_source_height(source);
    parameters.target_width = target->width;
    parameters.target_height = target->height;
    parameters.centerx = centerx;
    parameters.centery = centery;
    parameters.is_sprite = sprite;
    if(use_curve)
        return gpu_render_curve_image(target, source, mask, palette, x, y, &parameters, method);

    /* Prepare intrinsic plane rows once for every repeated instance. Moving
     * or scrolling the image changes its uniforms, never this recurrence. */
    if(!use_affine && plane_supported && method->water.watermode == WATER_MODE_SHEAR &&
       method->water.beginsize > 0.0f && (!sprite || (method->scalex && method->scaley)))
    {
        ep_scope geometry_scope = engine_profile_span_begin();
        plane_map = gpu_prepare_plane_map(&parameters, method);
        engine_profile_span_end(geometry_scope, EP_SPAN_GPU_GEOMETRY);
    }

    /* Extreme affine inverses can be representable for one clipped instance
     * but not another. Validate every mapping before any destination write;
     * the common single-instance draw needs no duplicate setup. */
    if(use_affine && (method->xrepeat > 1 || method->yrepeat > 1))
    {
        ep_scope geometry_scope = engine_profile_span_begin();
        /* Failed reservation must not change draw eligibility. For large
         * grids, retain the old preflight and recompute each submitted quad. */
        if((size_t)method->xrepeat <= SIZE_MAX / (size_t)method->yrepeat)
        {
            size_t count = (size_t)method->xrepeat * (size_t)method->yrepeat;
            reuse_affine = gpu_reserve_affine_preparations(count);
        }
        for(j = 0; j < method->yrepeat; j++)
        {
            for(i = 0; i < method->xrepeat; i++)
            {
                gpu_prepared_affine *entry = reuse_affine
                    ? &affine_preparations[(size_t)j * method->xrepeat + i] : NULL;
                int result;
                parameters.x = (int)((long long)x + (long long)i * method->xspan);
                parameters.y = (int)((long long)y + (long long)j * method->yspan);
                result = entry
                    ? gpu_transform_draw_affine(&parameters, method, &entry->sampling,
                                                gpu_save_affine_quad, entry)
                    : gpu_transform_draw(&parameters, method, gpu_preflight_quad, NULL);
                if(entry)
                {
                    entry->result = result;
                }
                if(result == GPU_TRANSFORM_FAILED)
                {
                    engine_profile_span_end(geometry_scope, EP_SPAN_GPU_GEOMETRY);
                    native_failure = EP_FALLBACK_TRANSFORM;
                    return 0;
                }
            }
        }
        engine_profile_span_end(geometry_scope, EP_SPAN_GPU_GEOMETRY);
    }

    /* Submit repeats in their original order so overlapping instances blend
     * against prior ones. Each instance shares the source and scratch storage. */
    for(j = 0; j < method->yrepeat; j++)
    {
        for(i = 0; i < method->xrepeat; i++)
        {
            gpu_affine_sampling affine;
            gpu_affine_sampling *sampling = &affine;
            gpu_shear_sampling shear;
            gpu_water_sampling water;
            gpu_plane_sampling plane;
            ep_scope geometry_scope;
            int geometry_result;
            parameters.x = (int)((long long)x + (long long)i * method->xspan);
            parameters.y = (int)((long long)y + (long long)j * method->yspan);
            memset(&plane, 0, sizeof(plane));
            if(plane_map)
            {
                plane.rows = plane_map->rows;
                plane.valid_rows = plane_map->valid_rows;
            }
            quad_count = 0;
            geometry_scope = engine_profile_span_begin();
            if(reuse_affine)
            {
                gpu_prepared_affine *entry =
                    &affine_preparations[(size_t)j * method->xrepeat + i];
                sampling = &entry->sampling;
                geometry_result = entry->result;
                stats.affine_preparation_reuses++;
                if(geometry_result == GPU_TRANSFORM_DRAWN &&
                   !gpu_collect_quad(entry->vertices, GPU_SAMPLE_AFFINE, NULL))
                {
                    geometry_result = GPU_TRANSFORM_FAILED;
                }
            }
            else
            {
                geometry_result = use_affine
                    ? gpu_transform_draw_affine(&parameters, method, sampling, gpu_collect_quad, NULL)
                    : gpu_transform_draw_sampled(&parameters, method,
                                                 shear_supported ? &shear : NULL,
                                                 water_supported ? &water : NULL,
                                                 plane_map ? &plane : NULL,
                                                 gpu_collect_quad, NULL);
            }
            engine_profile_span_end(geometry_scope, EP_SPAN_GPU_GEOMETRY);
            if(geometry_result == GPU_TRANSFORM_DRAWN && plane.enabled && quad_count &&
               !gpu_upload_plane_map(plane_map))
            {
                /* Optional row-texture failure has not touched target pixels.
                 * Preserve the effect through its existing native geometry,
                 * without selecting CPU pixel rendering or changing draw order. */
                plane.enabled = 0;
                quad_count = 0;
                native_failure = EP_FALLBACK_OTHER;
                geometry_scope = engine_profile_span_begin();
                geometry_result = gpu_transform_draw_sampled(&parameters, method,
                                  shear_supported ? &shear : NULL,
                                  water_supported ? &water : NULL, NULL,
                                  gpu_collect_quad, NULL);
                engine_profile_span_end(geometry_scope, EP_SPAN_GPU_GEOMETRY);
            }
            if(geometry_result == GPU_TRANSFORM_FAILED && native_failure == EP_FALLBACK_OTHER)
            {
                native_failure = EP_FALLBACK_TRANSFORM;
            }
            if(geometry_result == GPU_TRANSFORM_FAILED ||
               !gpu_render_quads(target, source, mask, palette, method, sprite, 0, 0,
                                 use_affine ? sampling : NULL,
                                 !use_affine && shear_supported && shear.enabled ? &shear : NULL,
                                 !use_affine && water_supported && water.enabled ? &water : NULL,
                                 plane.enabled ? &plane : NULL,
                                 plane.enabled ? plane_map->texture : 0, NULL, 0))
            {
                /* Earlier instances may already have changed the target.
                 * Only failure before any submission can safely return. */
                if(submitted)
                {
                    gpu_fatal("repeated image draw");
                }
                return 0;
            }
            if(quad_count)
            {
                submitted = 1;
            }
        }
    }
    return 1;
}

/*
 * Damon V. Caskey
 * 2026-11-12
 * 2026-11-15 - Allow verified full replacements to discard destination upload.
 * Draw one screen through the native RGB target path. Unsupported operations
 * return before writes, allowing dispatch to report the rejected request.
 */
static int gpu_screen_draw_internal_body(s_screen *dest, s_screen *src, int x, int y,
                                    const s_drawmethod *method, int discard_destination)
{
    gpu_image *target, *source;
    const unsigned char *palette;
    native_failure = EP_FALLBACK_OTHER;
    if(!dest || !src || dest->pixelformat != PIXEL_32)
    {
        native_failure = dest && src ? EP_FALLBACK_TARGET_FORMAT : EP_FALLBACK_OTHER;
        goto fallback;
    }
    if(src->width <= 0 || src->height <= 0)
    {
        return 1;
    }

    /* Ordinary draws need destination contents for preserved pixels or
     * blending. A strict full-screen replacement never samples those pixels,
     * so skip uploading any CPU changes that the copy will overwrite. */
    target = gpu_screen_image(dest, !discard_destination);
    source = gpu_screen_image(src, 1);
    if(!target || !source)
    {
        goto fallback;
    }
    palette = method && (method->config & DRAWMETHOD_CONFIG_ENABLED) && method->table
            ? method->table : src->palette;
    if(gpu_render_image(target, source, NULL, palette, x, y, 0, 0, 0, method))
    {
        return 1;
    }
fallback:
    /* Reaching here guarantees that this draw changed no pixels. Native-only
     * dispatch reports the rejection without retrying RGB32 drawing on CPU. */
    engine_profile_fallback(native_failure);
    stats.fallback_draws++;
    return 0;
}

static int gpu_screen_draw_internal(s_screen *dest, s_screen *src, int x, int y,
                                    const s_drawmethod *method, int discard_destination)
{
    int result;
    if(!gpu_context_ready()) return 0;
    ++context_guard_busy;
    result = gpu_screen_draw_internal_body(dest, src, x, y, method, discard_destination);
    --context_guard_busy;
    return result;
}

/*
 * Damon V. Caskey
 * 2026-11-15
 * Ordinary screen draws preserve prior destination pixels for clipping and
 * material effects. Only the verified screen-copy entry can discard them.
 */
static int gpu_screen_draw(s_screen *dest, s_screen *src, int x, int y,
                           const s_drawmethod *method)
{
    return gpu_screen_draw_internal(dest, src, x, y, method, 0);
}

/*
 * Damon V. Caskey
 * 2026-11-20
 * Resize an opaque source into exact pixel bounds with one native quad.
 * Top-left sampling retains the preview's established phase, using the true
 * ratio instead of accumulating a truncated CPU fixed-point increment. Clip
 * in wide coordinates before resource access; source coordinates retain the
 * original unclipped origin. Ordinary materials preserve palettes and safely
 * snapshot self-draws without requiring optional affine shader support.
 * Preview sampling stabilizes large-image interpolation within a bounded
 * adjacent-texel tolerance and clamps source edges to preserve opaque coverage.
 */
static int gpu_gl_draw_screen_scaled_body(s_screen *dest, s_screen *src,
                                           int x, int y, int width, int height)
{
    gpu_image *target, *source;
    s_drawmethod method = plainmethod;
    int64_t left, top, right, bottom;
    double step_x, step_y;
    float source_left, source_top, source_right, source_bottom;
    const double pixel_center = 0.5;
    ep_scope geometry_scope;
    int geometry_ready;

    native_failure = EP_FALLBACK_OTHER;
    if(!gpu_is_active())
    {
        native_failure = EP_FALLBACK_NO_BACKEND;
        goto failed;
    }
    if(!dest || !src || dest->pixelformat != PIXEL_32)
    {
        native_failure = dest && src ? EP_FALLBACK_TARGET_FORMAT : EP_FALLBACK_OTHER;
        goto failed;
    }
    if(src->pixelformat != PIXEL_x8 && src->pixelformat != PIXEL_32)
    {
        native_failure = EP_FALLBACK_SOURCE_FORMAT;
        goto failed;
    }
    if(dest->width <= 0 || dest->height <= 0 || src->width <= 0 || src->height <= 0 ||
       dest->width > maximum_texture_size || dest->height > maximum_texture_size ||
       src->width > maximum_texture_size || src->height > maximum_texture_size)
    {
        native_failure = EP_FALLBACK_IMAGE_SIZE;
        goto failed;
    }
    if(width <= 0 || height <= 0)
    {
        return 1;
    }

    left = x > 0 ? x : 0;
    top = y > 0 ? y : 0;
    right = (int64_t)x + width;
    bottom = (int64_t)y + height;
    if(right > dest->width) right = dest->width;
    if(bottom > dest->height) bottom = dest->height;
    if(right <= left || bottom <= top)
    {
        return 1;
    }

    step_x = (double)src->width / width;
    step_y = (double)src->height / height;
    source_left = (float)(((double)(left - x) - pixel_center) * step_x);
    source_top = (float)(((double)(top - y) - pixel_center) * step_y);
    source_right = (float)(((double)(right - x) - pixel_center) * step_x);
    source_bottom = (float)(((double)(bottom - y) - pixel_center) * step_y);
    quad_count = 0;
    geometry_scope = engine_profile_span_begin();
    {
        gpu_vertex vertices[] =
        {
            {(float)left, (float)top, source_left, source_top},
            {(float)right, (float)top, source_right, source_top},
            {(float)right, (float)bottom, source_right, source_bottom},
            {(float)left, (float)bottom, source_left, source_bottom}
        };
        geometry_ready = gpu_collect_quad(vertices, GPU_SAMPLE_PREVIEW, NULL);
    }
    engine_profile_span_end(geometry_scope, EP_SPAN_GPU_GEOMETRY);
    if(!geometry_ready)
    {
        goto failed;
    }

    target = gpu_screen_image(dest, 1);
    source = gpu_screen_image(src, 1);
    if(!target || !source)
    {
        goto failed;
    }
    method.alpha = 0;
    method.resample = DC_RESAMPLE_NEAREST;
    if(gpu_render_quads(target, source, NULL, src->palette, &method, 0, 0, 0,
                         NULL, NULL, NULL, NULL, 0, NULL, 0))
    {
        return 1;
    }
failed:
    engine_profile_fallback(native_failure);
    ++stats.fallback_draws;
    return 0;
}

int gpu_gl_draw_screen_scaled(s_screen *target, s_screen *source,
                              int x, int y, int width, int height)
{
    int result;
    if(!gpu_context_ready()) return 0;
    ++context_guard_busy;
    result = gpu_gl_draw_screen_scaled_body(target, source, x, y, width, height);
    --context_guard_busy;
    return result;
}

/*
 * Damon V. Caskey
 * 2026-11-12
 * 2026-11-29 - Share sprite geometry and materials with packed RGB artwork.
 * Draw a cached sprite with its pivot and optional independent opacity mask.
 * Indexed sources select their current palette; RGB sources sample their own
 * colors. Source uploads are reused while drawing settings change per call.
 */
static int gpu_sprite_draw_body(s_screen *dest, s_sprite *sprite, int x, int y, const s_drawmethod *method)
{
    gpu_image *target, *source, *mask = NULL;
    const unsigned char *palette;
    long long centerx, centery;
    native_failure = EP_FALLBACK_OTHER;
    if(!dest || !sprite || dest->pixelformat != PIXEL_32)
    {
        native_failure = dest && sprite ? EP_FALLBACK_TARGET_FORMAT : EP_FALLBACK_OTHER;
        goto fallback;
    }
    if(sprite->width <= 0 || sprite->height <= 0)
    {
        return 1;
    }
    if(!pixel_format_supported(sprite->pixelformat))
    {
        native_failure = EP_FALLBACK_SOURCE_FORMAT;
        goto fallback;
    }
    if(sprite->mask && (!pixel_format_indexed(sprite->mask->pixelformat) ||
                       sprite->mask->width != sprite->width || sprite->mask->height != sprite->height))
    {
        native_failure = EP_FALLBACK_MASK;
        goto fallback;
    }

    /* Sprite and opacity mask use the same texel coordinates but independent
     * cached textures. All three resources must be ready before submission. */
    target = gpu_screen_image(dest, 1);
    source = gpu_sprite_image(sprite);
    if(sprite->mask)
    {
        mask = gpu_sprite_image(sprite->mask);
    }
    if(!target || !source || (sprite->mask && !mask))
    {
        goto fallback;
    }
    palette = method && (method->config & DRAWMETHOD_CONFIG_ENABLED) && method->table
            ? method->table : sprite->palette;
    /* Damon V. Caskey - 2026-11-29
     * Stored pivots remain relative to the tight crop for script/cache ABI.
     * Recover the original pivot for virtual-canvas geometry, including rows,
     * affine transforms and curves whose sampling depends on canvas extent.
     * Transparent virtual taps avoid both clamped outlines and filter padding. */
    centerx = (long long)sprite->centerx + (source->source_alpha ? source->source_x : 0);
    centery = (long long)sprite->centery + (source->source_alpha ? source->source_y : 0);
    if(centerx < INT_MIN || centerx > INT_MAX || centery < INT_MIN || centery > INT_MAX)
    {
        native_failure = EP_FALLBACK_TRANSFORM;
        goto fallback;
    }
    if(gpu_render_image(target, source, mask, palette, x, y, (int)centerx, (int)centery, 1, method))
    {
        return 1;
    }
fallback:
    engine_profile_fallback(native_failure);
    stats.fallback_draws++;
    return 0;
}

static int gpu_sprite_draw(s_screen *dest, s_sprite *sprite, int x, int y, const s_drawmethod *method)
{
    int result;
    if(!gpu_context_ready()) return 0;
    ++context_guard_busy;
    result = gpu_sprite_draw_body(dest, sprite, x, y, method);
    --context_guard_busy;
    return result;
}

/*
 * Damon V. Caskey
 * 2026-11-12
 * Append a solid primitive rectangle. Constant source coordinates allow the
 * same material shader to handle black fills, tint and destination blending.
 */
static int gpu_collect_rectangle(float x, float y, float width, float height)
{
    gpu_vertex vertex[4] = {
        {x, y, 0.5f, 0.5f}, {x + width, y, 0.5f, 0.5f},
        {x + width, y + height, 0.5f, 0.5f}, {x, y + height, 0.5f, 0.5f}
    };
    return gpu_collect_quad(vertex, 0, NULL);
}

/*
 * Damon V. Caskey
 * 2026-11-12
 * 2026-11-15 - Leave optional row sampling disabled for solid primitives.
 * Render box and dot primitives in target pixel coordinates, retaining
 * their existing clipping, tint and destination-blend behavior.
 */
static int gpu_box_draw_body(s_screen *dest, int x, int y, int width, int height,
                        unsigned color, const s_drawmethod *drawmethod)
{
    gpu_image *target;
    const s_drawmethod *method = drawmethod && (drawmethod->config & DRAWMETHOD_CONFIG_ENABLED)
                              ? drawmethod : &plainmethod;
    native_failure = EP_FALLBACK_OTHER;
    if(!dest || dest->pixelformat != PIXEL_32)
    {
        native_failure = dest ? EP_FALLBACK_TARGET_FORMAT : EP_FALLBACK_OTHER;
        goto fallback;
    }
    if(width <= 0 || height <= 0)
    {
        return 1;
    }

    /* Geometry is already expressed in target pixels. Material processing
     * still supplies clipping, tint and blend behavior for every primitive. */
    target = gpu_screen_image(dest, 1);
    quad_count = 0;
    if(target)
    {
        ep_scope geometry_scope = engine_profile_span_begin();
        int geometry_ready = gpu_collect_rectangle((float)x, (float)y, (float)width, (float)height);
        engine_profile_span_end(geometry_scope, EP_SPAN_GPU_GEOMETRY);
        if(geometry_ready && gpu_render_quads(target, NULL, NULL, NULL, method, 0, 1, color,
                                             NULL, NULL, NULL, NULL, 0, NULL, 0))
        {
            return 1;
        }
    }
fallback:
    engine_profile_fallback(native_failure);
    stats.fallback_draws++;
    return 0;
}

static int gpu_box_draw(s_screen *dest, int x, int y, int width, int height,
                        unsigned color, const s_drawmethod *drawmethod)
{
    int result;
    if(!gpu_context_ready()) return 0;
    ++context_guard_busy;
    result = gpu_box_draw_body(dest, x, y, width, height, color, drawmethod);
    --context_guard_busy;
    return result;
}

/*
 * Damon V. Caskey
 * 2026-11-12
 * Clip line endpoints before enumerating visible points. Wider intermediates
 * preserve the existing integer clipping without overflowing offscreen input.
 */
static int gpu_clip_line(int *x1, int *y1, int *x2, int *y2, int width, int height)
{
    long long sx = *x1, sy = *y1, ex = *x2, ey = *y2;
    long long dx = ex - sx, dy = ey - sy;
    if((sx < 0 && ex < 0) || (sy < 0 && ey < 0) ||
       (sx >= width && ex >= width) || (sy >= height && ey >= height))
    {
        return 0;
    }

    /* Retain the legacy clipping order and integer division at each edge.
     * Reordering the intersections can shift endpoint coverage by one pixel. */
    if(sx < 0)
    {
        if(!dx)
        {
            return 0;
        }
        sy -= sx * dy / dx;
        sx = 0;
    }
    if(sy < 0)
    {
        if(!dy)
        {
            return 0;
        }
        sx -= sy * dx / dy;
        sy = 0;
    }
    if(sx >= width)
    {
        if(!dx)
        {
            return 0;
        }
        sy -= (sx - width) * dy / dx;
        sx = width - 1;
    }
    if(sy >= height)
    {
        if(!dy)
        {
            return 0;
        }
        sx -= (sy - height) * dx / dy;
        sy = height - 1;
    }
    if(ex < 0)
    {
        if(!dx)
        {
            return 0;
        }
        ey -= ex * dy / dx;
        ex = 0;
    }
    if(ey < 0)
    {
        if(!dy)
        {
            return 0;
        }
        ex -= ey * dx / dy;
        ey = 0;
    }
    if(ex >= width)
    {
        if(!dx)
        {
            return 0;
        }
        ey -= (ex - width) * dy / dx;
        ex = width - 1;
    }
    if(ey >= height)
    {
        if(!dy)
        {
            return 0;
        }
        ex -= (ey - height) * dx / dy;
        ey = height - 1;
    }

    /* Intersections on a shallow or steep line may leave an endpoint outside
     * another edge. Accept only bounded endpoints before narrowing to int. */
    if(sx < 0 || sy < 0 || ex < 0 || ey < 0 ||
       sx >= width || ex >= width || sy >= height || ey >= height)
    {
        return 0;
    }
    *x1 = (int)sx;
    *y1 = (int)sy;
    *x2 = (int)ex;
    *y2 = (int)ey;
    return 1;
}

/*
 * Damon V. Caskey
 * 2026-11-12
 * 2026-11-14 - Rasterize horizontal and vertical lines as one rectangle.
 * 2026-11-15 - Leave optional row sampling disabled for line primitives.
 * Retain the engine's integer line coverage while preparing one GPU draw.
 * Axis-aligned lines use inclusive rectangles; slopes retain visible points.
 * Material processing and framebuffer access remain on the GPU.
 */
static int gpu_line_draw_body(s_screen *dest, int sx, int sy, int ex, int ey,
                         unsigned color, const s_drawmethod *drawmethod)
{
    gpu_image *target;
    int dx, dy, step_x, step_y, threshold, geometry_ready;
    ep_scope geometry_scope = {0, 0};
    const s_drawmethod *method = drawmethod && (drawmethod->config & DRAWMETHOD_CONFIG_ENABLED)
                              ? drawmethod : &plainmethod;
    native_failure = EP_FALLBACK_OTHER;
    if(!dest || dest->pixelformat != PIXEL_32)
    {
        native_failure = dest ? EP_FALLBACK_TARGET_FORMAT : EP_FALLBACK_OTHER;
        goto fallback;
    }
    geometry_scope = engine_profile_span_begin();
    geometry_ready = gpu_clip_line(&sx, &sy, &ex, &ey, dest->width, dest->height);
    engine_profile_span_end(geometry_scope, EP_SPAN_GPU_GEOMETRY);
    geometry_scope.frame_id = 0;
    if(!geometry_ready)
    {
        return 1;
    }
    target = gpu_screen_image(dest, 1);
    if(!target)
    {
        goto fallback;
    }
    dx = abs(ex - sx);
    dy = abs(ey - sy);
    quad_count = 0;
    geometry_scope = engine_profile_span_begin();

    if(!dx || !dy)
    {
        /* Clipped endpoints bound each inclusive extent to the target size.
         * One rectangle covers the same pixels once in either direction,
         * including a zero-length point, without CPU pixel enumeration. */
        geometry_ready = gpu_collect_rectangle((float)(sx < ex ? sx : ex),
                                                (float)(sy < ey ? sy : ey),
                                                (float)(dx + 1), (float)(dy + 1));
    }
    else
    {
        step_x = ex < sx ? -1 : 1;
        step_y = ey < sy ? -1 : 1;

        /* Sloped lines retain the engine's integer error threshold. Collect
         * every point before drawing so allocation failure leaves the target
         * unchanged when dispatch reports the rejected request. */
        if(dx > dy)
        {
            threshold = dx >> 1;
            while(sx != ex)
            {
                if(!gpu_collect_rectangle((float)sx, (float)sy, 1.0f, 1.0f))
                {
                    goto fallback;
                }
                sx += step_x;
                if((threshold -= dy) <= 0)
                {
                    sy += step_y;
                    threshold += dx;
                }
            }
        }
        else
        {
            threshold = dy >> 1;
            while(sy != ey)
            {
                if(!gpu_collect_rectangle((float)sx, (float)sy, 1.0f, 1.0f))
                {
                    goto fallback;
                }
                sy += step_y;
                if((threshold -= dx) <= 0)
                {
                    sx += step_x;
                    threshold += dy;
                }
            }
        }
        /* Both axis loops stop before the endpoint. Append it explicitly
         * before the shared material, clipping, and submission path. */
        geometry_ready = gpu_collect_rectangle((float)ex, (float)ey, 1.0f, 1.0f);
    }
    engine_profile_span_end(geometry_scope, EP_SPAN_GPU_GEOMETRY);
    geometry_scope.frame_id = 0;
    if(geometry_ready && gpu_render_quads(target, NULL, NULL, NULL, method, 0, 1, color,
                                         NULL, NULL, NULL, NULL, 0, NULL, 0))
    {
        return 1;
    }
fallback:
    /* Failed collection still consumed preparation time. Clearing frame_id
     * above ensures paths that already ended the span cannot charge it twice. */
    engine_profile_span_end(geometry_scope, EP_SPAN_GPU_GEOMETRY);
    engine_profile_fallback(native_failure);
    stats.fallback_draws++;
    return 0;
}

static int gpu_line_draw(s_screen *dest, int sx, int sy, int ex, int ey,
                         unsigned color, const s_drawmethod *drawmethod)
{
    int result;
    if(!gpu_context_ready()) return 0;
    ++context_guard_busy;
    result = gpu_line_draw_body(dest, sx, sy, ex, ey, color, drawmethod);
    --context_guard_busy;
    return result;
}

/*
 * Damon V. Caskey
 * 2026-11-12
 * Clear a native screen without uploading the old image or reading it back.
 * RGB black remains opaque; color-key transparency is a draw-time option.
 */
static int gpu_screen_clear_body(s_screen *screen)
{
    gpu_image *target;
    uint64_t previous_state_changes = stats.state_changes;
    uint64_t previous_state_reuses = stats.state_reuses;
    ep_scope state_scope, submit_scope;
    native_failure = EP_FALLBACK_OTHER;
    if(!screen || screen->pixelformat != PIXEL_32)
    {
        engine_profile_fallback(screen ? EP_FALLBACK_TARGET_FORMAT : EP_FALLBACK_OTHER);
        return 0;
    }

    /* Full replacement discards the previous screen version, including any
     * pending CPU edits. Allocation can therefore skip the old-image upload. */
    target = gpu_screen_image(screen, 0);
    if(!target)
    {
        engine_profile_fallback(native_failure);
        return 0;
    }
    state_scope = engine_profile_span_begin();
    gpu_bind_framebuffer(target->framebuffer);
    gpu_set_scissor_enabled(0);
    gpu_set_color_mask();
    gpu_set_clear_color();
    engine_profile_span_end(state_scope, EP_SPAN_GPU_STATE);
    submit_scope = engine_profile_span_begin();
    if(target->depth_buffer)
    {
        gpu_set_depth_raster(0, 1);
#if defined(OPENBOR_GLES)
        gpu_ClearDepthf(1.0f);
#else
        gpu_ClearDepth(1.0);
#endif
    }
    glClear(GL_COLOR_BUFFER_BIT | (target->depth_buffer ? GL_DEPTH_BUFFER_BIT : 0));
    if(glGetError() != GL_NO_ERROR)
    {
        gpu_fatal("screen clear");
    }
    engine_profile_span_end(submit_scope, EP_SPAN_GPU_SUBMIT);
    engine_profile_count(EP_COUNT_NATIVE_CLEARS, 1);
    engine_profile_count(EP_COUNT_GPU_STATE_CHANGES, stats.state_changes - previous_state_changes);
    engine_profile_count(EP_COUNT_GPU_STATE_REUSES, stats.state_reuses - previous_state_reuses);
    target->gpu_dirty = 1;
    target->cpu_dirty = 0;
    return 1;
}

static int gpu_screen_clear(s_screen *screen)
{
    int result;
    if(!gpu_context_ready()) return 0;
    ++context_guard_busy;
    result = gpu_screen_clear_body(screen);
    --context_guard_busy;
    return result;
}

/*
 * Damon V. Caskey
 * 2026-11-12
 * 2026-11-15 - Bypass obsolete destination uploads for complete RGB32 copies.
 * Copy the overlapping screen area with replacement semantics, independent
 * of any previously selected drawing method or clipping globals.
 */
static int gpu_screen_copy_body(s_screen *dest, s_screen *src)
{
    s_drawmethod method = plainmethod;
    if(!dest || !src || dest->pixelformat != src->pixelformat)
    {
        engine_profile_fallback(dest && src ? EP_FALLBACK_SOURCE_FORMAT : EP_FALLBACK_OTHER);
        return 0;
    }
    if(dest == src)
    {
        return 1;
    }
    method.alpha = 0;
    /* Partial copies preserve uncovered pixels. Distinct RGB32 sources
     * covering both destination axes replace every pixel, including black,
     * with no blending, clipping override or transparent-color rejection. */
    return gpu_screen_draw_internal(dest, src, 0, 0, &method,
                                    dest->pixelformat == PIXEL_32 &&
                                    src->width >= dest->width &&
                                    src->height >= dest->height);
}

static int gpu_screen_copy(s_screen *dest, s_screen *src)
{
    int result;
    if(!gpu_context_ready()) return 0;
    ++context_guard_busy;
    result = gpu_screen_copy_body(dest, src);
    --context_guard_busy;
    return result;
}

/*
 * Damon V. Caskey
 * 2026-11-16
 * Expand the immutable launcher bitmap once per font/context into a compact
 * indexed atlas. Index zero is background; index one retains opaque black ink.
 * Failed replacement leaves the previous atlas intact and touches no screen.
 */
static int gpu_launcher_font_ready(const unsigned char *font_rows)
{
    unsigned char pixels[GPU_LAUNCHER_ATLAS_WIDTH * GPU_LAUNCHER_ATLAS_HEIGHT];
    GLuint texture;
    int glyph, row, column;
    if(launcher_font_image.texture && launcher_font_rows == font_rows) return 1;
    for(glyph = 0; glyph < GPU_LAUNCHER_GLYPHS; ++glyph)
    {
        int left = glyph % GPU_LAUNCHER_ATLAS_COLUMNS * GPU_LAUNCHER_GLYPH_WIDTH;
        int top = glyph / GPU_LAUNCHER_ATLAS_COLUMNS * GPU_LAUNCHER_GLYPH_HEIGHT;
        for(row = 0; row < GPU_LAUNCHER_GLYPH_HEIGHT; ++row)
        {
            unsigned bits = font_rows[glyph * GPU_LAUNCHER_GLYPH_HEIGHT + row];
            for(column = 0; column < GPU_LAUNCHER_GLYPH_WIDTH; ++column)
            {
                pixels[(top + row) * GPU_LAUNCHER_ATLAS_WIDTH + left + column] =
                    (unsigned char)((bits >> column) & 1u);
            }
        }
    }
    texture = gpu_new_texture(GPU_LAUNCHER_ATLAS_WIDTH, GPU_LAUNCHER_ATLAS_HEIGHT,
                               GPU_INDEX_INTERNAL_FORMAT, GPU_INDEX_FORMAT, GL_UNSIGNED_BYTE, pixels);
    if(!texture) return 0;

    /* Publish only complete source storage. Text color lives in the existing
     * palette cache, so foreground/background changes never rebuild the atlas. */
    gpu_gl_invalidate_state();
    if(launcher_font_image.texture) glDeleteTextures(1, &launcher_font_image.texture);
    memset(&launcher_font_image, 0, sizeof(launcher_font_image));
    launcher_font_image.owner = font_rows;
    launcher_font_image.sprite = 1;
    launcher_font_image.width = GPU_LAUNCHER_ATLAS_WIDTH;
    launcher_font_image.height = GPU_LAUNCHER_ATLAS_HEIGHT;
    launcher_font_image.format = PIXEL_x8;
    launcher_font_image.texture = texture;
    launcher_font_rows = font_rows;
    ++stats.launcher_font_uploads;
    ++stats.uploads;
    stats.launcher_font_resources = 1;
    return 1;
}

/*
 * Damon V. Caskey
 * 2026-11-16
 * Discard recreatable font storage before its GL context is destroyed. Font
 * pixels have no destination ownership and never require a screen readback.
 */
static void gpu_launcher_font_shutdown(void)
{
    gpu_gl_invalidate_state();
    if(launcher_font_image.texture) glDeleteTextures(1, &launcher_font_image.texture);
    memset(&launcher_font_image, 0, sizeof(launcher_font_image));
    launcher_font_rows = NULL;
    launcher_text_warning = 0;
    stats.launcher_font_resources = 0;
}

/*
 * Damon V. Caskey
 * 2026-11-16
 * Draw fixed launcher cells through the indexed material shader in one ordered
 * batch. Validate the complete run, then clip in wide integer coordinates before
 * emitting geometry or preparing resources. No CPU screen synchronization occurs.
 */
static int gpu_gl_draw_launcher_text_body(s_screen *screen, int x, int y,
                              unsigned foreground, unsigned background, int fill,
                              const unsigned char *glyphs, size_t count,
                              const unsigned char *font_rows, size_t font_glyph_count)
{
    gpu_image *target;
    uint32_t palette[GPU_PALETTE_COLORS] = {0};
    s_drawmethod method = {0};
    size_t index, first, end;
    int64_t top, bottom, right;
    ep_scope geometry_scope;
    const char *failure = "launcher text resources unavailable";
    native_failure = EP_FALLBACK_OTHER;
    if(!initialized || !gpu_is_active() || !screen || screen->pixelformat != PIXEL_32 ||
       screen->width <= 0 || screen->height <= 0 ||
       screen->width > maximum_texture_size || screen->height > maximum_texture_size)
    {
        failure = "native RGB32 target unavailable or invalid";
        native_failure = EP_FALLBACK_TARGET_FORMAT;
        goto failed;
    }
    if(!count) return 1;
    /* Only wide pen arithmetic bounds the input run. Visible cells are clipped
     * to the screen before geometry allocation, so the whole span need not fit int. */
    if(!glyphs || !font_rows || font_glyph_count != GPU_LAUNCHER_GLYPHS ||
       count > (size_t)((INT64_MAX - INT_MAX) / GPU_LAUNCHER_GLYPH_WIDTH))
    {
        failure = "invalid launcher font or glyph run";
        goto failed;
    }
    for(index = 0; index < count; ++index)
    {
        if(glyphs[index] >= GPU_LAUNCHER_GLYPHS)
        {
            failure = "launcher glyph index exceeds the immutable font";
            goto failed;
        }
    }

    /* Offscreen text succeeds before atlas creation or source upload. Use
     * int64_t for pen positions so extreme signed coordinates cannot wrap. */
    top = y > 0 ? y : 0;
    bottom = (int64_t)y + GPU_LAUNCHER_GLYPH_HEIGHT;
    if(bottom > screen->height) bottom = screen->height;
    right = (int64_t)x + (int64_t)count * GPU_LAUNCHER_GLYPH_WIDTH;
    if(bottom <= top || x >= screen->width || right <= 0) return 1;
    first = x < 0 ? (size_t)(-(int64_t)x / GPU_LAUNCHER_GLYPH_WIDTH) : 0;
    end = (size_t)(((int64_t)screen->width - x + GPU_LAUNCHER_GLYPH_WIDTH - 1) /
                   GPU_LAUNCHER_GLYPH_WIDTH);
    if(end > count) end = count;
    quad_count = 0;
    geometry_scope = engine_profile_span_begin();
    for(index = first; index < end; ++index)
    {
        int glyph = glyphs[index];
        int64_t left = (int64_t)x + (int64_t)index * GPU_LAUNCHER_GLYPH_WIDTH;
        int64_t clipped_left = left > 0 ? left : 0;
        int64_t clipped_right = left + GPU_LAUNCHER_GLYPH_WIDTH;
        int atlas_x = glyph % GPU_LAUNCHER_ATLAS_COLUMNS * GPU_LAUNCHER_GLYPH_WIDTH;
        int atlas_y = glyph / GPU_LAUNCHER_ATLAS_COLUMNS * GPU_LAUNCHER_GLYPH_HEIGHT;
        float source_left = (float)(atlas_x + clipped_left - left);
        float source_top = (float)(atlas_y + top - y);
        gpu_vertex vertices[4];
        if(clipped_right > screen->width) clipped_right = screen->width;
        vertices[0] = (gpu_vertex){(float)clipped_left, (float)top, source_left, source_top};
        vertices[1] = (gpu_vertex){(float)clipped_right, (float)top,
            source_left + (float)(clipped_right - clipped_left), source_top};
        vertices[2] = (gpu_vertex){(float)clipped_right, (float)bottom,
            vertices[1].u, source_top + (float)(bottom - top)};
        vertices[3] = (gpu_vertex){(float)clipped_left, (float)bottom, source_left, vertices[2].v};
        if(!gpu_collect_quad(vertices, 0, NULL))
        {
            engine_profile_span_end(geometry_scope, EP_SPAN_GPU_GEOMETRY);
            goto failed;
        }
    }
    engine_profile_span_end(geometry_scope, EP_SPAN_GPU_GEOMETRY);
    if(!quad_count) return 1;
    if(!gpu_launcher_font_ready(font_rows)) goto failed;
    target = gpu_screen_image(screen, 1);
    if(!target) goto failed;

    /* Launcher colors are direct opaque RGB. Explicit neutral material state
     * ignores ambient drawmethods, opacity, clips and optional color rules.
     * Palette index zero is keyed before lookup only for transparent text. */
    palette[0] = fill ? background & 0x00ffffffu : 0;
    palette[1] = foreground & 0x00ffffffu;
    method.config = DRAWMETHOD_CONFIG_ENABLED;
    method.alpha = 0;
    method.remap = -1;
    method.scalex = method.scaley = 256;
    method.xrepeat = method.yrepeat = 1;
    method.channelr = method.channelg = method.channelb = 255;
    method.resample = DC_RESAMPLE_NEAREST;
    if(!gpu_render_quads(target, &launcher_font_image, NULL, (const unsigned char *)palette,
                         &method, !fill, 0, 0, NULL, NULL, NULL, NULL, 0, NULL, 0)) goto failed;
    ++stats.launcher_text_draws;
    stats.launcher_text_glyphs += quad_count;
    return 1;
failed:
    if(!launcher_text_warning)
    {
        gpu_log("WARNING: Native launcher text rejected: %s; no CPU retry.", failure);
        launcher_text_warning = 1;
    }
    engine_profile_fallback(native_failure);
    ++stats.fallback_draws;
    return 0;
}

int gpu_gl_draw_launcher_text(s_screen *screen, int x, int y,
                              unsigned foreground, unsigned background, int fill,
                              const unsigned char *glyphs, size_t count,
                              const unsigned char *font_rows, size_t font_glyph_count)
{
    int result;
    if(!gpu_context_ready()) return 0;
    ++context_guard_busy;
    result = gpu_gl_draw_launcher_text_body(screen, x, y, foreground, background, fill, glyphs, count, font_rows, font_glyph_count);
    --context_guard_busy;
    return result;
}

/*
 * Damon V. Caskey
 * 2026-11-20
 * Validate GIF composition lazily without changing ordinary scene support.
 * Failed compilation remains rejected for this context and is logged once.
 */
static int gpu_gif_program_ready(void)
{
    GLuint vertex = 0, fragment = 0;
    GLint linked = 0;
    char message[4096];
    if(gif_program) return 1;
    if(gif_program_attempted) return 0;
    gif_program_attempted = 1;
    vertex = gpu_compile_shader(GL_VERTEX_SHADER, gpu_vertex_shader_source);
    fragment = gpu_compile_shader(GL_FRAGMENT_SHADER, gpu_gif_fragment_shader_source);
    if(!vertex || !fragment) goto failed;
    gif_program = gpu_CreateProgram();
    if(!gif_program) goto failed;
    gpu_AttachShader(gif_program, vertex);
    gpu_AttachShader(gif_program, fragment);
    gpu_BindAttribLocation(gif_program, GPU_POSITION_ATTRIBUTE, "vertexPosition");
    gpu_BindAttribLocation(gif_program, GPU_TEXCOORD_ATTRIBUTE, "vertexTexcoord");
    gpu_BindAttribLocation(gif_program, GPU_CURVE_DEPTH_ATTRIBUTE, "vertexDepth");
    gpu_LinkProgram(gif_program);
    gpu_GetProgramiv(gif_program, GL_LINK_STATUS, &linked);
    if(!linked)
    {
        message[0] = '\0';
        gpu_GetProgramInfoLog(gif_program, sizeof(message), NULL, message);
        message[sizeof(message) - 1] = '\0';
        gpu_log("WARNING: Native GIF shader link failed.\n\tDriver diagnostic:\n%s",
                message[0] ? message : "not provided");
        goto failed;
    }
#define GPU_GIF_UNIFORM(member, name) \
    do { gif_uniforms.member = gpu_GetUniformLocation(gif_program, name); \
         if(gif_uniforms.member < 0) goto failed; } while(0)
    GPU_GIF_UNIFORM(target_size, "targetSize");
    GPU_GIF_UNIFORM(source_size, "sourceSize");
    GPU_GIF_UNIFORM(first, "firstTexture");
    GPU_GIF_UNIFORM(second, "secondTexture");
    GPU_GIF_UNIFORM(third, "thirdTexture");
    GPU_GIF_UNIFORM(palette, "paletteTexture");
    GPU_GIF_UNIFORM(palette_row, "paletteRow");
    GPU_GIF_UNIFORM(mode, "composeMode");
    GPU_GIF_UNIFORM(transparent, "transparentIndex");
#undef GPU_GIF_UNIFORM
    if(glGetError() != GL_NO_ERROR) goto failed;
    gpu_DeleteShader(vertex);
    gpu_DeleteShader(fragment);
    gpu_log("Native animated GIF rendering enabled: indexed patch uploads, GPU palette lookup and exact RGB stream composition.");
    return 1;
failed:
    if(vertex) gpu_DeleteShader(vertex);
    if(fragment) gpu_DeleteShader(fragment);
    if(gif_program) gpu_DeleteProgram(gif_program);
    gif_program = 0;
    native_failure = EP_FALLBACK_RESOURCE;
    gpu_log("WARNING: Native GIF shader unavailable; GIF composition is disabled without CPU palette conversion or merging.");
    gpu_gl_invalidate_state();
    return 0;
}

/*
 * Damon V. Caskey
 * 2026-11-20
 * Retire the context's shared GIF program. Index textures belong to their
 * RGB32 canvas images and follow the normal screen release/preservation path.
 */
static void gpu_gif_shutdown(void)
{
    if(gif_program)
    {
        gpu_gl_invalidate_state();
        gpu_DeleteProgram(gif_program);
    }
    gif_program = 0;
    gif_program_attempted = 0;
    memset(&gif_uniforms, 0, sizeof(gif_uniforms));
}

/*
 * Damon V. Caskey
 * 2026-11-20
 * Transfer only the visible index rectangle, including odd-width source
 * rows, into one reusable byte texture. Capacity only grows, avoiding
 * reallocations as optimized GIF patch sizes vary. No palette expansion or
 * retained CPU pointer is required; failure leaves the RGB canvas unchanged.
 */
static int gpu_gif_upload_indices(gpu_image *target, const gpu_indexed_frame *frame,
                                  int source_x, int source_y, int width, int height)
{
    GLuint texture = target->gif_indices;
    int replace = !texture || target->gif_width < width || target->gif_height < height;
    int texture_width = target->gif_width > width ? target->gif_width : width;
    int texture_height = target->gif_height > height ? target->gif_height : height;
    const unsigned char *pixels = frame->indices + (size_t)source_y * frame->width + source_x;
    ep_scope upload_scope;
    if(replace)
    {
        texture = gpu_new_texture(texture_width, texture_height, GPU_INDEX_INTERNAL_FORMAT,
                                  GPU_INDEX_FORMAT, GL_UNSIGNED_BYTE, NULL);
        if(!texture) return 0;
    }
    upload_scope = engine_profile_span_begin();
    gpu_edit_texture(GPU_GIF_FIRST_UNIT, texture);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    glPixelStorei(GL_UNPACK_ROW_LENGTH, frame->width);
    glPixelStorei(GL_UNPACK_SKIP_ROWS, 0);
    glPixelStorei(GL_UNPACK_SKIP_PIXELS, 0);
    glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, width, height,
                   GPU_INDEX_FORMAT, GL_UNSIGNED_BYTE, pixels);
    glPixelStorei(GL_UNPACK_ROW_LENGTH, 0);
    engine_profile_span_end(upload_scope, EP_SPAN_UPLOAD);
    if(glGetError() != GL_NO_ERROR)
    {
        native_failure = EP_FALLBACK_RESOURCE;
        gpu_gl_invalidate_state();
        if(replace) glDeleteTextures(1, &texture);
        return 0;
    }
    if(replace)
    {
        if(target->gif_indices)
        {
            gpu_gl_invalidate_state();
            glDeleteTextures(1, &target->gif_indices);
        }
        else
        {
            ++stats.gif_frame_resources;
        }
        target->gif_indices = texture;
        target->gif_width = texture_width;
        target->gif_height = texture_height;
    }
    ++stats.uploads;
    ++stats.gif_frame_uploads;
    engine_profile_count(EP_COUNT_IMAGE_UPLOADS, 1);
    engine_profile_count(EP_COUNT_IMAGE_UPLOAD_BYTES, (uint64_t)width * height);
    return 1;
}

/*
 * Damon V. Caskey
 * 2026-11-20
 * Submit one prepared GIF operation in painter order. Independent samplers
 * avoid framebuffer feedback, and discarded transparent fragments preserve
 * prior canvas pixels without a destination copy or CPU readback.
 */
static int gpu_gif_submit(gpu_image *target, GLuint first, GLuint second, GLuint third,
                          int width, int height, gpu_gif_mode mode, int transparent,
                          const gpu_vertex vertices[GPU_GIF_QUAD_VERTICES])
{
    size_t stream_first = 0;
    uint64_t previous_state_changes = stats.state_changes;
    uint64_t previous_state_reuses = stats.state_reuses;
    ep_scope state_scope, submit_scope;
    quad_count = 0;
    if(!gpu_collect_quad(vertices, 0, NULL)) return 0;
    submit_scope = engine_profile_span_begin();
    if(!gpu_upload_geometry(&stream_first))
    {
        engine_profile_span_end(submit_scope, EP_SPAN_GPU_SUBMIT);
        return 0;
    }
    engine_profile_span_end(submit_scope, EP_SPAN_GPU_SUBMIT);

    state_scope = engine_profile_span_begin();
    gpu_bind_framebuffer(target->framebuffer);
    gpu_set_viewport(target->width, target->height);
    gpu_set_scissor_enabled(0);
    gpu_set_draw_raster(0);
    gpu_set_color_mask();
    gpu_UseProgram(gif_program);
    gl_state.program = gif_program;
    gl_state.program_valid = 1;
    ++stats.state_changes;
    gpu_bind_texture(GPU_GIF_FIRST_UNIT, first);
    gpu_bind_texture(GPU_GIF_SECOND_UNIT, second);
    gpu_bind_texture(GPU_GIF_THIRD_UNIT, third);
    gpu_bind_texture(GPU_GIF_PALETTE_UNIT, palette_texture);
    gpu_select_texture_unit(GPU_GIF_FIRST_UNIT);
    gpu_bind_geometry();
    gpu_Uniform2f(gif_uniforms.target_size, (float)target->width, (float)target->height);
    gpu_Uniform2f(gif_uniforms.source_size, (float)width, (float)height);
    gpu_Uniform1i(gif_uniforms.first, GPU_GIF_FIRST_UNIT);
    gpu_Uniform1i(gif_uniforms.second, GPU_GIF_SECOND_UNIT);
    gpu_Uniform1i(gif_uniforms.third, GPU_GIF_THIRD_UNIT);
    gpu_Uniform1i(gif_uniforms.palette, GPU_GIF_PALETTE_UNIT);
    gpu_Uniform1f(gif_uniforms.palette_row,
                  ((float)(palette_selected_slot == GPU_PALETTE_NO_SLOT
                           ? 0 : palette_selected_slot) + 0.5f) / GPU_PALETTE_CACHE_CAPACITY);
    gpu_Uniform1i(gif_uniforms.mode, mode);
    gpu_Uniform1i(gif_uniforms.transparent, transparent);
    stats.state_changes += GPU_GIF_UNIFORM_CALLS;
    if(glGetError() != GL_NO_ERROR)
    {
        engine_profile_span_end(state_scope, EP_SPAN_GPU_STATE);
        native_failure = EP_FALLBACK_RESOURCE;
        gpu_gl_invalidate_state();
        return 0;
    }
    engine_profile_span_end(state_scope, EP_SPAN_GPU_STATE);

    submit_scope = engine_profile_span_begin();
    gpu_DrawElements(GL_TRIANGLES, GPU_GIF_QUAD_INDICES, GL_UNSIGNED_INT,
                     (const void *)(uintptr_t)(stream_first * GPU_GIF_QUAD_INDICES * sizeof(GLuint)));
    if(glGetError() != GL_NO_ERROR) gpu_fatal("animated GIF composition");
    engine_profile_span_end(submit_scope, EP_SPAN_GPU_SUBMIT);
    target->gpu_dirty = 1;
    target->cpu_dirty = 0;
    ++stats.draws;
    engine_profile_count(EP_COUNT_NATIVE_DRAWS, 1);
    engine_profile_count(EP_COUNT_NATIVE_QUADS, 1);
    engine_profile_count(EP_COUNT_NATIVE_BATCHES, 1);
    engine_profile_count(EP_COUNT_GPU_STATE_CHANGES, stats.state_changes - previous_state_changes);
    engine_profile_count(EP_COUNT_GPU_STATE_REUSES, stats.state_reuses - previous_state_reuses);
    return 1;
}

/*
 * Damon V. Caskey
 * 2026-11-20
 * Composite a decoded patch with independent palette-index transparency.
 * Clip in wide integers before offsets or texture allocation; this permits
 * large offscreen descriptors while uploading only the visible source bytes.
 */
static int gpu_gif_compose_body(s_screen *dest, const gpu_indexed_frame *frame)
{
    gpu_image *target;
    gpu_vertex vertices[GPU_GIF_QUAD_VERTICES];
    int64_t left, top, right, bottom;
    int width, height, source_x, source_y, discard_destination;
    native_failure = EP_FALLBACK_OTHER;
    if(!dest || dest->pixelformat != PIXEL_32)
    {
        native_failure = EP_FALLBACK_TARGET_FORMAT;
        goto failed;
    }
    if(!frame || !frame->indices || !frame->palette ||
       frame->transparent < GPU_INDEXED_OPAQUE || frame->transparent > GPU_INDEXED_MAX_INDEX ||
       frame->width <= 0 || frame->height <= 0 ||
       (size_t)frame->width > SIZE_MAX / (size_t)frame->height ||
       dest->width <= 0 || dest->height <= 0 ||
       dest->width > maximum_texture_size || dest->height > maximum_texture_size)
    {
        native_failure = EP_FALLBACK_IMAGE_SIZE;
        goto failed;
    }
    left = frame->x < 0 ? 0 : frame->x;
    top = frame->y < 0 ? 0 : frame->y;
    right = (int64_t)frame->x + frame->width;
    bottom = (int64_t)frame->y + frame->height;
    if(right > dest->width) right = dest->width;
    if(bottom > dest->height) bottom = dest->height;
    if(right <= left || bottom <= top) return 1;
    width = (int)(right - left);
    height = (int)(bottom - top);
    source_x = (int)(left - frame->x);
    source_y = (int)(top - frame->y);
    discard_destination = frame->transparent == GPU_INDEXED_OPAQUE &&
                          !left && !top && right == dest->width && bottom == dest->height;
    if(!gpu_gif_program_ready() || !gpu_set_palette(frame->palette)) goto failed;
    target = gpu_screen_image(dest, !discard_destination);
    if(!target || !gpu_gif_upload_indices(target, frame, source_x, source_y, width, height))
        goto failed;
    vertices[0] = (gpu_vertex){ (float)left, (float)top, 0.0f, 0.0f };
    vertices[1] = (gpu_vertex){ (float)right, (float)top, (float)width, 0.0f };
    vertices[2] = (gpu_vertex){ (float)right, (float)bottom, (float)width, (float)height };
    vertices[3] = (gpu_vertex){ (float)left, (float)bottom, 0.0f, (float)height };
    if(!gpu_gif_submit(target, target->gif_indices, white_texture, white_texture,
                       target->gif_width, target->gif_height, GPU_GIF_INDEXED, frame->transparent, vertices))
        goto failed;
    ++stats.gif_frame_draws;
    return 1;
failed:
    engine_profile_fallback(native_failure);
    ++stats.fallback_draws;
    return 0;
}

/*
 * Damon V. Caskey
 * 2026-11-20
 * Hold one owning-context lifetime throughout indexed patch composition.
 */
static int gpu_gif_compose(s_screen *dest, const gpu_indexed_frame *frame)
{
    int result;
    if(!gpu_context_ready()) return 0;
    ++context_guard_busy;
    result = gpu_gif_compose_body(dest, frame);
    --context_guard_busy;
    return result;
}

/*
 * Damon V. Caskey
 * 2026-11-20
 * Merge every RGB bit from three public GIF canvases. Reading resident
 * versions preserves script edits, and a GPU snapshot supports target/source
 * aliasing without changing the original bytewise OR semantics.
 */
static int gpu_gif_merge_body(s_screen *dest, s_screen *red, s_screen *green, s_screen *blue)
{
    gpu_image *target, *first, *second, *third;
    GLuint first_texture, second_texture, third_texture;
    gpu_vertex vertices[GPU_GIF_QUAD_VERTICES];
    int rectangle[4], self_draw;
    native_failure = EP_FALLBACK_OTHER;
    if(!dest || !red || !green || !blue || dest->pixelformat != PIXEL_32 ||
       red->pixelformat != PIXEL_32 || green->pixelformat != PIXEL_32 ||
       blue->pixelformat != PIXEL_32)
    {
        native_failure = EP_FALLBACK_SOURCE_FORMAT;
        goto failed;
    }
    if(dest->width <= 0 || dest->height <= 0 ||
       red->width != dest->width || red->height != dest->height ||
       green->width != dest->width || green->height != dest->height ||
       blue->width != dest->width || blue->height != dest->height)
    {
        native_failure = EP_FALLBACK_IMAGE_SIZE;
        goto failed;
    }
    if(!gpu_gif_program_ready()) goto failed;
    first = gpu_screen_image(red, 1);
    second = gpu_screen_image(green, 1);
    third = gpu_screen_image(blue, 1);
    target = gpu_screen_image(dest, 0);
    if(!first || !second || !third || !target) goto failed;
    self_draw = dest == red || dest == green || dest == blue;
    if(self_draw)
    {
        rectangle[0] = rectangle[1] = 0;
        rectangle[2] = dest->width;
        rectangle[3] = dest->height;
        if(!gpu_snapshot_target(target, rectangle, 1)) goto failed;
    }
    first_texture = first == target ? target->snapshot : first->texture;
    second_texture = second == target ? target->snapshot : second->texture;
    third_texture = third == target ? target->snapshot : third->texture;
    vertices[0] = (gpu_vertex){ 0.0f, 0.0f, 0.0f, 0.0f };
    vertices[1] = (gpu_vertex){ (float)dest->width, 0.0f, (float)dest->width, 0.0f };
    vertices[2] = (gpu_vertex){ (float)dest->width, (float)dest->height,
                                (float)dest->width, (float)dest->height };
    vertices[3] = (gpu_vertex){ 0.0f, (float)dest->height, 0.0f, (float)dest->height };
    if(!gpu_gif_submit(target, first_texture, second_texture, third_texture,
                       dest->width, dest->height, GPU_GIF_MERGE, GPU_INDEXED_OPAQUE, vertices))
        goto failed;
    ++stats.gif_merge_draws;
    return 1;
failed:
    engine_profile_fallback(native_failure);
    ++stats.fallback_draws;
    return 0;
}

/*
 * Damon V. Caskey
 * 2026-11-20
 * Hold one owning-context lifetime throughout the three-source merge.
 */
static int gpu_gif_merge(s_screen *dest, s_screen *red, s_screen *green, s_screen *blue)
{
    int result;
    if(!gpu_context_ready()) return 0;
    ++context_guard_busy;
    result = gpu_gif_merge_body(dest, red, green, blue);
    --context_guard_busy;
    return result;
}

/*
 * Damon V. Caskey
 * 2026-11-16
 * Compile the common output-filter equations only when an active filter is
 * presented. Failure disables this pass without retiring scene resources.
 */
static int gpu_output_filter_program_ready(void)
{
    GLuint vertex = 0, fragment = 0;
    GLint linked = 0;
    char message[4096];
    if(output_filter_program) return 1;
    if(output_filter_program_attempted) return 0;
    output_filter_program_attempted = 1;
    vertex = gpu_compile_shader(GL_VERTEX_SHADER, gpu_vertex_shader_source);
    fragment = gpu_compile_shader(GL_FRAGMENT_SHADER, gpu_output_filter_fragment_shader_source);
    if(!vertex || !fragment) goto failed;
    output_filter_program = gpu_CreateProgram();
    if(!output_filter_program) goto failed;
    gpu_AttachShader(output_filter_program, vertex);
    gpu_AttachShader(output_filter_program, fragment);
    gpu_BindAttribLocation(output_filter_program, GPU_POSITION_ATTRIBUTE, "vertexPosition");
    gpu_BindAttribLocation(output_filter_program, GPU_TEXCOORD_ATTRIBUTE, "vertexTexcoord");
    gpu_BindAttribLocation(output_filter_program, GPU_CURVE_DEPTH_ATTRIBUTE, "vertexDepth");
    gpu_LinkProgram(output_filter_program);
    gpu_GetProgramiv(output_filter_program, GL_LINK_STATUS, &linked);
    if(!linked)
    {
        message[0] = '\0';
        gpu_GetProgramInfoLog(output_filter_program, sizeof(message), NULL, message);
        message[sizeof(message) - 1] = '\0';
        gpu_log("WARNING: Native output-filter shader link failed.\n\tDriver diagnostic:\n%s",
                message[0] ? message : "not provided");
        goto failed;
    }
#define GPU_OUTPUT_FILTER_UNIFORM(member, name) \
    do { output_filter_uniforms.member = gpu_GetUniformLocation(output_filter_program, name); \
         if(output_filter_uniforms.member < 0) goto failed; } while(0)
    GPU_OUTPUT_FILTER_UNIFORM(target_size, "targetSize");
    GPU_OUTPUT_FILTER_UNIFORM(source_size, "sourceSize");
    GPU_OUTPUT_FILTER_UNIFORM(source, "sourceTexture");
    GPU_OUTPUT_FILTER_UNIFORM(mode, "filterMode");
#undef GPU_OUTPUT_FILTER_UNIFORM
    if(glGetError() != GL_NO_ERROR) goto failed;
    gpu_DeleteShader(vertex);
    gpu_DeleteShader(fragment);
    gpu_log("Native output filters enabled: six RGB8 filters, one reusable 2x RGBA8 target, no scene readback.");
    return 1;
failed:
    if(vertex) gpu_DeleteShader(vertex);
    if(fragment) gpu_DeleteShader(fragment);
    if(output_filter_program) gpu_DeleteProgram(output_filter_program);
    output_filter_program = 0;
    native_failure = EP_FALLBACK_RESOURCE;
    gpu_log("WARNING: Native output-filter shader unavailable; filtered presentation is disabled without CPU retry.");
    gpu_gl_invalidate_state();
    return 0;
}

/*
 * Damon V. Caskey
 * 2026-11-16
 * Reuse one exact-size intermediate across frames and filter choices. Build
 * replacements completely before retiring the previous usable allocation.
 */
static int gpu_output_filter_target_ready(int width, int height)
{
    GLuint texture = 0, framebuffer = 0;
    GLenum status, error;
    if(output_filter_texture && output_filter_framebuffer &&
       output_filter_width == width && output_filter_height == height) return 1;
    texture = gpu_new_texture(width, height, GL_RGBA8, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
    if(!texture) goto failed;
    gpu_GenFramebuffers(1, &framebuffer);
    if(!framebuffer) goto failed;
    gpu_bind_framebuffer(framebuffer);
    gpu_FramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, texture, 0);
    status = gpu_CheckFramebufferStatus(GL_FRAMEBUFFER);
    error = glGetError();
    if(status != GL_FRAMEBUFFER_COMPLETE || error != GL_NO_ERROR) goto failed;

    /* Deleting old names invalidates binding assumptions even if the driver
     * immediately reuses those names for another scene or presentation owner. */
    gpu_gl_invalidate_state();
    if(output_filter_framebuffer) gpu_DeleteFramebuffers(1, &output_filter_framebuffer);
    if(output_filter_texture) glDeleteTextures(1, &output_filter_texture);
    output_filter_texture = texture;
    output_filter_framebuffer = framebuffer;
    output_filter_width = width;
    output_filter_height = height;
    ++stats.output_filter_allocations;
    stats.output_filter_resources = 1;
    return 1;
failed:
    gpu_gl_invalidate_state();
    if(framebuffer) gpu_DeleteFramebuffers(1, &framebuffer);
    if(texture) glDeleteTextures(1, &texture);
    native_failure = EP_FALLBACK_RESOURCE;
    return 0;
}

/*
 * Damon V. Caskey
 * 2026-11-16
 * Retire the recreatable presentation target without downloading its pixels.
 * Context replacement recreates both the program and target on first use.
 */
static void gpu_output_filter_shutdown(void)
{
    gpu_gl_invalidate_state();
    if(output_filter_framebuffer) gpu_DeleteFramebuffers(1, &output_filter_framebuffer);
    if(output_filter_texture) glDeleteTextures(1, &output_filter_texture);
    if(output_filter_program) gpu_DeleteProgram(output_filter_program);
    output_filter_framebuffer = output_filter_texture = output_filter_program = 0;
    output_filter_width = output_filter_height = 0;
    output_filter_program_attempted = output_filter_warning = 0;
    stats.output_filter_resources = 0;
    memset(&output_filter_uniforms, 0, sizeof(output_filter_uniforms));
}

/*
 * Damon V. Caskey
 * 2026-11-15
 * Compile the shared movie program on first use. A rejected movie shader
 * leaves scene rendering available and remains rejected for this context.
 */
static int gpu_movie_program_ready(void)
{
    GLuint vertex = 0, fragment = 0;
    GLint linked = 0;
    char message[4096];
    if(movie_program) return 1;
    if(movie_program_attempted) return 0;
    movie_program_attempted = 1;
    vertex = gpu_compile_shader(GL_VERTEX_SHADER, gpu_vertex_shader_source);
    fragment = gpu_compile_shader(GL_FRAGMENT_SHADER, gpu_movie_fragment_shader_source);
    if(!vertex || !fragment) goto failed;
    movie_program = gpu_CreateProgram();
    if(!movie_program) goto failed;
    gpu_AttachShader(movie_program, vertex);
    gpu_AttachShader(movie_program, fragment);
    gpu_BindAttribLocation(movie_program, GPU_POSITION_ATTRIBUTE, "vertexPosition");
    gpu_BindAttribLocation(movie_program, GPU_TEXCOORD_ATTRIBUTE, "vertexTexcoord");
    gpu_BindAttribLocation(movie_program, GPU_CURVE_DEPTH_ATTRIBUTE, "vertexDepth");
    gpu_LinkProgram(movie_program);
    gpu_GetProgramiv(movie_program, GL_LINK_STATUS, &linked);
    if(!linked)
    {
        message[0] = '\0';
        gpu_GetProgramInfoLog(movie_program, sizeof(message), NULL, message);
        message[sizeof(message) - 1] = '\0';
        gpu_log("WARNING: Native movie shader link failed.\n\tDriver diagnostic:\n%s",
                message[0] ? message : "not provided");
        goto failed;
    }
#define GPU_MOVIE_UNIFORM(member, name) \
    do { movie_uniforms.member = gpu_GetUniformLocation(movie_program, name); \
         if(movie_uniforms.member < 0) goto failed; } while(0)
    GPU_MOVIE_UNIFORM(target_size, "targetSize");
    GPU_MOVIE_UNIFORM(source_size, "sourceSize");
    GPU_MOVIE_UNIFORM(y, "yTexture");
    GPU_MOVIE_UNIFORM(u, "uTexture");
    GPU_MOVIE_UNIFORM(v, "vTexture");
    GPU_MOVIE_UNIFORM(resample, "resampleMode");
    GPU_MOVIE_UNIFORM(black_filter, "blackFilter");
    GPU_MOVIE_UNIFORM(gamma, "movieGamma");
    GPU_MOVIE_UNIFORM(brightness, "movieBrightness");
#undef GPU_MOVIE_UNIFORM
    if(glGetError() != GL_NO_ERROR) goto failed;
    gpu_DeleteShader(vertex);
    gpu_DeleteShader(fragment);
    gpu_log("Native movie rendering enabled: retained YUV420 planes, direct GPU conversion and static resampling.");
    return 1;
failed:
    if(vertex) gpu_DeleteShader(vertex);
    if(fragment) gpu_DeleteShader(fragment);
    if(movie_program) gpu_DeleteProgram(movie_program);
    movie_program = 0;
    native_failure = EP_FALLBACK_RESOURCE;
    gpu_log("WARNING: Native movie shader unavailable; movie drawing is disabled without CPU conversion or rendering retry.");
    gpu_gl_invalidate_state();
    return 0;
}

/*
 * Damon V. Caskey
 * 2026-11-15
 * Delete one decoder owner's retained planes before its identity is reused.
 * No color conversion or readback is needed to discard a recreatable source.
 */
static void gpu_movie_release(const void *owner)
{
    gpu_movie_source **link = &movie_sources;
    while(*link)
    {
        gpu_movie_source *entry = *link;
        if(entry->owner == owner)
        {
            SDL_GLContext owner_context = renderer_context;
            uint64_t owner_generation = renderer_generation;
            *link = entry->next;
            gpu_gl_invalidate_state();
            if(gpu_context_ready() && renderer_context == owner_context &&
               renderer_generation == owner_generation)
            {
                glDeleteTextures(3, entry->texture);
                free(entry);
            }
            else if(renderer_context == owner_context && renderer_generation == owner_generation)
            {
                entry->owner = NULL;
                entry->next = retired_movie_sources;
                retired_movie_sources = entry;
            }
            else
                free(entry);
            if(renderer_context == owner_context && renderer_generation == owner_generation &&
               stats.movie_resources)
                --stats.movie_resources;
            return;
        }
        link = &entry->next;
    }
}

/*
 * Damon V. Caskey
 * 2026-11-15
 * Retire all movie resources while their GL context still exists. Decoder
 * frames remain CPU-owned and can repopulate a replacement context lazily.
 */
static void gpu_movie_shutdown(void)
{
    while(movie_sources) gpu_movie_release(movie_sources->owner);
    if(movie_program) gpu_DeleteProgram(movie_program);
    movie_program = 0;
    movie_program_attempted = movie_present_warning = 0;
    memset(&movie_uniforms, 0, sizeof(movie_uniforms));
}

/*
 * Damon V. Caskey
 * 2026-11-15
 * Reuse one complete uploaded frame per stable owner and generation. Source
 * addresses are borrowed only for these synchronous, tightly packed uploads.
 */
static gpu_movie_source *gpu_movie_upload(const gpu_yuv_source *source)
{
    gpu_movie_source *entry = movie_sources;
    const unsigned char *planes[3] = { source->y, source->u, source->v };
    int plane;
    ep_scope upload_scope;
    while(entry && entry->owner != source->owner) entry = entry->next;
    if(entry && (entry->width != source->width || entry->height != source->height))
    {
        gpu_movie_release(source->owner);
        entry = NULL;
    }
    if(!entry)
    {
        entry = (gpu_movie_source *)calloc(1, sizeof(*entry));
        if(!entry)
        {
            native_failure = EP_FALLBACK_RESOURCE;
            return NULL;
        }
        entry->owner = source->owner;
        entry->width = source->width;
        entry->height = source->height;
        for(plane = 0; plane < 3; ++plane)
        {
            int width = source->width / (plane ? 2 : 1);
            int height = source->height / (plane ? 2 : 1);
            entry->texture[plane] = gpu_new_texture(width, height, GPU_INDEX_INTERNAL_FORMAT,
                                                    GPU_INDEX_FORMAT, GL_UNSIGNED_BYTE, NULL);
            if(!entry->texture[plane]) break;
            /* Linear plane filtering is the original hardware movie policy.
             * Other kernels sample exact centers through this same storage. */
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
            if(glGetError() != GL_NO_ERROR) break;
        }
        if(plane != 3)
        {
            gpu_gl_invalidate_state();
            glDeleteTextures(3, entry->texture);
            free(entry);
            native_failure = EP_FALLBACK_RESOURCE;
            return NULL;
        }
        entry->next = movie_sources;
        movie_sources = entry;
        ++stats.movie_resources;
    }
    if(entry->uploaded && entry->generation == source->generation)
    {
        ++stats.movie_cache_hits;
        return entry;
    }

    /* An interrupted update must never publish a mixture of two frames.
     * Retrying reuploads all planes before this generation becomes visible. */
    entry->uploaded = 0;
    upload_scope = engine_profile_span_begin();
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    glPixelStorei(GL_UNPACK_ROW_LENGTH, 0);
    glPixelStorei(GL_UNPACK_SKIP_ROWS, 0);
    glPixelStorei(GL_UNPACK_SKIP_PIXELS, 0);
    for(plane = 0; plane < 3; ++plane)
    {
        int width = source->width / (plane ? 2 : 1);
        int height = source->height / (plane ? 2 : 1);
        gpu_edit_texture(plane, entry->texture[plane]);
        glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, width, height,
                       GPU_INDEX_FORMAT, GL_UNSIGNED_BYTE, planes[plane]);
        if(glGetError() != GL_NO_ERROR)
        {
            engine_profile_span_end(upload_scope, EP_SPAN_UPLOAD);
            native_failure = EP_FALLBACK_RESOURCE;
            gpu_gl_invalidate_state();
            return NULL;
        }
        ++stats.uploads;
        engine_profile_count(EP_COUNT_IMAGE_UPLOADS, 1);
        engine_profile_count(EP_COUNT_IMAGE_UPLOAD_BYTES, (uint64_t)width * height);
    }
    engine_profile_span_end(upload_scope, EP_SPAN_UPLOAD);
    entry->generation = source->generation;
    entry->uploaded = 1;
    ++stats.movie_uploads;
    return entry;
}

/*
 * Damon V. Caskey
 * 2026-11-15
 * Validate decoded storage and every movie draw value before GL allocation or
 * target ownership changes. Movie color stays RGB32 and decoder planes 8-bit.
 */
static int gpu_movie_parameters_valid(const gpu_yuv_source *source,
                                       const gpu_movie_draw *draw)
{
    if(!initialized || !source || !draw || !source->owner ||
       !source->y || !source->u || !source->v ||
       source->width < 2 || source->height < 2 ||
       source->width > maximum_texture_size || source->height > maximum_texture_size ||
       (source->width & 1) || (source->height & 1) ||
       draw->width <= 0 || draw->height <= 0 ||
       draw->resample < DC_RESAMPLE_NEAREST || draw->resample >= DC_RESAMPLE_END ||
       !isfinite(draw->gamma) || !isfinite(draw->brightness) ||
       draw->gamma < -1.0f || draw->gamma > 1.0f ||
       draw->brightness < -1.0f || draw->brightness > 1.0f)
    {
        native_failure = EP_FALLBACK_SOURCE_FORMAT;
        return 0;
    }
    return 1;
}

/*
 * Damon V. Caskey
 * 2026-11-15
 * Clip in double precision before making float vertices, retaining signed
 * placement and extreme requested extents without overflowing integer sums.
 * Window coordinates preserve the old projection and reversed movie Y axis.
 */
static int gpu_movie_vertices(const gpu_yuv_source *source, const gpu_movie_draw *draw,
                               int width, int height, int window_target,
                               gpu_vertex vertices[4])
{
    double left = draw->x, bottom = draw->y;
    double right = left + draw->width, top = bottom + draw->height;
    double clipped_left, clipped_right, clipped_bottom, clipped_top;
    double u0, u1, v0, v1;
    if(window_target)
    {
        /* The old projection has no defined span for a one-pixel axis.
         * Use ordinary pixel edges on that axis so tiny windows still draw. */
        double inset_x = width > 1 ? 1.0 : 0.0;
        double inset_y = height > 1 ? 1.0 : 0.0;
        double scale_x = width > 1 ? (double)width / (width - 1) : 1.0;
        double scale_y = height > 1 ? (double)height / (height - 1) : 1.0;
        right = (right - inset_x) * scale_x;
        top = (top - inset_y) * scale_y;
        left *= scale_x;
        bottom *= scale_y;
    }
    if(right <= left || top <= bottom) return 0;
    clipped_left = left < 0.0 ? 0.0 : left;
    clipped_bottom = bottom < 0.0 ? 0.0 : bottom;
    clipped_right = right > width ? width : right;
    clipped_top = top > height ? height : top;
    if(clipped_left >= clipped_right || clipped_bottom >= clipped_top) return 0;
    u0 = (clipped_left - left) / (right - left) * source->width;
    u1 = (clipped_right - left) / (right - left) * source->width;
    v0 = (clipped_bottom - bottom) / (top - bottom) * source->height;
    v1 = (clipped_top - bottom) / (top - bottom) * source->height;
    if(window_target)
    {
        v0 = source->height - v0;
        v1 = source->height - v1;
    }
    vertices[0] = (gpu_vertex){ (float)clipped_left, (float)clipped_bottom, (float)u0, (float)v0 };
    vertices[1] = (gpu_vertex){ (float)clipped_right, (float)clipped_bottom, (float)u1, (float)v0 };
    vertices[2] = (gpu_vertex){ (float)clipped_right, (float)clipped_top, (float)u1, (float)v1 };
    vertices[3] = (gpu_vertex){ (float)clipped_left, (float)clipped_top, (float)u0, (float)v1 };
    return 1;
}

/*
 * Damon V. Caskey
 * 2026-11-15
 * Draw filtered decoder planes directly into an existing RGB target or the
 * window. Resource and state preparation finish before the first pixel write.
 */
static int gpu_movie_render(s_screen *destination, const gpu_yuv_source *source,
                             const gpu_movie_draw *draw, int width, int height)
{
    gpu_movie_source *movie = NULL;
    gpu_image *target = NULL;
    gpu_vertex vertices[4];
    int visible, discard_destination;
    size_t stream_first = 0;
    ep_scope state_scope, submit_scope;
    uint64_t previous_state_changes = stats.state_changes;
    uint64_t previous_state_reuses = stats.state_reuses;
    native_failure = EP_FALLBACK_OTHER;
    if(!gpu_movie_parameters_valid(source, draw)) goto failed;
    if(width <= 0 || height <= 0 ||
       (destination && (destination->pixelformat != PIXEL_32 ||
                        width > maximum_texture_size || height > maximum_texture_size)))
    {
        native_failure = EP_FALLBACK_TARGET_FORMAT;
        goto failed;
    }
    visible = gpu_movie_vertices(source, draw, width, height, !destination, vertices);
    if(!visible && destination) return 1;
    if(!gpu_movie_program_ready()) goto failed;
    if(visible)
    {
        movie = gpu_movie_upload(source);
        if(!movie) goto failed;
        quad_count = 0;
        if(!gpu_collect_quad(vertices, 0, NULL)) goto failed;
        submit_scope = engine_profile_span_begin();
        if(!gpu_upload_geometry(&stream_first))
        {
            engine_profile_span_end(submit_scope, EP_SPAN_GPU_SUBMIT);
            goto failed;
        }
        engine_profile_span_end(submit_scope, EP_SPAN_GPU_SUBMIT);
    }
    if(destination)
    {
        discard_destination = draw->x <= 0 && draw->y <= 0 &&
                              (int64_t)draw->x + draw->width >= width &&
                              (int64_t)draw->y + draw->height >= height;
        target = gpu_screen_image(destination, !discard_destination);
        if(!target) goto failed;
    }

    state_scope = engine_profile_span_begin();
    gpu_bind_framebuffer(target ? target->framebuffer : 0);
    gpu_set_viewport(width, height);
    gpu_set_scissor_enabled(0);
    gpu_set_draw_raster(0);
    gpu_set_color_mask();
    if(!destination) gpu_set_clear_color();
    if(visible)
    {
        gpu_UseProgram(movie_program);
        gl_state.program = movie_program;
        gl_state.program_valid = 1;
        ++stats.state_changes;
        gpu_bind_texture(0, movie->texture[0]);
        gpu_bind_texture(1, movie->texture[1]);
        gpu_bind_texture(2, movie->texture[2]);
        gpu_select_texture_unit(0);
        gpu_bind_geometry();
        gpu_Uniform2f(movie_uniforms.target_size, (float)width, (float)height);
        gpu_Uniform2f(movie_uniforms.source_size, (float)source->width, (float)source->height);
        gpu_Uniform1i(movie_uniforms.y, 0);
        gpu_Uniform1i(movie_uniforms.u, 1);
        gpu_Uniform1i(movie_uniforms.v, 2);
        gpu_Uniform1i(movie_uniforms.resample, draw->resample);
        gpu_Uniform1i(movie_uniforms.black_filter, draw->black_filter != 0);
        gpu_Uniform1f(movie_uniforms.gamma, draw->gamma);
        gpu_Uniform1f(movie_uniforms.brightness, draw->brightness);
        stats.state_changes += 9;
    }
    if(glGetError() != GL_NO_ERROR)
    {
        engine_profile_span_end(state_scope, EP_SPAN_GPU_STATE);
        native_failure = EP_FALLBACK_RESOURCE;
        gpu_gl_invalidate_state();
        goto failed;
    }
    engine_profile_span_end(state_scope, EP_SPAN_GPU_STATE);

    submit_scope = engine_profile_span_begin();
    if(!destination) glClear(GL_COLOR_BUFFER_BIT);
    if(visible)
    {
        gpu_DrawElements(GL_TRIANGLES, 6, GL_UNSIGNED_INT,
                         (const void *)(uintptr_t)(stream_first * 6 * sizeof(GLuint)));
    }
    if(glGetError() != GL_NO_ERROR) gpu_fatal("movie draw");
    engine_profile_span_end(submit_scope, EP_SPAN_GPU_SUBMIT);
    if(target)
    {
        target->gpu_dirty = 1;
        target->cpu_dirty = 0;
    }
    if(visible)
    {
        ++stats.movie_draws;
        ++stats.draws;
        engine_profile_count(EP_COUNT_NATIVE_DRAWS, 1);
        engine_profile_count(EP_COUNT_NATIVE_QUADS, 1);
        engine_profile_count(EP_COUNT_NATIVE_BATCHES, 1);
    }
    engine_profile_count(EP_COUNT_GPU_STATE_CHANGES, stats.state_changes - previous_state_changes);
    engine_profile_count(EP_COUNT_GPU_STATE_REUSES, stats.state_reuses - previous_state_reuses);
    return 1;
failed:
    engine_profile_fallback(native_failure);
    ++stats.fallback_draws;
    return 0;
}

/*
 * Damon V. Caskey
 * 2026-11-15
 * Preserve caller-owned screen layering: only the clipped movie rectangle
 * changes, with no global drawmethod, implicit clear, or CPU pixel access.
 */
static int gpu_movie_draw_screen_body(s_screen *destination, const gpu_yuv_source *source,
                                  const gpu_movie_draw *draw)
{
    if(!destination) return 0;
    return gpu_movie_render(destination, source, draw, destination->width, destination->height);
}

static int gpu_movie_draw_screen(s_screen *destination, const gpu_yuv_source *source,
                                  const gpu_movie_draw *draw)
{
    int result;
    if(!gpu_context_ready()) return 0;
    ++context_guard_busy;
    result = gpu_movie_draw_screen_body(destination, source, draw);
    --context_guard_busy;
    return result;
}

/*
 * Damon V. Caskey
 * 2026-11-15
 * Present at the window's native resolution while keeping scene rendering
 * active. Border clearing occurs only after all required setup succeeds.
 */
static int gpu_gl_present_yuv_body(const gpu_yuv_source *source, const gpu_movie_draw *draw,
                       int viewport_width, int viewport_height)
{
    int result;
    gpu_gl_prepare_present();
    result = gpu_movie_render(NULL, source, draw, viewport_width, viewport_height);
    if(!result && !movie_present_warning)
    {
        movie_present_warning = 1;
        gpu_log("WARNING: Native movie presentation unavailable or rejected; presentation skipped without CPU retry.");
    }
    return result;
}

int gpu_gl_present_yuv(const gpu_yuv_source *source, const gpu_movie_draw *draw,
                       int viewport_width, int viewport_height)
{
    int result;
    if(!gpu_context_ready()) return 0;
    ++context_guard_busy;
    result = gpu_gl_present_yuv_body(source, draw, viewport_width, viewport_height);
    --context_guard_busy;
    return result;
}


static const gpu_backend renderer_backend = {
    gpu_screen_draw, gpu_sprite_draw, gpu_box_draw, gpu_line_draw,
    gpu_screen_clear, gpu_screen_copy, gpu_read_screen, gpu_dirty_screen,
    gpu_free_screen, gpu_free_sprite, gpu_dirty_tables,
    gpu_movie_draw_screen, gpu_movie_release,
    gpu_gif_compose, gpu_gif_merge, gpu_mesh_draw,
    gpu_begin_depth, gpu_set_drawing_layer, gpu_end_depth, gpu_active_depth
};

/*
 * Damon V. Caskey
 * 2026-11-13
 * 2026-11-13 - Present probe success as a readable startup checklist item.
 * Prove the RGB32 render-target format works before advertising native scene
 * drawing. Entry points alone cannot establish framebuffer completeness.
 */
static int gpu_probe_rgb32_target(void)
{
    GLuint framebuffer = 0;
    GLenum status = 0, error, cleanup_error;

    /* The shared white texel already has the required RGBA8 storage. Attaching
     * it temporarily requires no scene owner, pixel transfer, clear or draw. */
    gpu_GenFramebuffers(1, &framebuffer);
    if(framebuffer)
    {
        gpu_BindFramebuffer(GL_FRAMEBUFFER, framebuffer);
        gpu_FramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0,
                                GL_TEXTURE_2D, white_texture, 0);
        status = gpu_CheckFramebufferStatus(GL_FRAMEBUFFER);
    }
    error = glGetError();

    /* Detach the probe from the active context before deleting it, including
     * failed probes. Subsequent owners must restore their own cached state. */
    gpu_BindFramebuffer(GL_FRAMEBUFFER, 0);
    if(framebuffer)
    {
        gpu_DeleteFramebuffers(1, &framebuffer);
    }
    gpu_gl_invalidate_state();
    cleanup_error = glGetError();
    if(error == GL_NO_ERROR)
    {
        error = cleanup_error;
    }
    if(!framebuffer || status != GL_FRAMEBUFFER_COMPLETE || error != GL_NO_ERROR)
    {
        gpu_log("WARNING: RGB32 framebuffer probe failed.\n"
                "\tFramebuffer status:                0x%x\n"
                "\tOpenGL error:                      0x%x",
                (unsigned)status, (unsigned)error);
        return 0;
    }
    return 1;
}

/*
 * Damon V. Caskey
 * 2026-11-13
 * 2026-11-13 - Separate supported work from conditional fallback information.
 * 2026-11-14 - Report native-only color rules and explicit ignore behavior.
 * 2026-11-14 - Identify native horizontal/vertical line rectangle coverage.
 * 2026-11-14 - Report the initialized buffered triangle submission path.
 * 2026-11-14 - Distinguish shader shear from retained CPU row preparation.
 * 2026-11-15 - Report rejected RGB32 operations without software retry.
 * 2026-11-15 - Identify RGB32 as the sole scene format.
 * 2026-11-15 - Report water sampling and compact plane recurrence support.
 * 2026-11-15 - Report shared movie reconstruction and lazy shader validation.
 * 2026-11-16 - Report shared RGB8 output filters and their GPU-only intermediate.
 * 2026-11-16 - Report native launcher text and its immutable indexed atlas.
 * Close every startup capability report with its actual drawing path and
 * performance consequences, independently of optional profiling records.
 */
static void gpu_log_capability_result(int native_available)
{
    int native_colors = native_available && color_rules_supported;
    if(native_available)
    {
        if(affine_supported)
        {
            gpu_log("RESULT: NATIVE - native scene rendering and affine transforms available.");
        }
        else
        {
            gpu_log("RESULT: LIMITED NATIVE - native scene rendering available; affine transforms unavailable.");
            gpu_log("WARNING: Affine draws are rejected; RGB32 drawing has no software retry.");
        }
        /* Startup validates this backend, not every future resource or effect.
         * State these restrictions before gameplay can encounter a rejection. */
        gpu_log("Native Drawing Scope\n"
                "\tDestination format:                RGB32\n"
                "\tSource formats:                    Indexed and RGB32\n"
                "\tDraw methods:                      Supported native operations\n"
                "\tBuffered submission:               NATIVE - indexed triangles\n"
                "\tHorizontal/vertical lines:         NATIVE - one rectangle per visible line\n");
        gpu_log("Native Drawing Limits\n"
                "\tThese RGB32 operations are rejected without software retry:\n"
                "\t  - Unsupported draw methods\n"
                "\t  - Numerically extreme transforms\n"
                "\t  - Images larger than %d pixels on either axis\n"
                "\t  - Resource allocation failures\n"
                "\tScene format:                      RGB32 only; indexed artwork is source data\n",
                maximum_texture_size);
    }
    else
    {
        gpu_log("RESULT: UNAVAILABLE - native scene rendering unavailable; RGB32 drawing is disabled.");
        gpu_log("WARNING: RGB32 scene drawing requires the GPU; no software retry is available.");
    }
    gpu_log("Legacy Shear\n"
            "\tLegacy shear setup:                %s\n"
            "\tNearest sampling:                  Existing 8.8 rounding and clipped source phase\n"
            "\tManual affine:                     Takes priority over legacy shear\n"
            "\tImages exceeding 65535 per axis:    CPU row geometry; native pixels when otherwise supported\n",
            !native_available ? "UNAVAILABLE - RGB32 drawing disabled" :
            shear_supported ? "NATIVE - shader sampling, one quad" :
                              "CPU - row geometry; native pixels");
    if(native_available && !shear_supported)
    {
        gpu_log("WARNING: Legacy shear shader unavailable; retaining CPU row geometry with native pixel rendering.");
    }
    gpu_log("Water and Plane Effects\n"
            "\tSine water sampling:               %s\n"
            "\tPlane row sampling:                %s\n"
            "\tWave accuracy:                    Quantized phase; bounded one-pixel horizontal approximation\n"
            "\tExtreme wave parameters:          CPU row geometry; native pixels\n"
            "\tPlane preparation:                Exact CPU recurrence cached independently of position/scroll\n"
            "\tNearest plane accuracy:           Exact source row; bounded one-source-texel horizontal rounding\n"
            "\tPlane data transfer:              16 bytes per row once per resident map\n",
            native_available && water_supported ? "NATIVE - shader sampling, one quad" :
                native_available ? "CPU - row geometry; native pixels" : "UNAVAILABLE",
            native_available && plane_supported ? "NATIVE - cached rows, one quad" :
                native_available ? "CPU - row geometry; native pixels" : "UNAVAILABLE");
    if(native_available && !water_supported)
    {
        gpu_log("WARNING: Water sampling shader unavailable; retaining CPU row geometry with native pixel rendering.");
    }
    if(native_available && !plane_supported)
    {
        gpu_log("WARNING: Compact plane sampling unavailable; retaining CPU row geometry with native pixel rendering.");
    }
    gpu_log("Drawmethod Curves\n"
            "\tRendering path:                    %s\n"
            "\tSurface:                           General bend axis/plane; uniform or smooth curvature\n"
            "\tProjection:                        Orthographic or perspective-correct textured geometry\n"
            "\tPreparation:                       Bounded native CPU mesh; eight cached placements\n"
            "\tMesh limit:                        8192 quads per instance; invalid folds rejected\n"
            "\tMaterials:                         Shared palettes, masks, colors, blending and resampling\n"
            "\tScene pixel processing/readback:   None on CPU\n"
            "\tSoftware implementation:           None; unavailable curves logged and skipped\n",
            native_available ? "NATIVE - shared desktop/GLES material shader" : "UNAVAILABLE");
    gpu_log("Terrain Meshmaps\n"
            "\tRendering path:                    %s\n"
            "\tGeometry:                          Fixed X, Y or Z displacement; zero samples open holes\n"
            "\tProjection:                        Orthographic or homogeneous 3x4; near/screen clipping\n"
            "\tArtwork:                           Indexed or RGB; shared palette/material stream\n"
            "\tVisibility:                        Painter layers; optional GPU drawing-depth passes\n"
            "\tScene pixel processing/readback:   None on CPU\n",
            native_available ? "NATIVE - shared desktop/GLES triangle stream" : "UNAVAILABLE");
    gpu_log("Artwork Drawing Depth\n"
            "\tRendering path:                    %s\n"
            "\tCompanion data:                    Grayscale16, high/low bytes in RGBA8; zero valid\n"
            "\tDefault adjustment:                Sample minus 32768, added to existing drawing Z\n"
            "\tRemapping:                         Atomic zero/65535 endpoints, including reversed or flat ranges\n"
            "\tCoordinates:                       Final artwork UV; original sprite canvas crop retained\n"
            "\tNumeric filtering:                 Nearest, independent of artwork reconstruction\n"
            "\tOpaque coverage:                   Fragment depth test/write; equal depth keeps painter order\n"
            "\tSoft coverage and blends:          Depth test without depth writes; zero coverage discarded\n"
            "\tTarget storage:                    Lazy DEPTH_COMPONENT24; fresh explicit pass\n"
            "\tCounters:                          Depth passes, participating draws, mapped draws\n"
            "\tScene pixel processing/readback:   None on CPU\n",
            !native_available ? "UNAVAILABLE - native scene backend required" :
            maximum_texture_units > GPU_DEPTH_TEXTURE_UNIT
                ? "NATIVE - desktop/GLES shader compiled on first pass"
                : "UNAVAILABLE - seventh fragment sampler required");
    gpu_log("Drawmethod Resampling\n"
            "\tBuilt-in formulas:                 %s\n"
            "\tDefault:                           Nearest (existing exact sampling)\n"
            "\tSmooth formulas:                   Bilinear, Catmull-Rom, Mitchell, B-spline, Lanczos 2/3\n"
            "\tMovie resample:                    Bilinear alias; each decoded plane is filtered before conversion\n"
            "\tSampling:                          One master filter; center-aligned encoded RGB\n"
            "\tCoverage:                          Per-texel keys/palettes/masks before reconstruction\n"
            "\tReduction:                         Fixed support; no mipmap/area prefilter\n"
            "\tSoftware implementation:           None; unavailable filtered draws logged and skipped\n",
            native_available ? "NATIVE - available" : "UNAVAILABLE");
    gpu_log("Launcher Bitmap Text\n"
            "\tRendering path:                    %s\n"
            "\tFont atlas:                        160 glyphs, 5x10 pixels; 80x100 one-byte indexed\n"
            "\tAtlas lifetime:                    Uploaded on first visible text run; reused until context retirement\n"
            "\tSubmission:                        One ordered native batch per visible text run\n"
            "\tColors and coverage:               Opaque RGB foreground; optional background fill; screen-bound clipping\n"
            "\tScene pixel processing/readback:   None on CPU\n"
            "\tSoftware implementation:           None on native paths; rejected text logged and skipped\n",
            native_available ? "NATIVE - shared indexed material shader" : "UNAVAILABLE");
    gpu_log("Output Filters\n"
            "\tRendering path:                    %s\n"
            "\tShader validation:                 Compiled and linked on first filtered presentation\n"
            "\tAvailable filters:                 Bilinear, Advance Mame2x, Scanlines, ScanlinesTV, TV2x, DotMatrix\n"
            "\tColor precision:                   Full RGB8 channels; no reduced-color conversion\n"
            "\tIntermediate:                      One reusable exact 2x RGBA8 texture\n"
            "\tScene rendering:                   Remains native when filters change\n"
            "\tCPU pixel processing/readback:     None\n"
            "\tSoftware implementation:           None; unavailable filtered presentation logged and skipped\n",
            native_available ? "NATIVE - shared desktop/GLES equations; shader pending first use" :
                               "UNAVAILABLE - native scene backend required");
    gpu_log("Movie Rendering\n"
            "\tRendering path:                    %s\n"
            "\tShader validation:                 Compiled and linked on first movie draw\n"
            "\tSource storage:                    Retained YUV420 planes per owner and frame generation\n"
            "\tOutput:                            Direct RGB32 target or native-resolution window\n"
            "\tColor conversion:                  Established hardware matrix and plane sampling\n"
            "\tSoftware implementation:           None; unavailable movie draws logged and skipped\n",
            native_available ? "Shared native screen/fullscreen pipeline; shader pending first use" :
                               "UNAVAILABLE - native scene backend required");
    gpu_log("Animated GIF Composition\n"
            "\tRendering path:                    %s\n"
            "\tShader validation:                 Compiled and linked on first GIF operation\n"
            "\tSource transfer:                   Visible decoded indices; one reusable byte texture per canvas\n"
            "\tPalette and transparency:          GPU lookup; independent transparent index\n"
            "\tRGB stream assembly:               Exact bytewise OR of three resident canvases\n"
            "\tCPU work:                          Parsing, LZW decompression and palette-table packing\n"
            "\tSoftware implementation:           None; failed composition logged and rejected\n",
            native_available ? "NATIVE - shared desktop/GLES equations; shader pending first use" :
                               "UNAVAILABLE - native scene backend required");
    gpu_log("Color Rules\n"
            "\tChroma key execution:              %s\n"
            "\tSubstitute execution:              %s\n"
            "\tSlots per drawmethod:              %d chroma keys; %d substitutes\n"
            "\tDestination format:                RGB32 native targets\n"
            "\tSoftware implementation:           None; rules ignored\n"
            "\tOther image formats:               Rules ignored\n"
            "\tChroma matching:                   Source RGB after palette lookup, before effects\n"
            "\tSubstitute matching:               Final RGB bytes after blending\n",
            native_colors ? "NATIVE - available" : "UNAVAILABLE - ignored",
            native_colors ? "NATIVE - available" : "UNAVAILABLE - ignored",
            DRAWMETHOD_COLOR_SLOTS, DRAWMETHOD_COLOR_SLOTS);
    if(!native_colors)
    {
        gpu_log("WARNING: Chroma and Substitute rules are unavailable and will be ignored. %s",
                native_available ? "Other native drawing continues." : "RGB32 drawing is unavailable.");
    }
    gpu_log("========== END GPU CAPABILITY REPORT ==========");
}

/*
 * Damon V. Caskey
 * 2026-11-12
 * 2026-11-13 - Keep affine uniform capacity optional for existing GL contexts.
 * 2026-11-13 - Report startup capabilities and fallback costs without profiling.
 * 2026-11-13 - Group startup information into readable fields and checks.
 * 2026-11-14 - Probe optional color rules without retiring earlier native paths.
 * 2026-11-14 - Validate vertex/index storage before enabling native drawing.
 * 2026-11-14 - Preserve existing capabilities when optional shear is unavailable.
 * 2026-11-15 - Require native RGB32 drawing even when initialization fails.
 * 2026-11-15 - Probe optional water/plane sampling without retiring other features.
 * Initialize native scene rendering only after all required capabilities and
 * shader resources are usable. Failure leaves RGB32 drawing unavailable.
 */
int gpu_gl_init(void)
{
    GLuint vertex = 0, fragment = 0;
    GLenum limits_error;
    GLint linked = 0, units = 0, fragment_components = 0;
    int digit, optional_index, functions_available, plane_textures = 0;
    int shader_variants[32], variant_count = 0, variant_index = 0;
    const int base_variants[4] = {3, 1, 2, 0};
    const int base_components[4] = {GPU_COMBINED_COMPONENTS, GPU_AFFINE_COMPONENTS,
                                    GPU_COLOR_COMPONENTS, GPU_MATERIAL_COMPONENTS};
    const int optional_variants[8] = {28, 12, 20, 4, 24, 8, 16, 0};
    char message[4096];
    const unsigned char white[4] = {255, 255, 255, 255};
    const char *setting = getenv("OPENBOR_GPU");
    const char *vendor, *device, *version, *shader_version;
    if(initialized)
    {
        return gpu_context_ready();
    }
    /* State and object names from a previous context must never influence
     * setup of its replacement, including initialization failure retries. */
    gpu_gl_invalidate_state();
    affine_supported = color_rules_supported = shear_supported = 0;
    water_supported = plane_supported = 0;
    plane_cache_warning = plane_upload_warning = 0;
    output_filter_warning = 0;
    launcher_text_warning = 0;
    maximum_texture_size = maximum_texture_units = 0;
    depth_pass.target = NULL;
    depth_program_attempted = 0;
    compiling_depth_material = 0;
    gpu_log("========== GPU CAPABILITY REPORT ==========");
    if(setting && !strcmp(setting, "0"))
    {
        gpu_log("Native Scene Drawing\n"
                "\tStatus:                            Disabled by OPENBOR_GPU=0\n"
                "\tGPU capability checks:             Not run; configuration disables native drawing\n");
        gpu_log_capability_result(0);
        fprintf(stderr, "GPU scene rendering disabled by OPENBOR_GPU=0.\n");
        return 0;
    }
    if(!SDL_GL_GetCurrentContext())
    {
        gpu_log("WARNING: Native GPU capabilities cannot be checked: no current OpenGL context.");
        gpu_log_capability_result(0);
        return 0;
    }

    /* Ordinary records always reach OpenBorLog.txt. One readable report owns
     * startup capability information regardless of the profiling setting. */
    vendor = (const char *)glGetString(GL_VENDOR);
    device = (const char *)glGetString(GL_RENDERER);
    version = (const char *)glGetString(GL_VERSION);
    shader_version = (const char *)glGetString(GL_SHADING_LANGUAGE_VERSION);
#if defined(OPENBOR_GLES)
    {
        int major = 0, minor = 0;
        if(!version || sscanf(version, "OpenGL ES %d.%d", &major, &minor) != 2 || major < 3)
        {
            gpu_log("ERROR: Android native scene drawing requires OpenGL ES 3.0 or newer; received %s.",
                    version ? version : "no version string");
            gpu_log_capability_result(0);
            return 0;
        }
    }
#endif
    gpu_log("Driver\n"
            "\tVendor:                            %s\n"
            "\tRenderer:                          %s\n"
            "\tOpenGL version:                    %s\n"
            "\tGLSL version:                      %s\n",
            vendor ? vendor : "unavailable", device ? device : "unavailable",
            version ? version : "unavailable", shader_version ? shader_version : "unavailable");
    /* These established renderer names explicitly identify software drivers.
     * Capability success on such a driver is not hardware acceleration. */
    if(device && (strstr(device, "llvmpipe") || strstr(device, "softpipe") ||
                  strstr(device, "SwiftShader") || strstr(device, "Software Rasterizer") ||
                  strstr(device, "Software Renderer") ||
                  strstr(device, "GDI Generic") || strstr(device, "Microsoft Basic Render Driver")))
    {
        gpu_log("WARNING: OpenGL renderer \"%s\" identifies a software implementation.\n"
                "\tRendering executes on the CPU even when the native backend is available.\n"
                "\tSignificant slowdown is possible.", device);
    }
    functions_available = gpu_load_functions();
    gpu_log("Required Functions\n"
            "\tShader, framebuffer and buffer functions: %s\n",
            functions_available ? "AVAILABLE" : "MISSING - see warnings above");
    /* Clear errors left by capability probes before checking our allocations. */
    while(glGetError() != GL_NO_ERROR)
    {
        /* Reading the error flag consumes one pending driver error. */
    }
    glGetIntegerv(GL_MAX_TEXTURE_SIZE, &maximum_texture_size);
    glGetIntegerv(GL_MAX_TEXTURE_IMAGE_UNITS, &units);
    maximum_texture_units = units;
    glGetIntegerv(GL_MAX_FRAGMENT_UNIFORM_COMPONENTS, &fragment_components);
    limits_error = glGetError();
    if(limits_error != GL_NO_ERROR)
    {
        gpu_log("WARNING: GPU limits could not be verified.\n"
                "\tOpenGL capability query failed with error: 0x%x",
                (unsigned)limits_error);
        /* Unsupported capability enums must not leave errors for the existing
         * presenter after native initialization has declined this context. */
        while(glGetError() != GL_NO_ERROR)
        {
            /* Consume any remaining errors from the three independent queries. */
        }
    }
    /* Probe the actual row texture format only when the ordinary backend and
     * sixth sampler are available. Water needs uniforms only and remains
     * independent from this optional floating-texture capability. */
    if(functions_available && limits_error == GL_NO_ERROR &&
       maximum_texture_size >= 1536 && units >= GPU_PLANE_TEXTURE_UNITS)
    {
        plane_textures = gpu_probe_plane_texture();
    }

    /* Preserve affine/color and then shear preference while trying optional
     * water/plane combinations. Failed optional shaders must not retire an
     * already supported material feature or select CPU pixel rendering. */
    for(digit = 0; digit < 4; ++digit)
    {
        for(optional_index = 0; optional_index < 8; ++optional_index)
        {
            int optional = optional_variants[optional_index];
            int required = base_components[digit] +
                ((optional & 4) ? GPU_SHEAR_COMPONENTS : 0) +
                ((optional & 8) ? GPU_WATER_COMPONENTS : 0) +
                ((optional & 16) ? GPU_PLANE_COMPONENTS : 0);
            if((optional & 16) && !plane_textures)
            {
                continue;
            }
            if(fragment_components >= required || (!base_variants[digit] && !optional))
            {
                shader_variants[variant_count++] = base_variants[digit] | optional;
            }
        }
    }
    gpu_log("Resource Limits\n"
            "\t%-34s %-16s %s\n"
            "\t%-34s %-16d %d pixels per axis\n"
            "\t%-34s %-16d %d\n"
            "\t%-34s %-16d %d for native affine\n"
            "\t%-34s %-16d %d for color rules; %d with affine\n"
            "\t%-34s %-16d %d additional to the selected shader\n"
            "\t%-34s %-16d %d additional to the selected shader\n"
            "\t%-34s %-16d %d additional to the selected shader\n"
            "\tFloating plane-row textures:       %s (sixth sampler required)\n",
            "Capability", "Available", "Required",
            "Maximum texture size:", maximum_texture_size, 1536,
            "Fragment texture units:", units, GPU_TEXTURE_UNITS,
            "Fragment uniform components:", fragment_components, GPU_AFFINE_COMPONENTS,
            "Color-rule uniform components:", fragment_components, GPU_COLOR_COMPONENTS,
            GPU_COMBINED_COMPONENTS,
            "Legacy shear uniform components:", fragment_components, GPU_SHEAR_COMPONENTS,
            "Water uniform components:", fragment_components, GPU_WATER_COMPONENTS,
            "Plane uniform components:", fragment_components, GPU_PLANE_COMPONENTS,
            plane_textures ? "AVAILABLE" : "UNAVAILABLE");
    if(fragment_components < GPU_AFFINE_COMPONENTS)
    {
        gpu_log("WARNING: Insufficient fragment uniform components for native affine transforms.\n"
                "\tAvailable:                         %d\n"
                "\tRequired:                          %d\n"
                "\tAffine draws are rejected; no software retry is available.",
                fragment_components, GPU_AFFINE_COMPONENTS);
    }
    if(fragment_components < GPU_COLOR_COMPONENTS ||
       (fragment_components >= GPU_AFFINE_COMPONENTS && fragment_components < GPU_COMBINED_COMPONENTS))
    {
        gpu_log("WARNING: Insufficient fragment uniform components for color rules in the preferred shader.\n"
                "\tAvailable:                         %d\n"
                "\tRequired with selected transforms: %d\n"
                "\tChroma and Substitute may be unavailable and ignored.",
                fragment_components, fragment_components >= GPU_AFFINE_COMPONENTS
                                     ? GPU_COMBINED_COMPONENTS : GPU_COLOR_COMPONENTS);
    }
    if(maximum_texture_size < 1536)
    {
        gpu_log("WARNING: Insufficient maximum texture size for the native blend atlas.\n"
                "\tAvailable:                         %d pixels per axis\n"
                "\tRequired:                          1536 pixels per axis", maximum_texture_size);
    }
    if(units < GPU_TEXTURE_UNITS)
    {
        gpu_log("WARNING: Insufficient fragment texture units for native scene rendering.\n"
                "\tAvailable:                         %d\n"
                "\tRequired:                          %d", units, GPU_TEXTURE_UNITS);
    }

    /* The blend atlas needs six 256-row slices. Source, palette, mask,
     * destination snapshot and atlas occupy five independent texture units. */
    if(!functions_available || limits_error != GL_NO_ERROR ||
       maximum_texture_size < 1536 || units < GPU_TEXTURE_UNITS)
    {
        gpu_log_capability_result(0);
        return 0;
    }
compile_scene_shader:
    affine_supported = (shader_variants[variant_index] & 1) != 0;
    color_rules_supported = (shader_variants[variant_index] & 2) != 0;
    shear_supported = (shader_variants[variant_index] & 4) != 0;
    water_supported = (shader_variants[variant_index] & 8) != 0;
    plane_supported = (shader_variants[variant_index] & 16) != 0;
    vertex = gpu_compile_shader(GL_VERTEX_SHADER, gpu_vertex_shader_source);
    fragment = gpu_compile_shader(GL_FRAGMENT_SHADER, gpu_fragment_shader_source);
    if(!vertex || !fragment)
    {
        goto shader_failed;
    }
    program = gpu_CreateProgram();
    if(!program)
    {
        gpu_log("WARNING: Native shader program allocation failed.");
        goto failed;
    }
    gpu_AttachShader(program, vertex);
    gpu_AttachShader(program, fragment);
    gpu_BindAttribLocation(program, GPU_POSITION_ATTRIBUTE, "vertexPosition");
    gpu_BindAttribLocation(program, GPU_TEXCOORD_ATTRIBUTE, "vertexTexcoord");
    gpu_BindAttribLocation(program, GPU_CURVE_DEPTH_ATTRIBUTE, "vertexDepth");
    gpu_LinkProgram(program);
    gpu_GetProgramiv(program, GL_LINK_STATUS, &linked);
    if(!linked)
    {
        message[0] = '\0';
        gpu_GetProgramInfoLog(program, sizeof(message), NULL, message);
        message[sizeof(message) - 1] = '\0';
        gpu_log("WARNING: %s shader link failed.", affine_supported ? "affine" : "material");
        gpu_log("\tDriver diagnostic:\n%s", message[0] ? message : "not provided");
        fprintf(stderr, "GPU renderer program: %s\n", message);
        goto shader_failed;
    }
    white_texture = gpu_new_texture(1, 1, GL_RGBA8, GL_RGBA, GL_UNSIGNED_BYTE, white);
    /* Reserve one bounded atlas for all palette rows. Content snapshots
     * become resident lazily, while the allocation stays fixed at 1 MiB. */
    palette_texture = gpu_new_texture(GPU_PALETTE_COLORS, GPU_PALETTE_CACHE_CAPACITY,
                                      GL_RGBA8, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
    table_texture = gpu_new_texture(256, 1536, GPU_INDEX_INTERNAL_FORMAT, GPU_INDEX_FORMAT, GL_UNSIGNED_BYTE, NULL);
    if(!white_texture || !palette_texture || !table_texture)
    {
        gpu_log("WARNING: Native shared texture allocation failed.\n"
                "\tWhite texture:                     %s\n"
                "\tPalette texture:                   %s\n"
                "\tBlend atlas:                       %s",
                white_texture ? "Ready" : "FAILED", palette_texture ? "Ready" : "FAILED",
                table_texture ? "Ready" : "FAILED");
        goto failed;
    }
    if(!gpu_probe_rgb32_target())
    {
        goto failed;
    }
    if(!gpu_reserve_geometry(GPU_STREAM_INITIAL_QUADS))
    {
        gpu_log("WARNING: Native vertex/index buffer allocation failed.");
        goto failed;
    }
    gpu_log("Initialization Checks\n"
            "\t%-34s PASS (compiled and linked)\n"
            "\tShared textures:                   PASS (allocated)\n"
            "\tRGB32 framebuffer probe:           PASS (1x1 RGBA8 render target)\n"
            "\tVertex/index buffers:              PASS (allocated)\n",
            affine_supported ? "Native affine/material shader:" : "Native material shader:");

    /* Resolve locations once for this linked program. Cached values update
     * only on change or ownership invalidation, without driver string lookups. */
    gpu_resolve_material_uniforms(program, &uniforms);

    /* Publish the backend only after shader linking and shared allocation
     * succeed. Image resources remain lazy and follow their owners' lifetime. */
    if(renderer_generation == UINT64_MAX)
    {
        gpu_log("ERROR: Native graphics context generation exhausted.");
        goto failed;
    }
    gpu_DeleteShader(vertex);
    gpu_DeleteShader(fragment);
    memset(&stats, 0, sizeof(stats));
    memset(table_pointers, 0, sizeof(table_pointers));
    gpu_reset_palette_cache();
    tables_dirty = 1;
    table_mask = 0;
    ++renderer_generation;
    renderer_context = SDL_GL_GetCurrentContext();
    context_warning = 0;
    initialized = 1;
    gpu_register_backend(&renderer_backend);
    gpu_gl_prepare_present();
    gpu_log("Renderer Caches\n"
            "\tPalette cache:                     Enabled\n"
            "\tPalette capacity:                  %u palettes\n"
            "\tSize of each palette:              %" PRIu64 " bytes\n"
            "\tPalette GPU storage:               %" PRIu64 " bytes\n"
            "\tPalette CPU storage:               %" PRIu64 " bytes\n"
            "\tPalette policy:                    Match content; replace least recently used\n"
            "\tGraphics state cache:              Enabled\n"
            "\tCached texture units:              %u\n"
            "\tState cache CPU storage:           %" PRIu64 " bytes\n"
            "\tState cache policy:                Compare on change\n"
            "\tAffine repeat preparations:        Cached after complete validation\n"
            "\tAffine repeat cache limit:         %u instances; %" PRIu64 " bytes\n"
            "\tAffine repeat cache allocation:    Grows on demand; reused until shutdown\n"
            "\tPlane row cache:                   %u maps; at most %u rows per map\n"
            "\tPlane row cache payload limit:     %" PRIu64 " bytes each on CPU and GPU\n"
            "\tPlane row cache policy:            Match dimensions/scales/perspective; replace least recently used\n",
            (unsigned)GPU_PALETTE_CACHE_CAPACITY, (uint64_t)GPU_PALETTE_BYTES,
            (uint64_t)GPU_PALETTE_CACHE_CAPACITY * GPU_PALETTE_BYTES,
            (uint64_t)(sizeof(palette_cache) + sizeof(palette_buckets)
                       + sizeof(palette_cache_count) + sizeof(palette_lru_head)
                       + sizeof(palette_lru_tail) + sizeof(palette_selected_slot)),
            (unsigned)(depth_program ? GPU_TRACKED_TEXTURE_UNITS : plane_supported ? GPU_PLANE_TEXTURE_UNITS : GPU_TEXTURE_UNITS), (uint64_t)sizeof(gl_state),
            (unsigned)GPU_AFFINE_PREPARED_LIMIT,
            (uint64_t)GPU_AFFINE_PREPARED_LIMIT * sizeof(gpu_prepared_affine),
            (unsigned)GPU_PLANE_CACHE_CAPACITY, (unsigned)GPU_PLANE_MAX_ROWS,
            (uint64_t)GPU_PLANE_CACHE_CAPACITY * GPU_PLANE_MAX_ROWS * sizeof(gpu_plane_row));
    gpu_query_init();
    gpu_log_capability_result(1);
    fprintf(stderr, "Native GPU scene renderer enabled (RGB32 targets, indexed and RGB textures).\n");
    return 1;
shader_failed:
    /* Retry only less demanding variants, releasing every failed program.
     * Existing native affine draws take priority over new optional color
     * rules; neither feature may retire a usable plain material renderer. */
    if(variant_index + 1 < variant_count)
    {
        if(vertex) gpu_DeleteShader(vertex);
        if(fragment) gpu_DeleteShader(fragment);
        if(program) gpu_DeleteProgram(program);
        vertex = fragment = program = 0;
        ++variant_index;
        gpu_log("WARNING: Optional scene shader features failed; trying another native variant.\n"
                "\tAffine requested by retry:         %s\n"
                "\tColor rules requested by retry:    %s\n"
                "\tLegacy shear requested by retry:   %s\n"
                "\tWater sampling requested by retry: %s\n"
                "\tPlane sampling requested by retry: %s\n"
                "\tIf native affine is unavailable:   Draw rejected; no software retry\n"
                "\tIf color rules are unavailable:    Ignored; no software implementation.\n"
                "\tIf shader row effects unavailable: CPU row geometry; native pixels.",
                (shader_variants[variant_index] & 1) ? "Yes" : "No",
                (shader_variants[variant_index] & 2) ? "Yes" : "No",
                (shader_variants[variant_index] & 4) ? "Yes" : "No",
                (shader_variants[variant_index] & 8) ? "Yes" : "No",
                (shader_variants[variant_index] & 16) ? "Yes" : "No");
        goto compile_scene_shader;
    }
failed:
    /* Initialization can fail at any stage. Release only acquired resources;
     * native-required dispatch remains in force without a registered backend. */
    gpu_gl_invalidate_state();
    gpu_release_geometry();
    gpu_release_plane_maps();
    if(vertex)
    {
        gpu_DeleteShader(vertex);
    }
    if(fragment)
    {
        gpu_DeleteShader(fragment);
    }
    if(program)
    {
        gpu_DeleteProgram(program);
    }
    if(white_texture)
    {
        glDeleteTextures(1, &white_texture);
    }
    if(palette_texture)
    {
        glDeleteTextures(1, &palette_texture);
    }
    if(table_texture)
    {
        glDeleteTextures(1, &table_texture);
    }
    program = white_texture = palette_texture = table_texture = 0;
    gpu_reset_palette_cache();
    gpu_log_capability_result(0);
    fprintf(stderr, "Native GPU scene renderer unavailable; RGB32 drawing disabled without software retry.\n");
    return 0;
}

/*
 * Damon V. Caskey
 * 2026-11-20
 * Preserve live screen contents at a controlled lifecycle boundary. Only
 * GPU-newer screens read back; ordinary frames never pay this transfer cost.
 */
int gpu_gl_suspend(void)
{
    size_t bucket;
    int previous_guard = context_guard_busy;
    if(!initialized) return 1;
    if(SDL_GL_GetCurrentContext() != renderer_context)
    {
        gpu_log("ERROR: Cannot preserve native screens after their graphics context was lost.");
        return 0;
    }
    /* Mobile lifecycle notifications can precede another draw. Preserve only
     * newer GPU screens now, without asking the platform to reenter recovery. */
    context_guard_busy = 1;
    for(bucket = 0; bucket < GPU_CACHE_BUCKETS; ++bucket)
    {
        gpu_image *entry;
        for(entry = image_cache[bucket]; entry; entry = entry->next)
        {
            if(!entry->sprite && entry->gpu_dirty &&
               !gpu_read_screen((s_screen *)entry->owner))
            {
                context_guard_busy = previous_guard;
                gpu_log("ERROR: Unable to preserve a native screen before suspension.");
                return 0;
            }
        }
    }
    context_guard_busy = previous_guard;
    return 1;
}

/*
 * Damon V. Caskey
 * 2026-11-20
 * Retire a lost context without deleting names or reading an unrelated target.
 * Surviving screens are restorable only when their CPU shadows were current.
 * Return that fact explicitly so the platform cannot silently lose script
 * render-target contents. Asset, movie and font textures are reconstructible.
 */
int gpu_gl_abandon(void)
{
    size_t bucket;
    int preserved = 1;
    gpu_unregister_backend();
    depth_pass.target = NULL;
    depth_program = 0;
    depth_program_attempted = 0;
    compiling_depth_material = 0;
    engine_profile_set_gpu_backend(NULL);
    query_stats.enabled = 0;
    query_stats.abandoned += query_stats.pending;
    query_stats.pending = 0;
    query_objects_created = 0;
    query_free_count = query_pending_head = query_pending_count = 0;
    memset(query_pairs, 0, sizeof(query_pairs));
    for(bucket = 0; bucket < GPU_CACHE_BUCKETS; ++bucket)
    {
        gpu_image *entry = image_cache[bucket];
        while(entry)
        {
            gpu_image *next = entry->next;
            if(!entry->sprite && entry->gpu_dirty) preserved = 0;
            free(entry);
            entry = next;
        }
        image_cache[bucket] = NULL;
    }
    while(movie_sources)
    {
        gpu_movie_source *next = movie_sources->next;
        free(movie_sources);
        movie_sources = next;
    }
    while(retired_images)
    {
        gpu_image *next = retired_images->next;
        free(retired_images);
        retired_images = next;
    }
    while(retired_movie_sources)
    {
        gpu_movie_source *next = retired_movie_sources->next;
        free(retired_movie_sources);
        retired_movie_sources = next;
    }
    for(bucket = 0; bucket < GPU_PLANE_CACHE_CAPACITY; ++bucket)
        free(plane_maps[bucket].rows);
    memset(plane_maps, 0, sizeof(plane_maps));
    plane_map_clock = 0;
    gpu_clear_curve_cache();
    curve_depth_buffer = 0;
    free(vertex_buffer);
    free(quad_wraps);
    free(affine_preparations);
    vertex_buffer = NULL;
    quad_wraps = NULL;
    affine_preparations = NULL;
    quad_count = quad_capacity = affine_preparation_capacity = 0;
    vertex_buffer_object = index_buffer_object = 0;
    stream_capacity = index_capacity = stream_cursor = 0;
    program = white_texture = palette_texture = table_texture = 0;
    movie_program = 0;
    movie_program_attempted = movie_present_warning = 0;
    memset(&movie_uniforms, 0, sizeof(movie_uniforms));
    gif_program = 0;
    gif_program_attempted = 0;
    memset(&gif_uniforms, 0, sizeof(gif_uniforms));
    stats.gif_frame_resources = 0;
    output_filter_program = output_filter_texture = output_filter_framebuffer = 0;
    output_filter_width = output_filter_height = 0;
    output_filter_program_attempted = output_filter_warning = 0;
    memset(&output_filter_uniforms, 0, sizeof(output_filter_uniforms));
    memset(&launcher_font_image, 0, sizeof(launcher_font_image));
    launcher_font_rows = NULL;
    launcher_text_warning = 0;
    stats.movie_resources = stats.output_filter_resources = stats.launcher_font_resources = 0;
    gpu_reset_palette_cache();
    gpu_gl_invalidate_state();
    initialized = 0;
    renderer_context = NULL;
    if(!preserved)
        gpu_log("ERROR: Graphics context was lost with newer GPU-only screen contents; recovery would expose stale pixels and is refused.");
    return preserved;
}

/*
 * Damon V. Caskey
 * 2026-11-20
 * Preserve live screens during a controlled teardown of the owning context.
 * Lost contexts take the no-GL abandonment path and cannot return stale data.
 */
void gpu_gl_shutdown(void)
{
    size_t bucket;
    int previous_guard = context_guard_busy;
    gpu_gl_invalidate_state();
    if(!initialized)
    {
        return;
    }
    if(SDL_GL_GetCurrentContext() != renderer_context)
    {
        if(!gpu_gl_abandon()) gpu_fatal("lost context shutdown");
        return;
    }
    context_guard_busy = 1;
    gpu_release_retired_resources();

    /* Timestamp collection must stop before context teardown. Polling here
     * accepts only ready samples; normal screen preservation below retains its
     * existing behavior independently of optional measurement completion. */
    gpu_query_shutdown();

    /* Preserve screens while their framebuffers and context still exist.
     * Sprites retain their encoded CPU source and can be uploaded afresh. */
    for(bucket = 0; bucket < GPU_CACHE_BUCKETS; bucket++)
    {
        gpu_image *image = image_cache[bucket];
        while(image)
        {
            gpu_image *next = image->next;
            if(!image->sprite && !gpu_read_screen((s_screen *)image->owner))
            {
                gpu_fatal("context shutdown readback");
            }

            /* Readback locates images through this cache. Advance the bucket
             * head before freeing so the next lookup follows only live nodes. */
            image_cache[bucket] = next;
            gpu_delete_image(image);
            image = next;
        }
        image_cache[bucket] = NULL;
    }

    /* Disconnect scene dispatch before destroying shared state. Leave GL
     * ready for the presenter's own teardown or a replacement video mode. */
    gpu_unregister_backend();
    gpu_gl_prepare_present();
    gpu_movie_shutdown();
    gpu_gif_shutdown();
    gpu_output_filter_shutdown();
    gpu_launcher_font_shutdown();
    gpu_DeleteProgram(program);
    if(depth_program) gpu_DeleteProgram(depth_program);
    depth_program = 0;
    depth_program_attempted = 0;
    depth_pass.target = NULL;
    glDeleteTextures(1, &white_texture);
    glDeleteTextures(1, &palette_texture);
    glDeleteTextures(1, &table_texture);
    gpu_release_geometry();
    gpu_release_plane_maps();
    gpu_clear_curve_cache();
    curve_depth_buffer = 0;
    free(vertex_buffer);
    free(quad_wraps);
    free(affine_preparations);
    vertex_buffer = NULL;
    quad_wraps = NULL;
    affine_preparations = NULL;
    quad_count = quad_capacity = 0;
    affine_preparation_capacity = 0;
    program = white_texture = palette_texture = table_texture = 0;
    gpu_reset_palette_cache();
    initialized = 0;
    renderer_context = NULL;
    context_guard_busy = previous_guard;
}

/*
 * Damon V. Caskey
 * 2026-11-12
 * Expose a completed screen texture to presentation without downloading its
 * pixels. CPU-authored screens are uploaded only when their version changed.
 */
static int gpu_gl_get_screen_texture_body(s_screen *screen, unsigned *texture, int *width, int *height)
{
    gpu_image *image;
    if(!initialized || !screen || screen->pixelformat != PIXEL_32)
    {
        return 0;
    }
    image = gpu_screen_image(screen, 1);
    if(!image)
    {
        return 0;
    }
    *texture = image->texture;
    *width = image->width;
    *height = image->height;
    return 1;
}

int gpu_gl_get_screen_texture(s_screen *screen, unsigned *texture, int *width, int *height)
{
    int result;
    if(!gpu_context_ready()) return 0;
    ++context_guard_busy;
    result = gpu_gl_get_screen_texture_body(screen, texture, width, height);
    --context_guard_busy;
    return result;
}

/*
 * Damon V. Caskey
 * 2026-11-16
 * Filter the completed native scene without downloading or repacking pixels.
 * Borrowed results retain source row orientation and are ready for the normal
 * window scaling/color-correction pass. Failed work never publishes a texture.
 */
static int gpu_gl_get_filtered_screen_texture_body(s_screen *screen, int filter,
                                       unsigned *texture, int *width, int *height)
{
    gpu_image *source;
    gpu_vertex vertices[4];
    int target_width, target_height;
    size_t stream_first = 0;
    ep_scope state_scope, submit_scope;
    const char *failure = "output-filter resources unavailable";
    uint64_t previous_state_changes = stats.state_changes;
    uint64_t previous_state_reuses = stats.state_reuses;
    native_failure = EP_FALLBACK_OTHER;
    if(!initialized || !texture || !width || !height)
    {
        failure = !initialized ? "native renderer unavailable" : "invalid result pointers";
        goto failed;
    }
    if(filter < 0 || filter > 6)
    {
        failure = "unsupported filter selection";
        goto failed;
    }
    if(!screen || screen->pixelformat != PIXEL_32)
    {
        failure = "RGB32 source required";
        native_failure = EP_FALLBACK_SOURCE_FORMAT;
        goto failed;
    }
    if(!filter)
    {
        /* Disabled filtering borrows the original image with no intermediate
         * allocation, shader compilation, or extra submission. */
        if(gpu_gl_get_screen_texture(screen, texture, width, height)) return 1;
        failure = "source screen texture unavailable";
        goto failed;
    }
    if(screen->width <= 0 || screen->height <= 0 ||
       screen->width > maximum_texture_size / 2 || screen->height > maximum_texture_size / 2)
    {
        failure = "2x output exceeds texture limits or has invalid dimensions";
        native_failure = EP_FALLBACK_IMAGE_SIZE;
        goto failed;
    }

    /* Validate both doubled dimensions before multiplication or source upload.
     * Each pass samples only the original screen, never its attached output. */
    target_width = screen->width * 2;
    target_height = screen->height * 2;
    if(!gpu_output_filter_program_ready()) goto failed;
    source = gpu_screen_image(screen, 1);
    if(!source || !gpu_output_filter_target_ready(target_width, target_height)) goto failed;
    vertices[0] = (gpu_vertex){0.0f, 0.0f, 0.0f, 0.0f};
    vertices[1] = (gpu_vertex){(float)target_width, 0.0f, (float)source->width, 0.0f};
    vertices[2] = (gpu_vertex){(float)target_width, (float)target_height,
                                (float)source->width, (float)source->height};
    vertices[3] = (gpu_vertex){0.0f, (float)target_height, 0.0f, (float)source->height};
    quad_count = 0;
    if(!gpu_collect_quad(vertices, 0, NULL)) goto failed;
    submit_scope = engine_profile_span_begin();
    if(!gpu_upload_geometry(&stream_first))
    {
        engine_profile_span_end(submit_scope, EP_SPAN_GPU_SUBMIT);
        goto failed;
    }
    engine_profile_span_end(submit_scope, EP_SPAN_GPU_SUBMIT);

    /* Preparation is complete before the first output write. Scene and movie
     * programs retain their own uniforms; selecting this program changes only
     * the shared binding tracked by the context-local state cache. */
    state_scope = engine_profile_span_begin();
    gpu_bind_framebuffer(output_filter_framebuffer);
    gpu_set_viewport(target_width, target_height);
    gpu_set_scissor_enabled(0);
    gpu_set_draw_raster(0);
    gpu_set_color_mask();
    gpu_UseProgram(output_filter_program);
    gl_state.program = output_filter_program;
    gl_state.program_valid = 1;
    ++stats.state_changes;
    gpu_bind_texture(0, source->texture);
    gpu_select_texture_unit(0);
    gpu_bind_geometry();
    gpu_Uniform2f(output_filter_uniforms.target_size, (float)target_width, (float)target_height);
    gpu_Uniform2f(output_filter_uniforms.source_size, (float)source->width, (float)source->height);
    gpu_Uniform1i(output_filter_uniforms.source, 0);
    gpu_Uniform1i(output_filter_uniforms.mode, filter);
    stats.state_changes += 4;
    if(glGetError() != GL_NO_ERROR)
    {
        engine_profile_span_end(state_scope, EP_SPAN_GPU_STATE);
        native_failure = EP_FALLBACK_RESOURCE;
        gpu_gl_invalidate_state();
        goto failed;
    }
    engine_profile_span_end(state_scope, EP_SPAN_GPU_STATE);

    submit_scope = engine_profile_span_begin();
    gpu_DrawElements(GL_TRIANGLES, 6, GL_UNSIGNED_INT,
                     (const void *)(uintptr_t)(stream_first * 6 * sizeof(GLuint)));
    engine_profile_span_end(submit_scope, EP_SPAN_GPU_SUBMIT);
    if(glGetError() != GL_NO_ERROR)
    {
        /* Only private output storage may have changed. Rejecting this frame
         * leaves the scene coherent and permits a subsequent native draw. */
        failure = "output-filter submission failed";
        native_failure = EP_FALLBACK_RESOURCE;
        gpu_gl_invalidate_state();
        goto failed;
    }
    ++stats.output_filter_draws;
    ++stats.draws;
    engine_profile_count(EP_COUNT_NATIVE_DRAWS, 1);
    engine_profile_count(EP_COUNT_NATIVE_QUADS, 1);
    engine_profile_count(EP_COUNT_NATIVE_BATCHES, 1);
    engine_profile_count(EP_COUNT_GPU_STATE_CHANGES, stats.state_changes - previous_state_changes);
    engine_profile_count(EP_COUNT_GPU_STATE_REUSES, stats.state_reuses - previous_state_reuses);
    *texture = output_filter_texture;
    *width = target_width;
    *height = target_height;
    return 1;
failed:
    if(!output_filter_warning)
    {
        gpu_log("WARNING: Filtered presentation rejected (filter %d): %s; no CPU retry.", filter, failure);
        output_filter_warning = 1;
    }
    engine_profile_fallback(native_failure);
    ++stats.fallback_draws;
    return 0;
}

int gpu_gl_get_filtered_screen_texture(s_screen *screen, int filter,
                                       unsigned *texture, int *width, int *height)
{
    int result;
    if(!gpu_context_ready()) return 0;
    ++context_guard_busy;
    result = gpu_gl_get_filtered_screen_texture_body(screen, filter, texture, width, height);
    --context_guard_busy;
    return result;
}

/*
 * Damon V. Caskey
 * 2026-11-12
 * 2026-11-14 - Release scene vertex-array state at the presentation boundary.
 * 2026-11-15 - Release the optional sixth row-map texture unit when selected.
 * Restore neutral GL state before the existing presenter or YUV renderer
 * draws to the window. Scene drawing restores its own state on its next use.
 */
void gpu_gl_prepare_present(void)
{
    int unit;
    /* The external owner may change any shared binding, raster value or
     * program. Forget assumptions now, before its first raw GL operation. */
    gpu_gl_invalidate_state();
    /* The caller may already hold a borrowed texture name. Recovery here
     * could retire that name and reuse it for an unrelated image. Presentation
     * therefore verifies ownership without invoking the platform guard; all
     * restoration must finish before the caller obtains its source texture. */
    if(!initialized || !renderer_context ||
       SDL_GL_GetCurrentContext() != renderer_context)
    {
        return;
    }

    /* Return drawing to the window and clear scene-specific state before
     * the presenter chooses its scaling shader and window-space viewport. */
    gpu_BindFramebuffer(GL_FRAMEBUFFER, 0);
    gpu_UseProgram(0);
    gpu_DisableVertexAttribArray(GPU_POSITION_ATTRIBUTE);
    gpu_DisableVertexAttribArray(GPU_TEXCOORD_ATTRIBUTE);
    gpu_DisableVertexAttribArray(GPU_CURVE_DEPTH_ATTRIBUTE);
    gpu_BindBuffer(GL_ARRAY_BUFFER, 0);
    gpu_BindBuffer(GL_ELEMENT_ARRAY_BUFFER, 0);
    glDisable(GL_SCISSOR_TEST);
    glDisable(GL_BLEND);
    glDisable(GL_DEPTH_TEST);
#if !defined(OPENBOR_GLES)
    glDisable(GL_ALPHA_TEST);
#endif
    glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);

    /* Reset every texture unit used by scene rendering. Descending order
     * leaves unit zero active for the existing single-texture presenter. */
    for(unit = (depth_program ? GPU_TRACKED_TEXTURE_UNITS : plane_supported ? GPU_PLANE_TEXTURE_UNITS : GPU_TEXTURE_UNITS) - 1;
        unit >= 0; unit--)
    {
        gpu_ActiveTexture(GL_TEXTURE0 + unit);
        glBindTexture(GL_TEXTURE_2D, 0);
#if !defined(OPENBOR_GLES)
        glDisable(GL_TEXTURE_2D);
#endif
    }
#if !defined(OPENBOR_GLES)
    glEnable(GL_TEXTURE_2D);
#endif
}

/*
 * Damon V. Caskey
 * 2026-11-12
 * Expose internal counters so tests can distinguish native rendering from
 * a visually identical but expensive CPU-readback/upload implementation.
 */
const gpu_renderer_stats *gpu_gl_get_stats(void)
{
    return &stats;
}

/*
 * Damon V. Caskey
 * 2026-11-20
 * Identify the logical resource lifetime independently of reusable SDL/EGL
 * context handles. Zero means that no initialized native lifetime exists.
 */
uint64_t gpu_gl_get_context_generation(void)
{
    return initialized ? renderer_generation : 0;
}

/*
 * Damon V. Caskey
 * 2026-11-12
 *
 * Expose optional query coverage and lifecycle totals to native regressions.
 */
const gpu_query_stats *gpu_gl_get_query_stats(void)
{
    /* Reading diagnostics never polls the driver or changes query ownership.
     * Tests can distinguish unsupported timing from native drawing failure. */
    return &query_stats;
}

#endif
