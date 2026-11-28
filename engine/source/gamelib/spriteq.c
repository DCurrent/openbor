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

// This should be enough for most games...
// But bear in mind that text is also composed of sprites!
#define			MAXQSPRITES		5000 // DEFAULT 5000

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
} qstruct;

static qstruct queue[MAXQSPRITES];
static qstruct *order[MAXQSPRITES];
static qstruct *sort_scratch[MAXQSPRITES];

static int spritequeue_len = 0;
static int spriteq_old_len = 0;
static int spriteq_locked = 0;

typedef struct spriteq_depth_entry
{
    qstruct *command;
    double low, high, suffix_low;
    int mapped;
} spriteq_depth_entry;

/* The queue is single-threaded and bounded. Reuse metadata, never pixels, to
 * identify depth ranges before playback. Source resources are resolved at the
 * same time as an ordinary queued draw, including replaced mesh companions. */
static spriteq_depth_entry depth_entries[MAXQSPRITES];

static int spriteq_prepare_depth(int newonly, int minz, int maxz)
{
    int i, count = 0;
    double suffix_low = DBL_MAX;
    for(i = 0; i < spritequeue_len; ++i)
    {
        qstruct *entry = order[i];
        const s_depthmap *source = NULL;
        spriteq_depth_entry *range;
        double adjust0, adjust65535;
        if((newonly && spriteq_locked && entry < queue + spriteq_old_len)
           || entry->z < minz || entry->z > maxz) continue;
        range = &depth_entries[count++];
        range->command = entry;
        range->low = range->high = (double)entry->z;
        if(entry->type == SQT_SPRITE && entry->frame)
            source = ((const s_sprite *)entry->frame)->depth;
        else if(entry->type == SQT_SCREEN && entry->frame)
            source = ((const s_screen *)entry->frame)->depth;
        else if(entry->type == SQT_MESH && entry->mesh_depth)
            source = entry->mesh_depth(entry->frame, (unsigned)entry->params[0]);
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
    for(i = count - 1; i >= 0; --i)
    {
        if(depth_entries[i].low < suffix_low) suffix_low = depth_entries[i].low;
        depth_entries[i].suffix_low = suffix_low;
    }
    return count;
}

/* A later mask can reach behind many earlier base layers. Suffix minima make
 * a boundary safe only when EVERY following interval lies beyond this group.
 * Separate HUD layers therefore do not consume the terrain's depth precision.
 * Strict separation also keeps touching endpoints together for painter ties. */
static int spriteq_depth_group(int first, int count, double *low, double *high,
                               int *mapped)
{
    int last = first;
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
int spriteq_get_sprite_count()
{
    return spritequeue_len;
}

// Return the current sprite .
int spriteq_get_sprite_max()
{
    return MAXQSPRITES;
}

void spriteq_add_frame(int x, int y, int z, s_sprite *frame, s_drawmethod *pdrawmethod, int sortid)
{
    if(frame == NULL)
    {
        return;
    }
    if(spritequeue_len >= MAXQSPRITES)
    {
        return;
    }
    queue[spritequeue_len].type = SQT_SPRITE;
    queue[spritequeue_len].x = x;
    queue[spritequeue_len].y = y;
    queue[spritequeue_len].z = z;
    queue[spritequeue_len].sortid = sortid;
    queue[spritequeue_len].frame = frame;
    if(pdrawmethod)
    {
        queue[spritequeue_len].drawmethod = *pdrawmethod;
    }
    else
    {
        queue[spritequeue_len].drawmethod = plainmethod;
        queue[spritequeue_len].drawmethod.config &= ~DRAWMETHOD_CONFIG_ENABLED;
    }
    queue[spritequeue_len].params[0] = 0; // determin if the sprite's center should be readjusted;
    order[spritequeue_len] = &queue[spritequeue_len];
    ++spritequeue_len;
}

void spriteq_add_sprite(int x, int y, int z, int id, s_drawmethod *pdrawmethod, int sortid)
{
    extern s_sprite_map *sprite_map;
    s_sprite *loadsprite_node(s_sprite_list *node);
    s_sprite *frame = sprite_map[id].node->sprite;
    if(frame == NULL)
    {
        frame = loadsprite_node(sprite_map[id].node);
    }
    if(spritequeue_len >= MAXQSPRITES)
    {
        return;
    }
    queue[spritequeue_len].type = SQT_SPRITE;
    queue[spritequeue_len].x = x;
    queue[spritequeue_len].y = y;
    queue[spritequeue_len].z = z;
    queue[spritequeue_len].sortid = sortid;
    queue[spritequeue_len].frame = frame;
    if(pdrawmethod)
    {
        queue[spritequeue_len].drawmethod = *pdrawmethod;
    }
    else
    {
        queue[spritequeue_len].drawmethod = plainmethod;
        queue[spritequeue_len].drawmethod.config &= ~DRAWMETHOD_CONFIG_ENABLED;
    }
    queue[spritequeue_len].params[0] = 1; // determin if the sprite's center should be readjusted;
    queue[spritequeue_len].params[1] = sprite_map[id].centerx; // centerx
    queue[spritequeue_len].params[2] = sprite_map[id].centery; // centery
    order[spritequeue_len] = &queue[spritequeue_len];
    ++spritequeue_len;
}

void spriteq_add_screen(int x, int y, int z, s_screen *ps, s_drawmethod *pdrawmethod, int sortid)
{
    if(spritequeue_len >= MAXQSPRITES)
    {
        return;
    }
    if(ps == NULL)
    {
        return;
    }
    queue[spritequeue_len].type = SQT_SCREEN;
    queue[spritequeue_len].x = x;
    queue[spritequeue_len].y = y;
    queue[spritequeue_len].z = z;
    queue[spritequeue_len].sortid = sortid;
    queue[spritequeue_len].frame = ps;
    if(pdrawmethod)
    {
        queue[spritequeue_len].drawmethod = *pdrawmethod;
    }
    else
    {
        queue[spritequeue_len].drawmethod = plainmethod;
        queue[spritequeue_len].drawmethod.config &= ~DRAWMETHOD_CONFIG_ENABLED;
    }
    order[spritequeue_len] = &queue[spritequeue_len];
    ++spritequeue_len;
}

void spriteq_add_mesh(void *owner, unsigned id, int x, int y, int z,
                     const s_drawmethod *method, spriteq_mesh_draw_fn draw)
{
    spriteq_add_mesh_depth(owner, id, x, y, z, method, draw, NULL);
}

void spriteq_add_mesh_depth(void *owner, unsigned id, int x, int y, int z,
                           const s_drawmethod *method, spriteq_mesh_draw_fn draw,
                           spriteq_mesh_depth_fn depth)
{
    qstruct *entry;
    if(!owner || !draw || spritequeue_len >= MAXQSPRITES) return;
    entry = &queue[spritequeue_len];
    entry->type = SQT_MESH;
    entry->x = x;
    entry->y = y;
    entry->z = z;
    entry->sortid = (int)id;
    entry->params[0] = (int)id;
    entry->frame = owner;
    entry->drawmethod = method ? *method : plainmethod;
    entry->mesh_draw = draw;
    entry->mesh_depth = depth;
    order[spritequeue_len++] = entry;
}

void spriteq_add_dot(int sx, int sy, int z, int colour, s_drawmethod *pdrawmethod)
{
    if(spritequeue_len >= MAXQSPRITES)
    {
        return;
    }
    queue[spritequeue_len].type = SQT_DOT;
    queue[spritequeue_len].x = sx;
    queue[spritequeue_len].y = sy;
    queue[spritequeue_len].z = z;
    queue[spritequeue_len].sortid = 0;
    queue[spritequeue_len].params[0] = colour;
    queue[spritequeue_len].frame = NULL;
    if(pdrawmethod)
    {
        queue[spritequeue_len].drawmethod = *pdrawmethod;
    }
    else
    {
        queue[spritequeue_len].drawmethod = plainmethod;
        queue[spritequeue_len].drawmethod.config &= ~DRAWMETHOD_CONFIG_ENABLED;
    }
    order[spritequeue_len] = &queue[spritequeue_len];
    ++spritequeue_len;
}

void spriteq_add_line(int sx, int sy, int ex, int ey, int z, int colour, s_drawmethod *pdrawmethod)
{
    if(spritequeue_len >= MAXQSPRITES)
    {
        return;
    }
    queue[spritequeue_len].type = SQT_LINE;
    queue[spritequeue_len].x = sx;
    queue[spritequeue_len].y = sy;
    queue[spritequeue_len].params[0] = colour;
    queue[spritequeue_len].params[1] = ex;
    queue[spritequeue_len].params[2] = ey;
    queue[spritequeue_len].z = z;
    queue[spritequeue_len].sortid = 0;
    queue[spritequeue_len].frame = NULL;
    if(pdrawmethod)
    {
        queue[spritequeue_len].drawmethod = *pdrawmethod;
    }
    else
    {
        queue[spritequeue_len].drawmethod = plainmethod;
        queue[spritequeue_len].drawmethod.config &= ~DRAWMETHOD_CONFIG_ENABLED;
    }
    order[spritequeue_len] = &queue[spritequeue_len];
    ++spritequeue_len;
}

void spriteq_add_box(int x, int y, int width, int height, int z, int colour, s_drawmethod *pdrawmethod)
{
    if(spritequeue_len >= MAXQSPRITES)
    {
        return;
    }
    queue[spritequeue_len].type = SQT_BOX;
    queue[spritequeue_len].x = x;
    queue[spritequeue_len].y = y;
    queue[spritequeue_len].params[0] = colour;
    queue[spritequeue_len].params[1] = width;
    queue[spritequeue_len].params[2] = height;
    queue[spritequeue_len].z = z;
    queue[spritequeue_len].sortid = 0;
    queue[spritequeue_len].frame = NULL;
    if(pdrawmethod)
    {
        queue[spritequeue_len].drawmethod = *pdrawmethod;
    }
    else
    {
        queue[spritequeue_len].drawmethod = plainmethod;
        queue[spritequeue_len].drawmethod.config &= ~DRAWMETHOD_CONFIG_ENABLED;
    }
    order[spritequeue_len] = &queue[spritequeue_len];
    ++spritequeue_len;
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
 * Stable sort by layer, then sort ID. Equal keys retain queue submission
 * order, including when the same queue is drawn more than once.
 *
 * Sort the pointer array rather than moving queue records: queue locking and
 * the "new only" draw option identify entries by their original addresses.
 * The temporary array is allocated once, not on every frame.
 */
static void spriteq_sort()
{
    int i, j, width, start, middle, end, left, right, write;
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
    for(width = 1; width < spritequeue_len; width *= 2)
    {
        for(start = 0; start < spritequeue_len; start += width * 2)
        {
            middle = start + width;
            if(middle > spritequeue_len) middle = spritequeue_len;
            end = start + width * 2;
            if(end > spritequeue_len) end = spritequeue_len;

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
 * Play the sorted queue into its selected destination, retaining new-only and
 * layer-range filtering. Measure sorting separately from playback and classify
 * screen captures independently from the frame's main destination.
 */
void spriteq_draw(s_screen *screen, int newonly, int minz, int maxz, int dx, int dy)
{
    int i, x, y;
    int external_depth = gpu_depth_active(screen);
    int count, group_last = -1, depth_active = external_depth, group_failed = 0;
    int accepted = 0;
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
        if(!external_depth && i > group_last)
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

// UT: lock the spriteq, don't clearn old sprites
void spriteq_lock()
{
    spriteq_old_len = spritequeue_len;
    spriteq_locked = 1;
}

// don't forget to unlock the queue, or we'll have troubles
// if the sprite is unloaded for some reason
void spriteq_unlock()
{
    spriteq_locked = 0;
}

int  spriteq_islocked()
{
    return (spriteq_locked != 0);
}

void spriteq_clear()
{
    int i;
    if(spriteq_locked)
    {
        // when locked, always draw previous sprites,
        // and only clear new sprites
        spritequeue_len = spriteq_old_len;
        for(i = 0; i < spriteq_old_len; i++)
        {
            order[i] = queue + i;
        }
    }
    else
    {
        spriteq_old_len = spritequeue_len;
        spritequeue_len = 0;
    }
}




