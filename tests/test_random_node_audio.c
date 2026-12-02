/*
 * OpenBOR - http://www.chronocrash.com
 * All rights reserved. See LICENSE in OpenBOR root for license details.
 *
 * Damon V. Caskey
 * 2026-12-02
 * Compile actual frame-sound and mixer functions with real RNG, channel and
 * stream storage. Only host locks, sample reload and stream opening/closing
 * are controlled services. No audio device or codec is required. An independent
 * node predicts audio draws without duplicating the generator algorithm.
 */
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "openbor.h"
#undef printf
#undef calloc

static unsigned checks, reload_calls, stream_open_calls, stream_close_calls;
static unsigned allocation_calls;
static int lock_depth, fail_bank_allocation, reload_succeeds, stream_opens;
static uint64_t creator_node, reference_node;
static const uint64_t gameplay_state = UINT64_C(0x123456789abcdef0);
static const uint64_t creator_state = UINT64_C(0xfedcba9876543210);
static unsigned char fixture_pcm[4096];
static s_soundcache fixture_cache[3];
static s_soundcache *soundcache = fixture_cache;
static int sound_cached, mixing_inited;
static s_sound_channel_pool sound_channel_pool;
int playfrequency;
s_audio_global audio_global;
s_savedata savedata;
s_global_config global_config;

#define CHECK(condition) do { ++checks; assert(condition); } while(0)

void *fixture_channel_calloc(size_t count, size_t size)
{
    ++allocation_calls;
    CHECK(count == 1 && size == sizeof(s_sound_channel_bank));
    if(fail_bank_allocation)
    {
        fail_bank_allocation = 0;
        return NULL;
    }
    return calloc(count, size);
}

void SB_lock_audio(void)
{
    CHECK(lock_depth == 0);
    ++lock_depth;
}

void SB_unlock_audio(void)
{
    CHECK(lock_depth == 1);
    --lock_depth;
}

bool sound_reload_sample(int index)
{
    ++reload_calls;
    CHECK(lock_depth == 0 && index >= 0 && index < sound_cached);
    if(!reload_succeeds) return false;
    soundcache[index].sample.sampleptr = fixture_pcm;
    soundcache[index].sample.framecount = 1024;
    return true;
}

static void sound_stream_close_channel(int channel, channelstruct *record)
{
    ++stream_close_calls;
    CHECK(lock_depth == 0);
    if(!record) return;
    record->stream_decoder = NULL;
    record->stream_source = SOUND_CHANNEL_STREAM_SOURCE_NONE;
    SB_lock_audio();
    sound_stream_reset(&record->stream);
    sound_channel_pool_stream(&sound_channel_pool, channel, 0);
    SB_unlock_audio();
}

static bool sound_stream_open_channel(int channel, channelstruct *record,
    s_soundcache *cache, uint64_t initial_frame, int looping,
    uint64_t loop_start_frame)
{
    ++stream_open_calls;
    CHECK(lock_depth == 0 && record && cache && cache->stream);
    if(!stream_opens) return false;
    CHECK(sound_stream_configure(&record->stream, cache->sample.blockalign,
        cache->sample.framecount, initial_frame, looping, loop_start_frame));
    record->stream_source = SOUND_CHANNEL_STREAM_SOURCE_WAVE;
    SB_lock_audio();
    sound_channel_pool_stream(&sound_channel_pool, channel, 1);
    SB_unlock_audio();
    return true;
}

#include "random_node_audio.inc"

static uint64_t node_state(uint64_t id)
{
    uint64_t state = 0;
    CHECK(random_node_get_state(id, &state));
    return state;
}

static uint32_t reference_next(void)
{
    uint32_t value = 0;
    CHECK(random_node_next(reference_node, &value));
    return value;
}

static void check_streams(void)
{
    CHECK(getseed() == gameplay_state);
    CHECK(node_state(creator_node) == creator_state);
    CHECK(node_state(RANDOM_NODE_AUDIO) == node_state(reference_node));
    CHECK(lock_depth == 0);
}

static void fixture_reset(void)
{
    int index;
    CHECK(lock_depth == 0);
    fail_bank_allocation = 0;
    sound_channel_pool_destroy(&sound_channel_pool);
    random_node_clear_dynamic();
    CHECK(random_node_set_state(RANDOM_NODE_GAMEPLAY, gameplay_state));
    CHECK(random_node_set_state(RANDOM_NODE_AUDIO, RANDOM_NODE_DEFAULT_SEED));
    creator_node = random_node_create(creator_state);
    reference_node = random_node_create(RANDOM_NODE_DEFAULT_SEED);
    CHECK(creator_node != RANDOM_NODE_NONE && reference_node != RANDOM_NODE_NONE);
    reload_calls = stream_open_calls = stream_close_calls = allocation_calls = 0;
    reload_succeeds = 0;
    stream_opens = 1;
    CHECK(sound_channel_pool_init(&sound_channel_pool));
    mixing_inited = 1;
    playfrequency = 48000;
    sound_cached = 3;
    memset(&audio_global, 0, sizeof(audio_global));
    memset(fixture_cache, 0, sizeof(fixture_cache));
    audio_global.soundcache = fixture_cache;
    audio_global.sound_cached = sound_cached;
    for(index = 0; index < sound_cached; ++index)
    {
        fixture_cache[index].index = index;
        fixture_cache[index].sample.sampleptr = fixture_pcm;
        fixture_cache[index].sample.framecount = 1024;
        fixture_cache[index].sample.bits = 16;
        fixture_cache[index].sample.channels = CHANNEL_TYPE_STEREO;
        fixture_cache[index].sample.frequency = 24000;
        fixture_cache[index].sample.blockalign = 4;
    }
    savedata.effectvol = 67;
    global_config.game_speed = 200;
}

static s_sound_play_options chance_options(unsigned int chance)
{
    s_sound_play_options options;
    memset(&options, 0, sizeof(options));
    options.chance = chance;
    return options;
}

static void rejected_admission_contract(void)
{
    s_sound_play_options options = chance_options(50);
    fixture_reset();
    mixing_inited = 0;
    CHECK(sound_play_sample_with_options(0, 0, 50, 50, 100, &options) == -1);
    mixing_inited = 1;
    CHECK(sound_play_sample_with_options(-1, 0, 50, 50, 100, &options) == -1);
    CHECK(sound_play_sample_with_options(sound_cached, 0, 50, 50, 100, &options) == -1);
    options.delay = 1;
    CHECK(sound_play_sample_with_options(0, 0, 50, 50, 100, &options) == -1);
    options.delay = 0;
    fixture_cache[0].sample.sampleptr = NULL;
    CHECK(sound_play_sample_with_options(0, 0, 50, 50, 100, &options) == -1);
    CHECK(reload_calls == 1);
    fixture_cache[0].sample.sampleptr = fixture_pcm;
    fixture_cache[0].sample.bits = 12;
    CHECK(sound_play_sample_with_options(0, 0, 50, 50, 100, &options) == -1);
    fixture_cache[0].sample.bits = 16;
    options.start_offset_supplied = true;
    options.start_offset = 1024;
    CHECK(sound_play_sample_with_options(0, 0, 50, 50, 100, &options) == -1);
    options.start_offset_supplied = false;
    options.loop = true;
    options.loop_offset = 1024;
    CHECK(sound_play_sample_with_options(0, 0, 50, 50, 100, &options) == -1);
    options.loop = false;
    options.channel_supplied = true;
    options.channel = SOUND_CHANNEL_COUNT_MAX;
    CHECK(sound_play_sample_with_options(0, 0, 50, 50, 100, &options) == -1);
    options.channel = SOUND_CHANNEL_BANK_SIZE;
    fail_bank_allocation = 1;
    CHECK(sound_play_sample_with_options(0, 0, 50, 50, 100, &options) == -1);
    CHECK(!fail_bank_allocation && sound_channel_pool.allocated_bank_mask == 1);
    CHECK(audio_global.sample_play_id == 0 && !stream_close_calls && !stream_open_calls);
    check_streams();
}

static void priority_and_capacity_contract(void)
{
    unsigned int index;
    channelstruct *record;
    s_sound_play_options options = chance_options(100);
    fixture_reset();
    options.channel_supplied = true;
    options.channel = 9;
    CHECK(sound_play_sample_with_options(0, 20, 50, 50, 100, &options) == 9);
    CHECK(sound_id(9) == 1 && sound_query_channel(1) == 9);
    options.chance = 50;
    CHECK(sound_play_sample_with_options(1, 19, 50, 50, 100, &options) == -1);
    CHECK(audio_global.sample_play_id == 1 && sound_id(9) == 1);
    check_streams();
    CHECK(sound_play_sample_with_options(1, 20, 50, 50, 100, &options) == 9);
    record = sound_channel_pool_get(&sound_channel_pool, 9);
    CHECK(record->chance_roll == reference_next());
    CHECK(sound_query_channel(1) == -1 && sound_query_channel(2) == 9);
    CHECK(record->samplenum == 1 && record->priority == 20);
    check_streams();

    /* Failed bank growth still follows real replacement priority rules. */
    fixture_reset();
    options = chance_options(50);
    for(index = 0; index < SOUND_CHANNEL_BANK_SIZE; ++index)
    {
        record = sound_channel_pool_get(&sound_channel_pool, (int)index);
        record->priority = 100;
        sound_channel_pool_activate(&sound_channel_pool, (int)index, CHANNEL_PLAYING);
    }
    fail_bank_allocation = 1;
    CHECK(sound_play_sample_with_options(0, 20, 50, 50, 100, &options) == -1);
    CHECK(!fail_bank_allocation && audio_global.sample_play_id == 0);
    check_streams();
    sound_channel_pool_get(&sound_channel_pool, 17)->priority = 5;
    fail_bank_allocation = 1;
    CHECK(sound_play_sample_with_options(0, 20, 50, 50, 100, &options) == 17);
    CHECK(sound_channel_pool_get(&sound_channel_pool, 17)->chance_roll == reference_next());
    CHECK(sound_id(17) == 1);
    check_streams();

    fixture_reset();
    for(index = 0; index < SOUND_CHANNEL_BANK_COUNT; ++index)
    {
        CHECK(sound_channel_pool_allocate_bank(&sound_channel_pool, index));
        CHECK(sound_channel_pool_reserve_mask(&sound_channel_pool, index, UINT64_MAX));
    }
    CHECK(sound_play_sample_with_options(0, UINT_MAX, 50, 50, 100, &options) == -1);
    CHECK(audio_global.sample_play_id == 0);
    check_streams();
}

static void delayed_chance_contract(void)
{
    static const unsigned chances[] = {0, 1, 50, 99, 100};
    static const int audible[] = {0, 0, 1, 1, 1};
    size_t index;
    for(index = 0; index < sizeof(chances) / sizeof(chances[0]); ++index)
    {
        channelstruct *record;
        int output_start = -1;
        s_sound_play_options options = chance_options(chances[index]);
        fixture_reset();
        options.channel_supplied = true;
        options.channel = 9;
        options.delay = 2;
        options.delay_rate = 200;
        options.owner_id = 123;
        options.group = SOUND_GROUP_C;
        CHECK(sound_play_sample_with_options(0, 7, -5, 200, 0, &options) == 9);
        record = sound_channel_pool_get(&sound_channel_pool, 9);
        CHECK(record->chance_roll == (chances[index] < 100 ? reference_next() : 0));
        CHECK(record->delay_frames == 480 && record->owner_id == 123);
        CHECK(record->group == SOUND_GROUP_C && record->priority == 7);
        CHECK(record->fp_samplepos == SOUND_SAMPLE_INT_TO_FIX(18));
        CHECK(record->fp_period == SOUND_SAMPLE_FIXED_ONE / 2);
        CHECK(record->volume[0] == 0 && record->volume[1] == 100);
        CHECK(sound_id(9) == 1 && sound_is_active(9) && sound_query_channel(1) == 9);
        CHECK(!sound_channel_prepare_mix(9, record, 200, &output_start));
        CHECK(record->delay_frames == 380 && output_start == 0);
        CHECK(!sound_channel_prepare_mix(9, record, 758, &output_start));
        CHECK(record->delay_frames == 1 && record->chance == chances[index]);
        CHECK(sound_channel_prepare_mix(9, record, 4, &output_start) == audible[index]);
        CHECK(output_start == 2 && record->delay_frames == 0);
        CHECK(record->chance == SOUND_PLAY_CHANCE_MAX);
        CHECK(sound_is_active(9) == audible[index]);
        CHECK(sound_query_channel(1) == (audible[index] ? 9 : -1));
        if(audible[index]) CHECK(sound_channel_prepare_mix(9, record, 2, &output_start));
        check_streams();
    }
}

static void stream_and_legacy_wrapper_contract(void)
{
    channelstruct *record;
    s_sound_play_options options = chance_options(50);
    fixture_reset();
    fixture_cache[1].stream = true;
    options.start_offset_supplied = true;
    options.start_offset = 13;
    options.loop = true;
    options.loop_offset = 7;
    stream_opens = 0;
    CHECK(sound_play_sample_with_options(1, 0, 50, 50, 100, &options) == -1);
    (void)reference_next();
    record = sound_channel_pool_get(&sound_channel_pool, 0);
    CHECK(audio_global.sample_play_id == 1 && stream_open_calls == 1);
    CHECK(!sound_is_active(0) && record->playid == -1 && record->samplenum == -1);
    CHECK(sound_query_channel(1) == -1);
    check_streams();
    stream_opens = 1;
    CHECK(sound_play_sample_with_options(1, 0, 50, 50, 100, &options) == 0);
    CHECK(record->chance_roll == reference_next());
    CHECK(sound_id(0) == 2 && record->active == CHANNEL_LOOPING);
    CHECK(record->fp_samplepos == SOUND_SAMPLE_INT_TO_FIX(13));
    CHECK(record->fp_loop_start == SOUND_SAMPLE_INT_TO_FIX(7));
    CHECK(record->stream.next_source_frame == 13 && record->stream.loop_start_frame == 7);
    CHECK(record->stream_source == SOUND_CHANNEL_STREAM_SOURCE_WAVE);
    sound_stop_sample(0);
    CHECK(!sound_is_active(0) && sound_query_channel(2) == -1);
    check_streams();

    fixture_reset();
    fixture_cache[0].sample.sampleptr = NULL;
    reload_succeeds = 1;
    options = chance_options(50);
    CHECK(sound_play_sample_with_options(0, 0, 50, 50, 100, &options) == 0);
    CHECK(reload_calls == 1);
    CHECK(sound_channel_pool_get(&sound_channel_pool, 0)->chance_roll == reference_next());
    check_streams();

    fixture_reset();
    CHECK(sound_play_sample(0, 0, 50, 50, 100) == 0);
    CHECK(sound_loop_sample_offset(1, 0, 50, 50, 100, 13, 7) == 1);
    CHECK(sound_play_sample_offset(2, 0, 50, 50, 100, 11) == 2);
    CHECK(sound_loop_sample(0, 0, 50, 50, 100) == 3);
    CHECK(sound_channel_pool_get(&sound_channel_pool, 1)->active == CHANNEL_LOOPING);
    CHECK(sound_channel_pool_get(&sound_channel_pool, 2)->fp_samplepos == SOUND_SAMPLE_INT_TO_FIX(11));
    CHECK(sound_query_channel(4) == 3);
    sound_stop_sample(0);
    CHECK(sound_play_sample(0, 0, 50, 50, 100) == 0);
    CHECK(sound_query_channel(1) == -1 && sound_query_channel(5) == 0);
    check_streams();
}

static void frame_collection_contract(void)
{
    const uint64_t candidates = (UINT64_C(1) << 0) | (UINT64_C(1) << 2);
    s_frame_sound_collection collection;
    s_frame_sound sounds[3];
    s_frame_sound_action action;
    channelstruct *record;
    uint64_t selected;
    int index;
    fixture_reset();
    CHECK(frame_sound_select_random_status(0) == 0);
    CHECK(frame_sound_select_random_status(UINT64_C(1) << 63) == (UINT64_C(1) << 63));
    check_streams();
    selected = frame_sound_select_random_status(candidates | (UINT64_C(1) << 63));
    CHECK(selected && !(selected & (selected - 1)));
    CHECK((selected & (candidates | (UINT64_C(1) << 63))) == selected);
    (void)reference_next();
    check_streams();

    memset(&collection, 0, sizeof(collection));
    memset(sounds, 0, sizeof(sounds));
    for(index = 0; index < 3; ++index)
    {
        sounds[index].sample = index;
        sounds[index].channel = -1;
        sounds[index].chance = index < 2 ? 50 : 100;
        sounds[index].delay = 2;
        sounds[index].group = SOUND_GROUP_B;
        collection.slots[index * 2] = &sounds[index];
    }
    collection.active_status = candidates | (UINT64_C(1) << 4);
    collection.random_status = candidates;
    fixture_reset();
    frame_sound_execute_collection(&collection, 456);
    (void)reference_next();
    record = sound_channel_pool_get(&sound_channel_pool, 0);
    CHECK(record->chance_roll == reference_next());
    CHECK(record->samplenum == 0 || record->samplenum == 1);
    CHECK(record->owner_id == 456 && record->group == SOUND_GROUP_B);
    CHECK(record->delay_frames == 480 && record->volume[0] == 67);
    CHECK(sound_channel_pool_get(&sound_channel_pool, 1)->samplenum == 2);
    CHECK(audio_global.sample_play_id == 2);
    check_streams();

    /* The same loaded candidates still select on the audio node when host
     * admission fails. Reduced candidate sets likewise leave gameplay alone. */
    fixture_reset();
    mixing_inited = 0;
    frame_sound_execute_collection(&collection, 456);
    (void)reference_next();
    CHECK(audio_global.sample_play_id == 0);
    check_streams();
    fixture_reset();
    collection.active_status &= ~(UINT64_C(1) << 2);
    frame_sound_execute_collection(&collection, 456);
    CHECK(sound_channel_pool_get(&sound_channel_pool, 0)->samplenum == 0);
    CHECK(sound_channel_pool_get(&sound_channel_pool, 0)->chance_roll == reference_next());
    CHECK(audio_global.sample_play_id == 2);
    check_streams();
    fixture_reset();
    sounds[0].sample = SAMPLE_ID_NONE;
    frame_sound_execute_collection(&collection, 456);
    CHECK(audio_global.sample_play_id == 1);
    CHECK(sound_channel_pool_get(&sound_channel_pool, 0)->samplenum == 2);
    check_streams();

    /* Production frame actions execute before submission, preserving actual
     * channel reuse and play-ID behavior instead of synthetic audio handles. */
    fixture_reset();
    CHECK(sound_play_sample(0, 0, 50, 50, 100) == 0);
    memset(&action, 0, sizeof(action));
    action.type = FRAME_SOUND_CHANNEL_ACTION_STOP;
    action.channel = 0;
    collection.action = &action;
    collection.action_count = 1;
    collection.active_status = UINT64_C(1) << 4;
    frame_sound_execute_collection(&collection, 456);
    CHECK(audio_global.sample_play_id == 2);
    CHECK(sound_query_channel(1) == -1 && sound_query_channel(2) == 0);
    CHECK(sound_channel_pool_get(&sound_channel_pool, 0)->samplenum == 2);
    check_streams();
}

int main(void)
{
    rejected_admission_contract();
    priority_and_capacity_contract();
    delayed_chance_contract();
    stream_and_legacy_wrapper_contract();
    frame_collection_contract();
    sound_channel_pool_destroy(&sound_channel_pool);
    random_node_clear_dynamic();
    printf("Random node audio integration: %u checks passed.\n", checks);
    return 0;
}
