/*
 * OpenBOR - http://www.chronocrash.com
 * -----------------------------------------------------------------------
 * All rights reserved, see LICENSE in OpenBOR root for details.
 *
 * Copyright (c)  OpenBOR Team
 */

#include "rand32.h"
#include <string.h>

/*
 * Damon V. Caskey
 * 2026-12-02
 * Preserve the legacy gameplay state and exact generator arithmetic while
 * allowing independent native and script-owned sequences. Dynamic IDs are
 * monotonic lifetime identities, not array positions. The sorted live array
 * can grow or compact without exposing pointers or reviving stale IDs.
 */
typedef struct s_random_node
{
    uint64_t id;
    u64 state;
} s_random_node;

u64 seed = RANDOM_NODE_DEFAULT_SEED;
static u64 random_audio_state = RANDOM_NODE_DEFAULT_SEED;
static s_random_node *random_nodes;
static size_t random_node_count;
static size_t random_node_capacity;
static uint64_t random_node_next_id = RANDOM_NODE_AUDIO + UINT64_C(1);

static uint32_t random_state_next(u64 *state)
{
    u64 t = *state, tl, tr;

    t *= 1103515245ull;
    t += 12345ull;

    tl = tr = t;
    t = rotr64(t,4);

    // less significative part
    tr = (((~tl)>>16)^(0xAC05)) & 0xFFFF;

    // more significative part
    tl = ((tr&0xFFFF)&0x1234)<<16;
    tl = (tl|tr) & 0xFFFFFFFF;
    tl = rotl64(tl,8);

    t *= tl;

    *state = t;

    return ( (t >> 16) & 0xFFFFFFFF );
}

static size_t random_node_find(uint64_t id)
{
    size_t first = 0, last = random_node_count;
    while(first < last)
    {
        size_t middle = first + (last - first) / 2;
        if(random_nodes[middle].id < id)
            first = middle + 1;
        else
            last = middle;
    }
    return first < random_node_count && random_nodes[first].id == id ?
        first : random_node_count;
}

static u64 *random_node_state(uint64_t id)
{
    size_t index;
    if(id == RANDOM_NODE_GAMEPLAY) return &seed;
    if(id == RANDOM_NODE_AUDIO) return &random_audio_state;
    index = random_node_find(id);
    return index < random_node_count ? &random_nodes[index].state : NULL;
}

static bool random_node_reserve(size_t required)
{
    const size_t maximum = SIZE_MAX / sizeof(*random_nodes);
    size_t capacity;
    s_random_node *replacement;
    if(required <= random_node_capacity) return true;
    if(required > maximum) return false;
    capacity = random_node_capacity ? random_node_capacity : 8;
    if(capacity > maximum) capacity = maximum;
    while(capacity < required)
    {
        if(capacity > maximum / 2)
        {
            capacity = required;
            break;
        }
        capacity *= 2;
    }
    replacement = realloc(random_nodes, capacity * sizeof(*replacement));
    if(!replacement) return false;
    random_nodes = replacement;
    random_node_capacity = capacity;
    return true;
}

uint64_t random_node_create(uint64_t initial_state)
{
    uint64_t id;
    /* Allocate before publishing either the node or its ID. Failed growth
     * cannot consume an identity, modify live nodes or advance another RNG. */
    if(random_node_next_id == UINT64_MAX ||
       random_node_count >= SIZE_MAX / sizeof(*random_nodes) ||
       !random_node_reserve(random_node_count + 1))
        return RANDOM_NODE_NONE;
    id = random_node_next_id;
    random_nodes[random_node_count].id = id;
    random_nodes[random_node_count].state = initial_state;
    ++random_node_count;
    ++random_node_next_id;
    return id;
}

bool random_node_destroy(uint64_t id)
{
    size_t index;
    if(id <= RANDOM_NODE_AUDIO) return false;
    index = random_node_find(id);
    if(index == random_node_count) return false;
    if(index + 1 < random_node_count)
    {
        memmove(&random_nodes[index], &random_nodes[index + 1],
            (random_node_count - index - 1) * sizeof(*random_nodes));
    }
    --random_node_count;
    return true;
}

bool random_node_next(uint64_t id, uint32_t *value)
{
    u64 *state;
    if(!value || !(state = random_node_state(id))) return false;
    *value = random_state_next(state);
    return true;
}

bool random_node_get_state(uint64_t id, uint64_t *state)
{
    u64 *current;
    if(!state || !(current = random_node_state(id))) return false;
    *state = *current;
    return true;
}

bool random_node_set_state(uint64_t id, uint64_t state)
{
    u64 *current = random_node_state(id);
    if(!current) return false;
    *current = state;
    return true;
}

void random_node_clear_dynamic(void)
{
    free(random_nodes);
    random_nodes = NULL;
    random_node_count = random_node_capacity = 0;
}

unsigned int rand32(void)
{
    return random_state_next(&seed);
}

void srand32(u64 n)
{
    seed = n;
}

float randf(float max)
{
    float f;

    if(max == 0)
    {
        return 0;
    }
    f = (float)(rand32() % 10000);
    f /= (10000 / max);

    return f;
}

/* --- RAND UTILS --- */

u64 getseed()
{
    return seed;
}

u64 rotl64(u64 n, unsigned int c)
{
  const unsigned int mask = (CHAR_BIT*sizeof(n)-1);

  c &= mask;
  return (n<<c) | (n>>( (-c)&mask ));
}

u64 rotr64(u64 n, unsigned int c)
{
  const unsigned int mask = (CHAR_BIT*sizeof(n)-1);

  c &= mask;
  return (n>>c) | (n<<( (-c)&mask ));
}


