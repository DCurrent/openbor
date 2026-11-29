/*
 * OpenBOR - http://www.chronocrash.com
 * -----------------------------------------------------------------------
 * All rights reserved, see LICENSE in OpenBOR root for details.
 *
 * Copyright (c)  OpenBOR Team
 */

// Sprite queueing and sorting

#include <stdio.h>
#include <string.h>
#include "types.h"
#include "screen.h"
#include "sprite.h"
#include "draw.h"
#include "globals.h"
#include "engine_profile.h"
#include "spriteq.h"
#include "gpu.h"
#include "depthmap.h"
#include <float.h>

/*
 * Damon V. Caskey
 * 2026-11-29
 * Commands live in separate blocks so growing the queue never moves a queued
 * drawmethod snapshot. The directory may move; the command addresses it stores
 * remain valid until shutdown. Capacity grows in these exact increments.
 */
#define         SPRITEQ_BLOCK_SHIFT 8
#define         SPRITEQ_BLOCK_SIZE ((size_t)1 << SPRITEQ_BLOCK_SHIFT)
#define         SPRITEQ_BLOCK_MASK (SPRITEQ_BLOCK_SIZE - 1)

#define         SQT_SPRITE      0
#define         SQT_DOT         1
#define         SQT_LINE        2
#define         SQT_BOX         3
#define         SQT_CIRCLE      4
#define         SQT_SHADOW      5 //current unused, use common sprite method instead
#define         SQT_SCREEN      6
#define         SQT_MESH        7

#define         SQ_MAX_PARAMS   3
#define         SPRITEQ_INSERTION_SORT_THRESHOLD 32

typedef struct
{
    int		x;
    int		y;
    int	    z;
    int    sortid;
    void  *frame;
    s_drawmethod drawmethod;
    int     params[SQ_MAX_PARAMS];
    int     type;
    spriteq_mesh_draw_fn mesh_draw;
    spriteq_mesh_depth_fn mesh_depth;
    size_t index;
} qstruct;

static qstruct **queue_blocks;
static size_t queue_block_count;
static size_t queue_block_capacity;
static qstruct **order;
static qstruct **sort_scratch;

static size_t spriteq_capacity;
static size_t spritequeue_len;
static size_t spriteq_old_len;
static int spriteq_locked = 0;

typedef struct spriteq_depth_entry
{
    qstruct *command;
    double low, high, suffix_low;
    int mapped;
} spriteq_depth_entry;

/* The queue is single-threaded. Reuse metadata, never pixels, to
 * identify depth ranges before playback. Source resources are resolved at the
 * same time as an ordinary queued draw, including replaced mesh companions. */
static spriteq_depth_entry *depth_entries;

/*
 * Damon V. Caskey
 * 2026-11-29
 * Address-space exhaustion follows the same fatal path as a failed allocation.
 * Check arithmetic before requesting storage so wrapped byte counts cannot
 * produce a small successful allocation for a much larger logical queue.
 */
static void spriteq_allocation_overflow(void)
{
    checkAlloc(NULL, SIZE_MAX, __func__, __FILE__, __LINE__);
    abort(); /* The allocation handler exits; never continue if it returns. */
}

/*
 * Damon V. Caskey
 * 2026-11-29
 * Reserve one more command block and enough contiguous working storage for it.
 * Publish each successful allocation immediately: safealloc can call borExit()
 * on the next allocation, and shutdown must still own every completed result.
 * The block is allocated last and its capacity becomes visible only after all
 * bookkeeping is ready. Failed growth therefore cannot accept a partial entry.
 *
 * Only the pointer directory reserves geometric slack. Command capacity and
 * the three working arrays grow by exactly 256 entries and retain that peak.
 */
static void spriteq_grow(void)
{
    size_t capacity, directory_capacity;

    if(spriteq_capacity > SIZE_MAX - SPRITEQ_BLOCK_SIZE)
    {
        spriteq_allocation_overflow();
    }
    capacity = spriteq_capacity + SPRITEQ_BLOCK_SIZE;
    if(capacity > SIZE_MAX / sizeof(*order)
       || capacity > SIZE_MAX / sizeof(*sort_scratch)
       || capacity > SIZE_MAX / sizeof(*depth_entries)
       || SPRITEQ_BLOCK_SIZE > SIZE_MAX / sizeof(qstruct))
    {
        spriteq_allocation_overflow();
    }

    if(queue_block_count == queue_block_capacity)
    {
        const size_t maximum = SIZE_MAX / sizeof(*queue_blocks);
        if(queue_block_capacity == maximum)
        {
            spriteq_allocation_overflow();
        }
        directory_capacity = queue_block_capacity ? queue_block_capacity : 1;
        if(queue_block_capacity)
        {
            directory_capacity = queue_block_capacity > maximum / 2
                                 ? maximum : queue_block_capacity * 2;
        }
        queue_blocks = realloc(queue_blocks, directory_capacity * sizeof(*queue_blocks));
        queue_block_capacity = directory_capacity;
    }

    order = realloc(order, capacity * sizeof(*order));
    sort_scratch = realloc(sort_scratch, capacity * sizeof(*sort_scratch));
    depth_entries = realloc(depth_entries, capacity * sizeof(*depth_entries));
    queue_blocks[queue_block_count] = malloc(SPRITEQ_BLOCK_SIZE * sizeof(qstruct));
    ++queue_block_count;
    spriteq_capacity = capacity;
}

/*
 * Damon V. Caskey
 * 2026-11-29
 * Startup reserves a complete baseline, including sorting and depth metadata.
 * Repeated initialization preserves both queued commands and retained capacity.
 */
void spriteq_init(void)
{
    if(!spriteq_capacity) spriteq_grow();
}

/*
 * Damon V. Caskey
 * 2026-11-29
 * Commands borrow their sprites, screens, mesh owners, and drawmethod resources.
 * Release only queue-owned storage here. Counting fully registered blocks makes
 * this safe during allocation-failure shutdown as well as repeated shutdowns.
 */
void spriteq_shutdown(void)
{
    size_t i;
    for(i = 0; i < queue_block_count; ++i) free(queue_blocks[i]);
    free(queue_blocks);
    free(order);
    free(sort_scratch);
    free(depth_entries);
    queue_blocks = NULL;
    order = NULL;
    sort_scratch = NULL;
    depth_entries = NULL;
    queue_block_count = queue_block_capacity = 0;
    spriteq_capacity = spritequeue_len = spriteq_old_len = 0;
    spriteq_locked = 0;
}

/*
 * Damon V. Caskey
 * 2026-11-29
 * Resolve a submission slot directly through the directory and block offset.
 * Callers reserve capacity first; no search or traversal of earlier blocks is
 * needed. Sorting and playback subsequently follow the returned stable pointer.
 */
static qstruct *spriteq_entry_at(size_t index)
{
    return &queue_blocks[index >> SPRITEQ_BLOCK_SHIFT][index & SPRITEQ_BLOCK_MASK];
}

/*
 * Damon V. Caskey
 * 2026-11-29
 * Every command kind takes the same append path. Entries fill a dense prefix,
 * so the live count is sufficient to traverse them without an activity mask.
 * Reset borrowed pointers and type-specific parameters when reusing a slot;
 * retain one complete drawmethod snapshot for the later playback operation.
 */
static qstruct *spriteq_append(int type, int x, int y, int z, int sortid,
                              const s_drawmethod *method)
{
    qstruct *entry;
    if(spritequeue_len == spriteq_capacity) spriteq_grow();
    entry = spriteq_entry_at(spritequeue_len);
    entry->index = spritequeue_len;
    entry->type = type;
    entry->x = x;
    entry->y = y;
    entry->z = z;
    entry->sortid = sortid;
    entry->frame = NULL;
    entry->params[0] = entry->params[1] = entry->params[2] = 0;
    entry->mesh_draw = NULL;
    entry->mesh_depth = NULL;
    entry->drawmethod = method ? *method : plainmethod;
    if(!method) entry->drawmethod.config &= ~DRAWMETHOD_CONFIG_ENABLED;
    order[spritequeue_len++] = entry;
    return entry;
}

/*
 * Damon V. Caskey
 * 2026-11-29
 * Select commands from the sorted live prefix and resolve their current depth
 * companions. The submission index identifies locked entries across blocks;
 * unused capacity is never visited. Resolve native callbacks before borrowing
 * a working-array pointer, then build suffix minima for depth-pass grouping.
 */
static size_t spriteq_prepare_depth(int newonly, int minz, int maxz)
{
    size_t i, count = 0;
    double suffix_low = DBL_MAX;
    for(i = 0; i < spritequeue_len; ++i)
    {
        qstruct *entry = order[i];
        const s_depthmap *source = NULL;
        spriteq_depth_entry *range;
        double adjust0, adjust65535;
        if((newonly && spriteq_locked && entry->index < spriteq_old_len)
           || entry->z < minz || entry->z > maxz) continue;
        if(entry->type == SQT_SPRITE && entry->frame)
            source = ((const s_sprite *)entry->frame)->depth;
        else if(entry->type == SQT_SCREEN && entry->frame)
            source = ((const s_screen *)entry->frame)->depth;
        else if(entry->type == SQT_MESH && entry->mesh_depth)
            source = entry->mesh_depth(entry->frame, (unsigned)entry->params[0]);
        range = &depth_entries[count++];
        range->command = entry;
        range->low = range->high = (double)entry->z;
        range->mapped = source != NULL;
        if(!source) continue;
        if((entry->drawmethod.config & DRAWMETHOD_CONFIG_ENABLED)
           && entry->drawmethod.depth.override)
        {
            adjust0 = entry->drawmethod.depth.adjust0;
            adjust65535 = entry->drawmethod.depth.adjust65535;
        }
        else
        {
            adjust0 = source->adjust0;
            adjust65535 = source->adjust65535;
        }
        /* Include the unadjusted Z so independent groups retain the existing
         * queue order, including ordered translucent draws and equal-Z ties. */
        if(adjust0 < 0.0) range->low = entry->z + adjust0;
        if(adjust65535 < 0.0 && entry->z + adjust65535 < range->low)
            range->low = entry->z + adjust65535;
        if(adjust0 > 0.0) range->high = entry->z + adjust0;
        if(adjust65535 > 0.0 && entry->z + adjust65535 > range->high)
            range->high = entry->z + adjust65535;
    }
    for(i = count; i > 0;)
    {
        --i;
        if(depth_entries[i].low < suffix_low) suffix_low = depth_entries[i].low;
        depth_entries[i].suffix_low = suffix_low;
    }
    return count;
}

/* A later mask can reach behind many earlier base layers. Suffix minima make
 * a boundary safe only when EVERY following interval lies beyond this group.
 * Separate HUD layers therefore do not consume the terrain's depth precision.
 * Strict separation also keeps touching endpoints together for painter ties. */
static size_t spriteq_depth_group(size_t first, size_t count, double *low, double *high,
                               int *mapped)
{
    size_t last = first;
    *low = depth_entries[first].low;
    *high = depth_entries[first].high;
    *mapped = depth_entries[first].mapped;
    while(last + 1 < count && *high >= depth_entries[last + 1].suffix_low)
    {
        ++last;
        if(depth_entries[last].low < *low) *low = depth_entries[last].low;
        if(depth_entries[last].high > *high) *high = depth_entries[last].high;
        *mapped |= depth_entries[last].mapped;
    }
    return last;
}

// Return the current sprite count.
size_t spriteq_get_sprite_count(void)
{
    return spritequeue_len;
}

// Return retained command capacity, which grows automatically when needed.
size_t spriteq_get_sprite_max(void)
{
    return spriteq_capacity;
}

/*
 * Damon V. Caskey
 * 2026-11-29
 * Keep the supplied frame's own origin and capture its drawing settings for
 * playback. The frame remains borrowed, so its owner must keep it alive until
 * the queued command is cleared, including any retained locked prefix.
 */
void spriteq_add_frame(int x, int y, int z, s_sprite *frame, s_drawmethod *pdrawmethod, int sortid)
{
    qstruct *entry;
    if(!frame) return;
    entry = spriteq_append(SQT_SPRITE, x, y, z, sortid, pdrawmethod);
    entry->frame = frame;
}

/*
 * Damon V. Caskey
 * 2026-11-29
 * Resolve a sprite-map entry before appending, loading its shared image when
 * necessary. Capture the map's origin separately because different map entries
 * can share that image; playback restores this command's origin before drawing.
 */
void spriteq_add_sprite(int x, int y, int z, int id, s_drawmethod *pdrawmethod, int sortid)
{
    extern s_sprite_map *sprite_map;
    s_sprite *loadsprite_node(s_sprite_list *node);
    s_sprite *frame = sprite_map[id].node->sprite;
    qstruct *entry;
    if(!frame) frame = loadsprite_node(sprite_map[id].node);
    if(!frame) return;
    entry = spriteq_append(SQT_SPRITE, x, y, z, sortid, pdrawmethod);
    entry->frame = frame;
    /* Mapped sprites share image storage but retain their authoring origins. */
    entry->params[0] = 1;
    entry->params[1] = sprite_map[id].centerx;
    entry->params[2] = sprite_map[id].centery;
}

/*
 * Damon V. Caskey
 * 2026-11-29
 * Submit a composed screen through one command with its own drawmethod snapshot.
 * Playback reads the referenced screen, so the caller retains ownership and
 * keeps its storage alive for every replay of this command.
 */
void spriteq_add_screen(int x, int y, int z, s_screen *ps, s_drawmethod *pdrawmethod, int sortid)
{
    qstruct *entry;
    if(!ps) return;
    entry = spriteq_append(SQT_SCREEN, x, y, z, sortid, pdrawmethod);
    entry->frame = ps;
}

/*
 * Damon V. Caskey
 * 2026-11-29
 * Submit native geometry that uses only its queued drawing layer. Share the
 * depth-capable append path so ownership, ordering, and growth stay consistent.
 */
void spriteq_add_mesh(void *owner, unsigned id, int x, int y, int z,
                     const s_drawmethod *method, spriteq_mesh_draw_fn draw)
{
    spriteq_add_mesh_depth(owner, id, x, y, z, method, draw, NULL);
}

/*
 * Damon V. Caskey
 * 2026-11-29
 * Retain a borrowed owner and numeric mesh ID rather than a transient mesh
 * pointer. The callbacks resolve current geometry and depth companions when
 * the queue is replayed, allowing the owner to replace a mesh after submission.
 * Native callbacks receive an enabled default method when none is supplied.
 */
void spriteq_add_mesh_depth(void *owner, unsigned id, int x, int y, int z,
                           const s_drawmethod *method, spriteq_mesh_draw_fn draw,
                           spriteq_mesh_depth_fn depth)
{
    qstruct *entry;
    if(!owner || !draw) return;
    /* Native meshes consume an explicit default method during playback. */
    entry = spriteq_append(SQT_MESH, x, y, z, (int)id, method ? method : &plainmethod);
    entry->params[0] = (int)id;
    entry->frame = owner;
    entry->mesh_draw = draw;
    entry->mesh_depth = depth;
}

/*
 * Damon V. Caskey
 * 2026-11-29
 * Capture the primitive color with the command's drawmethod. Playback applies
 * the selected destination offset to its position before drawing the pixel.
 */
void spriteq_add_dot(int sx, int sy, int z, int colour, s_drawmethod *pdrawmethod)
{
    qstruct *entry = spriteq_append(SQT_DOT, sx, sy, z, 0, pdrawmethod);
    entry->params[0] = colour;
}

/*
 * Damon V. Caskey
 * 2026-11-29
 * Store the second endpoint with the color in the primitive parameter slots.
 * Playback offsets both endpoints together, preserving the line in captures
 * that replay the same queue at a different destination origin.
 */
void spriteq_add_line(int sx, int sy, int ex, int ey, int z, int colour, s_drawmethod *pdrawmethod)
{
    qstruct *entry = spriteq_append(SQT_LINE, sx, sy, z, 0, pdrawmethod);
    entry->params[0] = colour;
    entry->params[1] = ex;
    entry->params[2] = ey;
}

/*
 * Damon V. Caskey
 * 2026-11-29
 * Keep box extents in the primitive parameter slots alongside its color.
 * Playback offsets the origin while preserving those dimensions and the
 * drawmethod captured when the box was submitted.
 */
void spriteq_add_box(int x, int y, int width, int height, int z, int colour, s_drawmethod *pdrawmethod)
{
    qstruct *entry = spriteq_append(SQT_BOX, x, y, z, 0, pdrawmethod);
    entry->params[0] = colour;
    entry->params[1] = width;
    entry->params[2] = height;
}


/*
 * Compare the two queue keys without subtraction, which could overflow for
 * sprites using extreme positive or negative layer values.
 */
static int spriteq_compare(const qstruct *left, const qstruct *right)
{
    if(left->z < right->z) return -1;
    if(left->z > right->z) return 1;
    if(left->sortid < right->sortid) return -1;
    if(left->sortid > right->sortid) return 1;
    return 0;
}

/*
 * Damon V. Caskey
 * 2026-11-29
 * Stable sort by layer, then sort ID. Equal keys retain queue submission
 * order, including when the same queue is drawn more than once.
 *
 * Sort contiguous pointer arrays while command records stay in their blocks.
 * Working storage is reserved when capacity grows and reused for every draw.
 * Merge endpoints are bounded by the remaining live entries before addition;
 * a large retained queue must not overflow a doubled merge width or endpoint.
 */
static void spriteq_sort(void)
{
    size_t i, j, width, start, middle, end, left, right, write;
    qstruct *current;
    qstruct **source = order;
    qstruct **destination = sort_scratch;
    qstruct **temp;

    if(spritequeue_len < 2) return;

    /* Already sorted queues, including identical-key queues, need no work. */
    for(i = 1; i < spritequeue_len; i++)
    {
        if(spriteq_compare(order[i - 1], order[i]) > 0) break;
    }
    if(i == spritequeue_len) return;

    /* Avoid merge passes for the short queues common in menus and HUDs. */
    if(spritequeue_len <= SPRITEQ_INSERTION_SORT_THRESHOLD)
    {
        for(i = 1; i < spritequeue_len; i++)
        {
            current = order[i];
            j = i;
            while(j > 0 && spriteq_compare(current, order[j - 1]) < 0)
            {
                order[j] = order[j - 1];
                --j;
            }
            order[j] = current;
        }
        return;
    }

    /* Bottom-up merge sort guarantees O(n log n) worst-case work. */
    for(width = 1; width < spritequeue_len;)
    {
        for(start = 0; start < spritequeue_len; start = end)
        {
            middle = start + MIN(width, spritequeue_len - start);
            end = middle + MIN(width, spritequeue_len - middle);

            left = start;
            right = middle;
            for(write = start; write < end; write++)
            {
                /* Left wins a tie, preserving the original submission order. */
                if(left < middle &&
                    (right == end || spriteq_compare(source[left], source[right]) <= 0))
                {
                    destination[write] = source[left++];
                }
                else
                {
                    destination[write] = source[right++];
                }
            }
        }

        temp = source;
        source = destination;
        destination = temp;
        if(width >= spritequeue_len - width) break;
        width *= 2;
    }

    /* The draw path always reads order[], regardless of the number of passes. */
    if(source != order)
    {
        memcpy(order, source, spritequeue_len * sizeof(*order));
    }
}

/*
 * Damon V. Caskey
 * 2026-11-12
 * 2026-11-29 - Retain full-size queue counts across growth and filtered replay.
 * Play the sorted queue into its selected destination, retaining new-only and
 * layer-range filtering. Measure sorting separately from playback and classify
 * screen captures independently from the frame's main destination.
 */
void spriteq_draw(s_screen *screen, int newonly, int minz, int maxz, int dx, int dy)
{
    size_t i, count, group_last = 0, accepted = 0;
    int x, y;
    int external_depth = gpu_depth_active(screen);
    int depth_active = external_depth, group_failed = 0;
    int main_target = engine_profile_is_main_target(screen);
    ep_scope sort_scope;
    ep_scope playback_scope;
    uint64_t gpu_scope;

    /* An explicit composition pass can include queued sprites and direct mesh
     * draws. Its owner supplies the shared range and controls clearing/end. */
    if(gpu_depth_active(NULL) && !external_depth)
    {
        gpu_report_rejected_operation(screen, GPU_OPERATION_DEPTH);
        return;
    }
    sort_scope = engine_profile_span_begin();

    /* Sorting sees the complete queue even when this draw accepts only a layer
     * range or the unlocked suffix. Record both the examined and accepted sizes. */
    spriteq_sort();
    engine_profile_span_end(sort_scope, main_target ? EP_SPAN_MAIN_SORT : EP_SPAN_CAPTURE_SORT);
    engine_profile_count(main_target ? EP_COUNT_MAIN_QUEUE_CALLS : EP_COUNT_CAPTURE_QUEUE_CALLS, 1);
    engine_profile_count(main_target ? EP_COUNT_MAIN_ENTRIES : EP_COUNT_CAPTURE_ENTRIES, spritequeue_len);

    /* Optional GPU timestamps bracket playback alone. Their asynchronous result
     * belongs to the originating frame even if another capture follows it. */
    gpu_scope = engine_profile_gpu_begin(main_target ? EP_GPU_MAIN_QUEUE : EP_GPU_CAPTURE);
    playback_scope = engine_profile_span_begin();

    count = spriteq_prepare_depth(newonly, minz, maxz);
    for(i = 0; i < count; i++)
    {
        qstruct *entry = depth_entries[i].command;
        if(!external_depth && (i == 0 || i > group_last))
        {
            double low, high;
            int mapped;
            if(depth_active) gpu_depth_end(screen);
            group_last = spriteq_depth_group(i, count, &low, &high, &mapped);
            depth_active = mapped && gpu_depth_begin(screen, low, high);
            group_failed = mapped && !depth_active;
            if(group_failed) gpu_report_rejected_operation(screen, GPU_OPERATION_DEPTH);
        }
        if(group_failed) continue;
        if(depth_active) gpu_depth_set_layer((double)entry->z);

        x = entry->x + dx;
        y = entry->y + dy;

        switch(entry->type)
        {
        case SQT_SPRITE: // sprite

            if(entry->params[0])// determin if the sprite's center should be readjusted;
            {
                ((s_sprite *)(entry->frame))->centerx = entry->params[1];
                ((s_sprite *)(entry->frame))->centery = entry->params[2];
            }
            putsprite(x, y, entry->frame, screen, &(entry->drawmethod));
            break;
        case SQT_SCREEN: // draw a screen instead of sprite
            putscreen(screen, (s_screen *)(entry->frame), x, y, &(entry->drawmethod));
            break;
        case SQT_MESH:
            entry->mesh_draw(screen, entry->frame, (unsigned)entry->params[0],
                             x, y, &entry->drawmethod);
            break;
        case SQT_DOT:
            putpixel(x, y, entry->params[0], screen, &(entry->drawmethod));
            break;
        case SQT_LINE:
            putline(x, y, entry->params[1] + dx, entry->params[2] + dy, entry->params[0], screen, &(entry->drawmethod));
            break;
        case SQT_BOX:
            putbox(x, y, entry->params[1], entry->params[2], entry->params[0], screen, &(entry->drawmethod));
            break;
        default:
            continue;
        }
        accepted++;
    }
    if(depth_active && !external_depth) gpu_depth_end(screen);

    /* Accepted commands can still be clipped by their rasterizer. Keep this
     * command count distinct from the backend's native-draw and fallback counts. */
    engine_profile_span_end(playback_scope, main_target ? EP_SPAN_MAIN_PLAYBACK : EP_SPAN_CAPTURE_PLAYBACK);
    engine_profile_gpu_end(gpu_scope);
    engine_profile_count(main_target ? EP_COUNT_MAIN_ACCEPTED : EP_COUNT_CAPTURE_ACCEPTED, accepted);
}

/*
 * Damon V. Caskey
 * 2026-11-29
 * Lock the submitted prefix so a clear can discard only later commands. The
 * saved count and per-command indexes remain valid when new blocks are added.
 */
void spriteq_lock(void)
{
    spriteq_old_len = spritequeue_len;
    spriteq_locked = 1;
}

/* Unlock before destroying any resources borrowed by retained commands. */
void spriteq_unlock(void)
{
    spriteq_locked = 0;
}

int spriteq_islocked(void)
{
    return (spriteq_locked != 0);
}

/*
 * Damon V. Caskey
 * 2026-11-29
 * Clearing changes the live prefix, never the retained peak allocation. Sorting
 * mixes old and new pointers, so a locked clear reconstructs the retained prefix
 * in submission order before its next sort. Capacity survives every level and
 * frame transition until spriteq_shutdown() releases the owning allocations.
 */
void spriteq_clear(void)
{
    size_t i;
    if(spriteq_locked)
    {
        spritequeue_len = spriteq_old_len;
        for(i = 0; i < spriteq_old_len; i++)
        {
            order[i] = spriteq_entry_at(i);
        }
    }
    else
    {
        spriteq_old_len = spritequeue_len = 0;
    }
}




