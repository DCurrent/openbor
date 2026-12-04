/*
 * OpenBOR - http://www.chronocrash.com
 * -----------------------------------------------------------------------
 * All rights reserved. See LICENSE in OpenBOR root for license details.
 *
 * Copyright (c)  OpenBOR Team
 */

 #include "scriptcommon.h"
#include "../gamelib/meshmap_events_runtime.h"
#include "../gamelib/meshmap_entity.h"
#include <float.h>
#include <math.h>

/*
 * Damon V. Caskey
 * 2026-12-02
 * Rebinding an entity's script collection changes the outer owner of every
 * local container, even when shared compiled interpreters stay registered.
 * Renew identity without clearing values or invoking creator callbacks.
 */
static void entity_property_renew_script_lifetimes(s_scripts *scripts)
{
    size_t index;
    Script **contexts = (Script **)scripts;
    if(!scripts) return;
    for(index = 0; index < sizeof(*scripts) / sizeof(*contexts); ++index)
    {
        if(contexts[index])
            Varlist_Checkpoint_BeginLifetime(contexts[index]->varlist);
    }
}

typedef struct {
	e_entity_properties property;
	const char* id_string;
	e_property_access_config_flags config_flags;
	size_t              offset;
	VARTYPE             type;
} entity_property_info;

#define PROPERTY_MEMBER_OFFSET(type, member) ((size_t)&(((type *)0)->member))

/*
 * Damon V. Caskey
 * 2026-11-29
 * Match each property's access type to its native member. Boolean flags remain
 * script integers but require typed bool access to preserve neighboring state.
 * Timers, counters, and signed values use their complete 64-bit fields; native
 * pointers and floating-point values retain their own script representations.
 */
static const entity_property_info entity_properties[] = {
	{.property = ENTITY_PROPERTY_AI_DISABLE,
	.id_string = "ENTITY_PROPERTY_AI_DISABLE",
	.config_flags = PROPERTY_ACCESS_CONFIG_MACRO_DEFAULT | PROPERTY_ACCESS_CONFIG_BOOLEAN,
	.offset = PROPERTY_MEMBER_OFFSET(entity, noaicontrol),
	.type = VT_INTEGER },

	{.property = ENTITY_PROPERTY_AI_TARGET_ENTITY,
	.id_string = "ENTITY_PROPERTY_AI_TARGET_ENTITY",
	.config_flags = PROPERTY_ACCESS_CONFIG_MACRO_DEFAULT | PROPERTY_ACCESS_CONFIG_ENTITY_REFERENCE,
	.offset = PROPERTY_MEMBER_OFFSET(entity, custom_target),
	.type = VT_PTR },

	{.property = ENTITY_PROPERTY_ALTERNATE_IDLE,
	.id_string = "ENTITY_PROPERTY_ALTERNATE_IDLE",
	.config_flags = PROPERTY_ACCESS_CONFIG_MACRO_DEFAULT,
	.offset = PROPERTY_MEMBER_OFFSET(entity, idlemode),
	.type = VT_UINTEGER64 },

	{.property = ENTITY_PROPERTY_ALTERNATE_WALK,
	.id_string = "ENTITY_PROPERTY_ALTERNATE_WALK",
	.config_flags = PROPERTY_ACCESS_CONFIG_MACRO_DEFAULT,
	.offset = PROPERTY_MEMBER_OFFSET(entity, walkmode),
	.type = VT_UINTEGER64 },

	{.property = ENTITY_PROPERTY_ANIMATION,
	.id_string = "ENTITY_PROPERTY_ANIMATION",
	.config_flags = PROPERTY_ACCESS_CONFIG_READ,
	.offset = PROPERTY_MEMBER_OFFSET(entity, animation),
	.type = VT_PTR },

	{.property = ENTITY_PROPERTY_ANIMATION_FRAME,
	.id_string = "ENTITY_PROPERTY_ANIMATION_FRAME",
	.config_flags = PROPERTY_ACCESS_CONFIG_MACRO_DEFAULT,
	.offset = PROPERTY_MEMBER_OFFSET(entity, animpos),
	.type = VT_UINTEGER64 },

	{.property = ENTITY_PROPERTY_ANIMATION_ID,
	.id_string = "ENTITY_PROPERTY_ANIMATION_ID",
	.config_flags = PROPERTY_ACCESS_CONFIG_MACRO_DEFAULT,
	.offset = PROPERTY_MEMBER_OFFSET(entity, animnum),
	.type = VT_UINTEGER64 },

	{.property = ENTITY_PROPERTY_ANIMATION_ID_PREVIOUS,
	.id_string = "ENTITY_PROPERTY_ANIMATION_ID_PREVIOUS",
	.config_flags = PROPERTY_ACCESS_CONFIG_MACRO_DEFAULT,
	.offset = PROPERTY_MEMBER_OFFSET(entity, animnum_previous),
	.type = VT_UINTEGER64 },

	{.property = ENTITY_PROPERTY_ANIMATION_STATE,
	.id_string = "ENTITY_PROPERTY_ANIMATION_STATE",
	.config_flags = PROPERTY_ACCESS_CONFIG_MACRO_DEFAULT,
	.offset = PROPERTY_MEMBER_OFFSET(entity, animating),
	.type = VT_INTEGER },

	{.property = ENTITY_PROPERTY_ANIMATION_TIME,
	.id_string = "ENTITY_PROPERTY_ANIMATION_TIME",
	.config_flags = PROPERTY_ACCESS_CONFIG_MACRO_DEFAULT,
	.offset = PROPERTY_MEMBER_OFFSET(entity, nextanim),
	.type = VT_UINTEGER64 },

	{.property = ENTITY_PROPERTY_ARROW_STATE,
	.id_string = "ENTITY_PROPERTY_ARROW_STATE",
	.config_flags = PROPERTY_ACCESS_CONFIG_MACRO_DEFAULT | PROPERTY_ACCESS_CONFIG_BOOLEAN,
	.offset = PROPERTY_MEMBER_OFFSET(entity, arrowon),
	.type = VT_INTEGER },

	{.property = ENTITY_PROPERTY_ATTACK_ID_INCOMING,
	.id_string = "ENTITY_PROPERTY_ATTACK_ID_INCOMING",
	.config_flags = PROPERTY_ACCESS_CONFIG_READ | PROPERTY_ACCESS_CONFIG_STATIC_POINTER,
	.offset = PROPERTY_MEMBER_OFFSET(entity, attack_id_incoming),
	.type = VT_PTR },

	{.property = ENTITY_PROPERTY_ATTACK_ID_OUTGOING,
	.id_string = "ENTITY_PROPERTY_ATTACK_ID_OUTGOING",
	.config_flags = PROPERTY_ACCESS_CONFIG_MACRO_DEFAULT,
	.offset = PROPERTY_MEMBER_OFFSET(entity, attack_id_outgoing),
	.type = VT_UINTEGER64 },

	{.property = ENTITY_PROPERTY_ATTACK_STATE,
	.id_string = "ENTITY_PROPERTY_ATTACK_STATE",
	.config_flags = PROPERTY_ACCESS_CONFIG_MACRO_DEFAULT,
	.offset = PROPERTY_MEMBER_OFFSET(entity, attacking),
	.type = VT_INTEGER },

	{.property = ENTITY_PROPERTY_AUTOKILL,
	.id_string = "ENTITY_PROPERTY_AUTOKILL",
	.config_flags = PROPERTY_ACCESS_CONFIG_MACRO_DEFAULT,
	.offset = PROPERTY_MEMBER_OFFSET(entity, autokill),
	.type = VT_INTEGER },

	{.property = ENTITY_PROPERTY_BACK_HIT_DIRECTION,
	.id_string = "ENTITY_PROPERTY_BACK_HIT_DIRECTION",
	.config_flags = PROPERTY_ACCESS_CONFIG_MACRO_DEFAULT,
	.offset = PROPERTY_MEMBER_OFFSET(entity, normaldamageflipdir),
	.type = VT_INTEGER },

	{.property = ENTITY_PROPERTY_BIND,
	.id_string = "ENTITY_PROPERTY_BIND",
	.config_flags = PROPERTY_ACCESS_CONFIG_READ | PROPERTY_ACCESS_CONFIG_STATIC_POINTER,
	.offset = PROPERTY_MEMBER_OFFSET(entity, binding),
	.type = VT_PTR },

	{.property = ENTITY_PROPERTY_BLAST_STATE,
	.id_string = "ENTITY_PROPERTY_BLAST_STATE",
	.config_flags = PROPERTY_ACCESS_CONFIG_MACRO_DEFAULT,
	.offset = PROPERTY_MEMBER_OFFSET(entity, projectile),
	.type = VT_INTEGER },

	{.property = ENTITY_PROPERTY_BLINK,
	.id_string = "ENTITY_PROPERTY_BLINK",
	.config_flags = PROPERTY_ACCESS_CONFIG_MACRO_DEFAULT | PROPERTY_ACCESS_CONFIG_BOOLEAN,
	.offset = PROPERTY_MEMBER_OFFSET(entity, blink),
	.type = VT_INTEGER },

	{.property = ENTITY_PROPERTY_BLOCK_STATE,
	.id_string = "ENTITY_PROPERTY_BLOCK_STATE",
	.config_flags = PROPERTY_ACCESS_CONFIG_MACRO_DEFAULT,
	.offset = PROPERTY_MEMBER_OFFSET(entity, blocking),
	.type = VT_INTEGER },

	{.property = ENTITY_PROPERTY_BOSS,
	.id_string = "ENTITY_PROPERTY_BOSS",
	.config_flags = PROPERTY_ACCESS_CONFIG_MACRO_DEFAULT | PROPERTY_ACCESS_CONFIG_BOOLEAN,
	.offset = PROPERTY_MEMBER_OFFSET(entity, boss),
	.type = VT_INTEGER },

	{.property = ENTITY_PROPERTY_CHARGE_STATE,
	.id_string = "ENTITY_PROPERTY_CHARGE_STATE",
	.config_flags = PROPERTY_ACCESS_CONFIG_MACRO_DEFAULT | PROPERTY_ACCESS_CONFIG_BOOLEAN,
	.offset = PROPERTY_MEMBER_OFFSET(entity, charging),
	.type = VT_INTEGER },

	{.property = ENTITY_PROPERTY_CHILD,
	.id_string = "ENTITY_PROPERTY_CHILD",
	.config_flags = PROPERTY_ACCESS_CONFIG_MACRO_DEFAULT | PROPERTY_ACCESS_CONFIG_ENTITY_REFERENCE,
	.offset = PROPERTY_MEMBER_OFFSET(entity, subentity),
	.type = VT_PTR },

	{.property = ENTITY_PROPERTY_COLORSET_DEFAULT,
	.id_string = "ENTITY_PROPERTY_COLORSET_DEFAULT",
	.config_flags = PROPERTY_ACCESS_CONFIG_MACRO_DEFAULT,
	.offset = PROPERTY_MEMBER_OFFSET(entity, map),
	.type = VT_INTEGER64 },

	{.property = ENTITY_PROPERTY_COLORSET_DYING_HEALTH_1,
	.id_string = "ENTITY_PROPERTY_COLORSET_DYING_HEALTH_1",
	.config_flags = PROPERTY_ACCESS_CONFIG_MACRO_DEFAULT,
	.offset = PROPERTY_MEMBER_OFFSET(entity, per1),
	.type = VT_UINTEGER64 },

	{.property = ENTITY_PROPERTY_COLORSET_DYING_HEALTH_2,
	.id_string = "ENTITY_PROPERTY_COLORSET_DYING_HEALTH_2",
	.config_flags = PROPERTY_ACCESS_CONFIG_MACRO_DEFAULT,
	.offset = PROPERTY_MEMBER_OFFSET(entity, per2),
	.type = VT_UINTEGER64 },

	{.property = ENTITY_PROPERTY_COLORSET_DYING_INDEX_1,
	.id_string = "ENTITY_PROPERTY_COLORSET_DYING_INDEX_1",
	.config_flags = PROPERTY_ACCESS_CONFIG_MACRO_DEFAULT,
	.offset = PROPERTY_MEMBER_OFFSET(entity, dying),
	.type = VT_UINTEGER64 },

	{.property = ENTITY_PROPERTY_COLORSET_DYING_INDEX_2,
	.id_string = "ENTITY_PROPERTY_COLORSET_DYING_INDEX_2",
	.config_flags = PROPERTY_ACCESS_CONFIG_MACRO_DEFAULT,
	.offset = PROPERTY_MEMBER_OFFSET(entity, dying2),
	.type = VT_UINTEGER64 },

	{.property = ENTITY_PROPERTY_COLORSET_TABLE,
	.id_string = "ENTITY_PROPERTY_COLORSET_TABLE",
	.config_flags = PROPERTY_ACCESS_CONFIG_MACRO_DEFAULT,
	.offset = PROPERTY_MEMBER_OFFSET(entity, colourmap),
	.type = VT_PTR },

	{.property = ENTITY_PROPERTY_COLORSET_TIME,
	.id_string = "ENTITY_PROPERTY_COLORSET_TIME",
	.config_flags = PROPERTY_ACCESS_CONFIG_MACRO_DEFAULT,
	.offset = PROPERTY_MEMBER_OFFSET(entity, maptime),
	.type = VT_UINTEGER64 },

	{.property = ENTITY_PROPERTY_COMBO_STEP,
	.id_string = "ENTITY_PROPERTY_COMBO_STEP",
	.config_flags = PROPERTY_ACCESS_CONFIG_READ | PROPERTY_ACCESS_CONFIG_STATIC_POINTER,
	.offset = PROPERTY_MEMBER_OFFSET(entity, combostep),
	.type = VT_PTR },

	{.property = ENTITY_PROPERTY_COMBO_TIME,
	.id_string = "ENTITY_PROPERTY_COMBO_TIME",
	.config_flags = PROPERTY_ACCESS_CONFIG_MACRO_DEFAULT,
	.offset = PROPERTY_MEMBER_OFFSET(entity, combotime),
	.type = VT_UINTEGER64 },

	{.property = ENTITY_PROPERTY_COMMAND_TIME,
	.id_string = "ENTITY_PROPERTY_COMMAND_TIME",
	.config_flags = PROPERTY_ACCESS_CONFIG_MACRO_DEFAULT,
	.offset = PROPERTY_MEMBER_OFFSET(entity, command_time),
	.type = VT_UINTEGER64 },

	{.property = ENTITY_PROPERTY_DAMAGE_ON_LANDING,
	.id_string = "ENTITY_PROPERTY_DAMAGE_ON_LANDING",
	.config_flags = PROPERTY_ACCESS_CONFIG_READ | PROPERTY_ACCESS_CONFIG_STATIC_POINTER,
	.offset = PROPERTY_MEMBER_OFFSET(entity, damage_on_landing),
	.type = VT_PTR },

	{.property = ENTITY_PROPERTY_DEATH_STATE,
	.id_string = "ENTITY_PROPERTY_DEATH_STATE",
	.config_flags = PROPERTY_ACCESS_CONFIG_MACRO_DEFAULT,
	.offset = PROPERTY_MEMBER_OFFSET(entity, death_state),
	.type = VT_INTEGER },

	{.property = ENTITY_PROPERTY_DEFENSE,
	.id_string = "ENTITY_PROPERTY_DEFENSE",
	.config_flags = PROPERTY_ACCESS_CONFIG_READ,
	.offset = PROPERTY_MEMBER_OFFSET(entity, defense),
	.type = VT_PTR },

	{.property = ENTITY_PROPERTY_DESTINATION_X,
	.id_string = "ENTITY_PROPERTY_DESTINATION_X",
	.config_flags = PROPERTY_ACCESS_CONFIG_MACRO_DEFAULT | PROPERTY_ACCESS_CONFIG_BINARY64,
	.offset = PROPERTY_MEMBER_OFFSET(entity, destx),
	.type = VT_DECIMAL },

	{.property = ENTITY_PROPERTY_DESTINATION_Z,
	.id_string = "ENTITY_PROPERTY_DESTINATION_Z",
	.config_flags = PROPERTY_ACCESS_CONFIG_MACRO_DEFAULT | PROPERTY_ACCESS_CONFIG_BINARY64,
	.offset = PROPERTY_MEMBER_OFFSET(entity, destz),
	.type = VT_DECIMAL },

	{.property = ENTITY_PROPERTY_DIE_ON_LANDING,
	.id_string = "ENTITY_PROPERTY_DIE_ON_LANDING",
	.config_flags = PROPERTY_ACCESS_CONFIG_MACRO_DEFAULT | PROPERTY_ACCESS_CONFIG_BOOLEAN,
	.offset = PROPERTY_MEMBER_OFFSET(entity, die_on_landing),
	.type = VT_INTEGER },

	{.property = ENTITY_PROPERTY_DRAWMETHOD,
	.id_string = "ENTITY_PROPERTY_DRAWMETHOD",
	.config_flags = PROPERTY_ACCESS_CONFIG_MACRO_DEFAULT,
	.offset = PROPERTY_MEMBER_OFFSET(entity, drawmethod),
	.type = VT_PTR },

	{.property = ENTITY_PROPERTY_DROP,
	.id_string = "ENTITY_PROPERTY_DROP",
	.config_flags = PROPERTY_ACCESS_CONFIG_MACRO_DEFAULT | PROPERTY_ACCESS_CONFIG_BOOLEAN,
	.offset = PROPERTY_MEMBER_OFFSET(entity, drop),
	.type = VT_INTEGER },

	{.property = ENTITY_PROPERTY_DUCK_STATE,
	.id_string = "ENTITY_PROPERTY_DUCK_STATE",
	.config_flags = PROPERTY_ACCESS_CONFIG_MACRO_DEFAULT,
	.offset = PROPERTY_MEMBER_OFFSET(entity, ducking),
	.type = VT_INTEGER },

	{.property = ENTITY_PROPERTY_ENTVAR_COLLECTION,
	.id_string = "ENTITY_PROPERTY_ENTVAR_COLLECTION",
	.config_flags = PROPERTY_ACCESS_CONFIG_MACRO_DEFAULT | PROPERTY_ACCESS_CONFIG_VARLIST_REFERENCE,
	.offset = PROPERTY_MEMBER_OFFSET(entity, varlist),
	.type = VT_PTR },

	{.property = ENTITY_PROPERTY_ESCAPE_COUNT,
	.id_string = "ENTITY_PROPERTY_ESCAPE_COUNT",
	.config_flags = PROPERTY_ACCESS_CONFIG_MACRO_DEFAULT,
	.offset = PROPERTY_MEMBER_OFFSET(entity, escapecount),
	.type = VT_UINTEGER64 },

	{.property = ENTITY_PROPERTY_EXISTS,
	.id_string = "ENTITY_PROPERTY_EXISTS",
	.config_flags = PROPERTY_ACCESS_CONFIG_MACRO_DEFAULT | PROPERTY_ACCESS_CONFIG_BOOLEAN,
	.offset = PROPERTY_MEMBER_OFFSET(entity, exists),
	.type = VT_INTEGER },

	{.property = ENTITY_PROPERTY_EXPLODE,
	.id_string = "ENTITY_PROPERTY_EXPLODE",
	.config_flags = PROPERTY_ACCESS_CONFIG_MACRO_DEFAULT,
	.offset = PROPERTY_MEMBER_OFFSET(entity, toexplode),
	.type = VT_INTEGER },

	{.property = ENTITY_PROPERTY_FACTION,
	.id_string = "ENTITY_PROPERTY_FACTION",
	.config_flags = PROPERTY_ACCESS_CONFIG_READ | PROPERTY_ACCESS_CONFIG_STATIC_POINTER,
	.offset = PROPERTY_MEMBER_OFFSET(entity, faction),
	.type = VT_PTR },

	{.property = ENTITY_PROPERTY_FALL_STATE,
	.id_string = "ENTITY_PROPERTY_FALL_STATE",
	.config_flags = PROPERTY_ACCESS_CONFIG_MACRO_DEFAULT | PROPERTY_ACCESS_CONFIG_BOOLEAN,
	.offset = PROPERTY_MEMBER_OFFSET(entity, falling),
	.type = VT_INTEGER },

	{.property = ENTITY_PROPERTY_FREEZE_STATE,
	.id_string = "ENTITY_PROPERTY_FREEZE_STATE",
	.config_flags = PROPERTY_ACCESS_CONFIG_MACRO_DEFAULT | PROPERTY_ACCESS_CONFIG_BOOLEAN,
	.offset = PROPERTY_MEMBER_OFFSET(entity, frozen),
	.type = VT_INTEGER },

	{.property = ENTITY_PROPERTY_FREEZE_TIME,
	.id_string = "ENTITY_PROPERTY_FREEZE_TIME",
	.config_flags = PROPERTY_ACCESS_CONFIG_MACRO_DEFAULT,
	.offset = PROPERTY_MEMBER_OFFSET(entity, freezetime),
	.type = VT_UINTEGER64 },

	{.property = ENTITY_PROPERTY_FUNCTION_TAKE_ACTION,
	.id_string = "ENTITY_PROPERTY_FUNCTION_TAKE_ACTION",
	.config_flags = PROPERTY_ACCESS_CONFIG_MACRO_DEFAULT,
	.offset = PROPERTY_MEMBER_OFFSET(entity, takeaction),
	.type = VT_PTR },

	{.property = ENTITY_PROPERTY_FUNCTION_TAKE_DAMAGE,
	.id_string = "ENTITY_PROPERTY_FUNCTION_TAKE_DAMAGE",
	.config_flags = PROPERTY_ACCESS_CONFIG_MACRO_DEFAULT,
	.offset = PROPERTY_MEMBER_OFFSET(entity, takedamage),
	.type = VT_PTR },

	{.property = ENTITY_PROPERTY_FUNCTION_THINK,
	.id_string = "ENTITY_PROPERTY_FUNCTION_THINK",
	.config_flags = PROPERTY_ACCESS_CONFIG_MACRO_DEFAULT,
	.offset = PROPERTY_MEMBER_OFFSET(entity, think),
	.type = VT_PTR },

	{.property = ENTITY_PROPERTY_FUNCTION_TRY_MOVE,
	.id_string = "ENTITY_PROPERTY_FUNCTION_TRY_MOVE",
	.config_flags = PROPERTY_ACCESS_CONFIG_MACRO_DEFAULT,
	.offset = PROPERTY_MEMBER_OFFSET(entity, trymove),
	.type = VT_PTR },

	{.property = ENTITY_PROPERTY_GET_STATE,
	.id_string = "ENTITY_PROPERTY_GET_STATE",
	.config_flags = PROPERTY_ACCESS_CONFIG_MACRO_DEFAULT | PROPERTY_ACCESS_CONFIG_BOOLEAN,
	.offset = PROPERTY_MEMBER_OFFSET(entity, getting),
	.type = VT_INTEGER },

	{.property = ENTITY_PROPERTY_GRAB_TARGET,
	.id_string = "ENTITY_PROPERTY_GRAB_TARGET",
	.config_flags = PROPERTY_ACCESS_CONFIG_MACRO_DEFAULT | PROPERTY_ACCESS_CONFIG_ENTITY_REFERENCE,
	.offset = PROPERTY_MEMBER_OFFSET(entity, grabbing),
	.type = VT_PTR },

	{.property = ENTITY_PROPERTY_GRAB_WALK_STATE,
	.id_string = "ENTITY_PROPERTY_GRAB_WALK_STATE",
	.config_flags = PROPERTY_ACCESS_CONFIG_MACRO_DEFAULT | PROPERTY_ACCESS_CONFIG_BOOLEAN,
	.offset = PROPERTY_MEMBER_OFFSET(entity, grabwalking),
	.type = VT_INTEGER },

	{.property = ENTITY_PROPERTY_GUARD_POINTS,
	.id_string = "ENTITY_PROPERTY_GUARD_POINTS",
	.config_flags = PROPERTY_ACCESS_CONFIG_MACRO_DEFAULT,
	.offset = PROPERTY_MEMBER_OFFSET(entity, guardpoints),
	.type = VT_INTEGER64 },

	{.property = ENTITY_PROPERTY_GUARD_TIME,
	.id_string = "ENTITY_PROPERTY_GUARD_TIME",
	.config_flags = PROPERTY_ACCESS_CONFIG_MACRO_DEFAULT,
	.offset = PROPERTY_MEMBER_OFFSET(entity, guardtime),
	.type = VT_UINTEGER64 },

	{.property = ENTITY_PROPERTY_HP,
	.id_string = "ENTITY_PROPERTY_HP",
	.config_flags = PROPERTY_ACCESS_CONFIG_MACRO_DEFAULT,
	.offset = PROPERTY_MEMBER_OFFSET(entity, energy_state.health_current),
	.type = VT_INTEGER },

	{.property = ENTITY_PROPERTY_HP_OLD,
	.id_string = "ENTITY_PROPERTY_HP_OLD",
	.config_flags = PROPERTY_ACCESS_CONFIG_MACRO_DEFAULT,
	.offset = PROPERTY_MEMBER_OFFSET(entity, energy_state.health_old),
	.type = VT_INTEGER },

	{.property = ENTITY_PROPERTY_IDLE_STATE,
	.id_string = "ENTITY_PROPERTY_IDLE_STATE",
	.config_flags = PROPERTY_ACCESS_CONFIG_MACRO_DEFAULT,
	.offset = PROPERTY_MEMBER_OFFSET(entity, idling),
	.type = VT_INTEGER },

	{.property = ENTITY_PROPERTY_IN_PAIN,
	.id_string = "ENTITY_PROPERTY_IN_PAIN",
	.config_flags = PROPERTY_ACCESS_CONFIG_MACRO_DEFAULT,
	.offset = PROPERTY_MEMBER_OFFSET(entity, inpain),
	.type = VT_INTEGER },

	{.property = ENTITY_PROPERTY_IN_PAIN_BACK,
	.id_string = "ENTITY_PROPERTY_IN_PAIN_BACK",
	.config_flags = PROPERTY_ACCESS_CONFIG_MACRO_DEFAULT | PROPERTY_ACCESS_CONFIG_BOOLEAN,
	.offset = PROPERTY_MEMBER_OFFSET(entity, inbackpain),
	.type = VT_INTEGER },

	{.property = ENTITY_PROPERTY_INVINCIBLE_STATE,
	.id_string = "ENTITY_PROPERTY_INVINCIBLE_STATE",
	.config_flags = PROPERTY_ACCESS_CONFIG_MACRO_DEFAULT,
	.offset = PROPERTY_MEMBER_OFFSET(entity, invincible),
	.type = VT_INTEGER },

	{.property = ENTITY_PROPERTY_INVINCIBLE_TIME,
	.id_string = "ENTITY_PROPERTY_INVINCIBLE_TIME",
	.config_flags = PROPERTY_ACCESS_CONFIG_MACRO_DEFAULT,
	.offset = PROPERTY_MEMBER_OFFSET(entity, invinctime),
	.type = VT_UINTEGER64 },

	{.property = ENTITY_PROPERTY_ITEM_DATA,
	.id_string = "ENTITY_PROPERTY_ITEM_DATA",
	.config_flags = PROPERTY_ACCESS_CONFIG_MACRO_DEFAULT,
	.offset = PROPERTY_MEMBER_OFFSET(entity, item_properties),
	.type = VT_PTR },

	{.property = ENTITY_PROPERTY_JUMP_ANIMATION_ID,
	.id_string = "ENTITY_PROPERTY_JUMP_ANIMATION_ID",
	.config_flags = PROPERTY_ACCESS_CONFIG_MACRO_DEFAULT,
	.offset = PROPERTY_MEMBER_OFFSET(entity, jump.animation_id),
	.type = VT_UINTEGER64 },

	{.property = ENTITY_PROPERTY_JUMP_STATE,
	.id_string = "ENTITY_PROPERTY_JUMP_STATE",
	.config_flags = PROPERTY_ACCESS_CONFIG_MACRO_DEFAULT | PROPERTY_ACCESS_CONFIG_BOOLEAN,
	.offset = PROPERTY_MEMBER_OFFSET(entity, jumping),
	.type = VT_INTEGER },

	{.property = ENTITY_PROPERTY_JUMP_VELOCITY_X,
	.id_string = "ENTITY_PROPERTY_JUMP_VELOCITY_X",
	.config_flags = PROPERTY_ACCESS_CONFIG_MACRO_DEFAULT | PROPERTY_ACCESS_CONFIG_BINARY64,
	.offset = PROPERTY_MEMBER_OFFSET(entity, jump.velocity.x),
	.type = VT_DECIMAL },

	{.property = ENTITY_PROPERTY_JUMP_VELOCITY_Y,
	.id_string = "ENTITY_PROPERTY_JUMP_VELOCITY_Y",
	.config_flags = PROPERTY_ACCESS_CONFIG_MACRO_DEFAULT | PROPERTY_ACCESS_CONFIG_BINARY64,
	.offset = PROPERTY_MEMBER_OFFSET(entity, jump.velocity.y),
	.type = VT_DECIMAL },

	{.property = ENTITY_PROPERTY_JUMP_VELOCITY_Z,
	.id_string = "ENTITY_PROPERTY_JUMP_VELOCITY_Z",
	.config_flags = PROPERTY_ACCESS_CONFIG_MACRO_DEFAULT | PROPERTY_ACCESS_CONFIG_BINARY64,
	.offset = PROPERTY_MEMBER_OFFSET(entity, jump.velocity.z),
	.type = VT_DECIMAL },

	{.property = ENTITY_PROPERTY_KNOCKDOWN_COUNT,
	.id_string = "ENTITY_PROPERTY_KNOCKDOWN_COUNT",
	.config_flags = PROPERTY_ACCESS_CONFIG_MACRO_DEFAULT | PROPERTY_ACCESS_CONFIG_BINARY64,
	.offset = PROPERTY_MEMBER_OFFSET(entity, knockdowncount),
	.type = VT_DECIMAL },

	{.property = ENTITY_PROPERTY_KNOCKDOWN_TIME,
	.id_string = "ENTITY_PROPERTY_KNOCKDOWN_TIME",
	.config_flags = PROPERTY_ACCESS_CONFIG_MACRO_DEFAULT,
	.offset = PROPERTY_MEMBER_OFFSET(entity, knockdowntime),
	.type = VT_UINTEGER64 },

	{.property = ENTITY_PROPERTY_LAST_DAMAGE_TYPE,
	.id_string = "ENTITY_PROPERTY_LAST_DAMAGE_TYPE",
	.config_flags = PROPERTY_ACCESS_CONFIG_MACRO_DEFAULT,
	.offset = PROPERTY_MEMBER_OFFSET(entity, last_damage_type),
	.type = VT_UINTEGER64 },

	{.property = ENTITY_PROPERTY_LAST_HIT,
	.id_string = "ENTITY_PROPERTY_LAST_HIT",
	.config_flags = PROPERTY_ACCESS_CONFIG_MACRO_DEFAULT | PROPERTY_ACCESS_CONFIG_ENTITY_REFERENCE,
	.offset = PROPERTY_MEMBER_OFFSET(entity, lasthit),
	.type = VT_PTR },

	{.property = ENTITY_PROPERTY_LIFESPAN,
	.id_string = "ENTITY_PROPERTY_LIFESPAN",
	.config_flags = PROPERTY_ACCESS_CONFIG_MACRO_DEFAULT,
	.offset = PROPERTY_MEMBER_OFFSET(entity, lifespancountdown),
	.type = VT_INTEGER64 },

	{.property = ENTITY_PROPERTY_LINK,
	.id_string = "ENTITY_PROPERTY_LINK",
	.config_flags = PROPERTY_ACCESS_CONFIG_MACRO_DEFAULT | PROPERTY_ACCESS_CONFIG_ENTITY_REFERENCE,
	.offset = PROPERTY_MEMBER_OFFSET(entity, link),
	.type = VT_PTR },

	{.property = ENTITY_PROPERTY_MODEL,
	.id_string = "ENTITY_PROPERTY_MODEL",
	.config_flags = PROPERTY_ACCESS_CONFIG_MACRO_DEFAULT,
	.offset = PROPERTY_MEMBER_OFFSET(entity, model),
	.type = VT_PTR },

	{.property = ENTITY_PROPERTY_MODEL_DATA,
	.id_string = "ENTITY_PROPERTY_MODEL_DATA",
	.config_flags = PROPERTY_ACCESS_CONFIG_READ | PROPERTY_ACCESS_CONFIG_STATIC_POINTER,
	.offset = PROPERTY_MEMBER_OFFSET(entity, modeldata),
	.type = VT_PTR },

	{.property = ENTITY_PROPERTY_MODEL_DEFAULT,
	.id_string = "ENTITY_PROPERTY_MODEL_DEFAULT",
	.config_flags = PROPERTY_ACCESS_CONFIG_MACRO_DEFAULT,
	.offset = PROPERTY_MEMBER_OFFSET(entity, defaultmodel),
	.type = VT_PTR },

	{.property = ENTITY_PROPERTY_MOVE_TIME,
	.id_string = "ENTITY_PROPERTY_MOVE_TIME",
	.config_flags = PROPERTY_ACCESS_CONFIG_MACRO_DEFAULT,
	.offset = PROPERTY_MEMBER_OFFSET(entity, nextmove),
	.type = VT_UINTEGER64 },

	{.property = ENTITY_PROPERTY_MOVE_X,
	.id_string = "ENTITY_PROPERTY_MOVE_X",
	.config_flags = PROPERTY_ACCESS_CONFIG_MACRO_DEFAULT | PROPERTY_ACCESS_CONFIG_BINARY64,
	.offset = PROPERTY_MEMBER_OFFSET(entity, movex),
	.type = VT_DECIMAL },

	{.property = ENTITY_PROPERTY_MOVE_Z,
	.id_string = "ENTITY_PROPERTY_MOVE_Z",
	.config_flags = PROPERTY_ACCESS_CONFIG_MACRO_DEFAULT | PROPERTY_ACCESS_CONFIG_BINARY64,
	.offset = PROPERTY_MEMBER_OFFSET(entity, movez),
	.type = VT_DECIMAL },

	{.property = ENTITY_PROPERTY_MP,
	.id_string = "ENTITY_PROPERTY_MP",
	.config_flags = PROPERTY_ACCESS_CONFIG_MACRO_DEFAULT,
	.offset = PROPERTY_MEMBER_OFFSET(entity, energy_state.mp_current),
	.type = VT_INTEGER },

	{.property = ENTITY_PROPERTY_MP_CHARGE_TIME,
	.id_string = "ENTITY_PROPERTY_MP_CHARGE_TIME",
	.config_flags = PROPERTY_ACCESS_CONFIG_MACRO_DEFAULT,
	.offset = PROPERTY_MEMBER_OFFSET(entity, mpchargetime),
	.type = VT_UINTEGER64 },

	{.property = ENTITY_PROPERTY_MP_OLD,
	.id_string = "ENTITY_PROPERTY_MP_OLD",
	.config_flags = PROPERTY_ACCESS_CONFIG_MACRO_DEFAULT,
	.offset = PROPERTY_MEMBER_OFFSET(entity, energy_state.mp_old),
	.type = VT_INTEGER },

	{.property = ENTITY_PROPERTY_MP_TIME,
	.id_string = "ENTITY_PROPERTY_MP_TIME",
	.config_flags = PROPERTY_ACCESS_CONFIG_MACRO_DEFAULT,
	.offset = PROPERTY_MEMBER_OFFSET(entity, magictime),
	.type = VT_UINTEGER64 },

	{.property = ENTITY_PROPERTY_NAME,
	.id_string = "ENTITY_PROPERTY_NAME",
	.config_flags = PROPERTY_ACCESS_CONFIG_MACRO_DEFAULT | PROPERTY_ACCESS_CONFIG_STATIC_LENGTH,
	.offset = PROPERTY_MEMBER_OFFSET(entity, name),
	.type = VT_STR },

	{.property = ENTITY_PROPERTY_NEXT_ATTACK_TIME,
	.id_string = "ENTITY_PROPERTY_NEXT_ATTACK_TIME",
	.config_flags = PROPERTY_ACCESS_CONFIG_MACRO_DEFAULT,
	.offset = PROPERTY_MEMBER_OFFSET(entity, nextattack),
	.type = VT_UINTEGER64 },

	{.property = ENTITY_PROPERTY_NEXT_HIT_TIME,
	.id_string = "ENTITY_PROPERTY_NEXT_HIT_TIME",
	.config_flags = PROPERTY_ACCESS_CONFIG_MACRO_DEFAULT,
	.offset = PROPERTY_MEMBER_OFFSET(entity, next_hit_time),
	.type = VT_UINTEGER64 },

	{.property = ENTITY_PROPERTY_NOGRAB,
	.id_string = "ENTITY_PROPERTY_NOGRAB",
	.config_flags = PROPERTY_ACCESS_CONFIG_MACRO_DEFAULT,
	.offset = PROPERTY_MEMBER_OFFSET(entity, nograb),
	.type = VT_INTEGER64 },

	{.property = ENTITY_PROPERTY_NOGRAB_DEFAULT,
	.id_string = "ENTITY_PROPERTY_NOGRAB_DEFAULT",
	.config_flags = PROPERTY_ACCESS_CONFIG_MACRO_DEFAULT,
	.offset = PROPERTY_MEMBER_OFFSET(entity, nograb_default),
	.type = VT_INTEGER64 },

	{.property = ENTITY_PROPERTY_OBSTRUCTED,
	.id_string = "ENTITY_PROPERTY_OBSTRUCTED",
	.config_flags = PROPERTY_ACCESS_CONFIG_MACRO_DEFAULT | PROPERTY_ACCESS_CONFIG_BOOLEAN,
	.offset = PROPERTY_MEMBER_OFFSET(entity, hitwall),
	.type = VT_INTEGER },

	{.property = ENTITY_PROPERTY_OBSTRUCTION_OVERHEAD,
	.id_string = "ENTITY_PROPERTY_OBSTRUCTION_OVERHEAD",
	.config_flags = PROPERTY_ACCESS_CONFIG_MACRO_DEFAULT | PROPERTY_ACCESS_CONFIG_ENTITY_REFERENCE,
	.offset = PROPERTY_MEMBER_OFFSET(entity, hithead),
	.type = VT_PTR },

	{.property = ENTITY_PROPERTY_OFFENSE,
	.id_string = "ENTITY_PROPERTY_OFFENSE",
	.config_flags = PROPERTY_ACCESS_CONFIG_MACRO_DEFAULT,
	.offset = PROPERTY_MEMBER_OFFSET(entity, offense),
	.type = VT_PTR },

	{.property = ENTITY_PROPERTY_OPPONENT,
	.id_string = "ENTITY_PROPERTY_OPPONENT",
	.config_flags = PROPERTY_ACCESS_CONFIG_MACRO_DEFAULT | PROPERTY_ACCESS_CONFIG_ENTITY_REFERENCE,
	.offset = PROPERTY_MEMBER_OFFSET(entity, opponent),
	.type = VT_PTR },

	{.property = ENTITY_PROPERTY_OWNER,
	.id_string = "ENTITY_PROPERTY_OWNER",
	.config_flags = PROPERTY_ACCESS_CONFIG_MACRO_DEFAULT | PROPERTY_ACCESS_CONFIG_ENTITY_REFERENCE,
	.offset = PROPERTY_MEMBER_OFFSET(entity, owner),
	.type = VT_PTR },

	{.property = ENTITY_PROPERTY_PARENT,
	.id_string = "ENTITY_PROPERTY_PARENT",
	.config_flags = PROPERTY_ACCESS_CONFIG_MACRO_DEFAULT | PROPERTY_ACCESS_CONFIG_ENTITY_REFERENCE,
	.offset = PROPERTY_MEMBER_OFFSET(entity, parent),
	.type = VT_PTR },

	{.property = ENTITY_PROPERTY_PATH_OBSTRUCTED_WAIT,
	.id_string = "ENTITY_PROPERTY_PATH_OBSTRUCTED_WAIT",
	.config_flags = PROPERTY_ACCESS_CONFIG_MACRO_DEFAULT,
	.offset = PROPERTY_MEMBER_OFFSET(entity, pathblocked),
	.type = VT_UINTEGER64 },

	{.property = ENTITY_PROPERTY_PAUSE_TIME,
	.id_string = "ENTITY_PROPERTY_PAUSE_TIME",
	.config_flags = PROPERTY_ACCESS_CONFIG_MACRO_DEFAULT,
	.offset = PROPERTY_MEMBER_OFFSET(entity, pausetime),
	.type = VT_UINTEGER64 },

	{.property = ENTITY_PROPERTY_PLATFORM_LAND,
	.id_string = "ENTITY_PROPERTY_PLATFORM_LAND",
	.config_flags = PROPERTY_ACCESS_CONFIG_MACRO_DEFAULT | PROPERTY_ACCESS_CONFIG_ENTITY_REFERENCE,
	.offset = PROPERTY_MEMBER_OFFSET(entity, landed_on_platform),
	.type = VT_PTR },

	{.property = ENTITY_PROPERTY_PLAYER_INDEX,
	.id_string = "ENTITY_PROPERTY_PLAYER_INDEX",
	.config_flags = PROPERTY_ACCESS_CONFIG_MACRO_DEFAULT,
	.offset = PROPERTY_MEMBER_OFFSET(entity, playerindex),
	.type = VT_INTEGER64 },

	{.property = ENTITY_PROPERTY_POSITION_BASE,
	.id_string = "ENTITY_PROPERTY_POSITION_BASE",
	.config_flags = PROPERTY_ACCESS_CONFIG_MACRO_DEFAULT | PROPERTY_ACCESS_CONFIG_BINARY64,
	.offset = PROPERTY_MEMBER_OFFSET(entity, base),
	.type = VT_DECIMAL },

	{.property = ENTITY_PROPERTY_POSITION_BASE_ALTERNATE,
	.id_string = "ENTITY_PROPERTY_POSITION_BASE_ALTERNATE",
	.config_flags = PROPERTY_ACCESS_CONFIG_MACRO_DEFAULT | PROPERTY_ACCESS_CONFIG_BINARY64,
	.offset = PROPERTY_MEMBER_OFFSET(entity, altbase),
	.type = VT_DECIMAL },

	{.property = ENTITY_PROPERTY_POSITION_DIRECTION,
	.id_string = "ENTITY_PROPERTY_POSITION_DIRECTION",
	.config_flags = PROPERTY_ACCESS_CONFIG_MACRO_DEFAULT,
	.offset = PROPERTY_MEMBER_OFFSET(entity, direction),
	.type = VT_INTEGER },

	{.property = ENTITY_PROPERTY_POSITION_X,
	.id_string = "ENTITY_PROPERTY_POSITION_X",
	.config_flags = PROPERTY_ACCESS_CONFIG_MACRO_DEFAULT | PROPERTY_ACCESS_CONFIG_BINARY64,
	.offset = PROPERTY_MEMBER_OFFSET(entity, position.x),
	.type = VT_DECIMAL },

	{.property = ENTITY_PROPERTY_POSITION_Y,
	.id_string = "ENTITY_PROPERTY_POSITION_Y",
	.config_flags = PROPERTY_ACCESS_CONFIG_MACRO_DEFAULT | PROPERTY_ACCESS_CONFIG_BINARY64,
	.offset = PROPERTY_MEMBER_OFFSET(entity, position.y),
	.type = VT_DECIMAL },

	{.property = ENTITY_PROPERTY_POSITION_Z,
	.id_string = "ENTITY_PROPERTY_POSITION_Z",
	.config_flags = PROPERTY_ACCESS_CONFIG_MACRO_DEFAULT | PROPERTY_ACCESS_CONFIG_BINARY64,
	.offset = PROPERTY_MEMBER_OFFSET(entity, position.z),
	.type = VT_DECIMAL },

	{.property = ENTITY_PROPERTY_PROJECTILE_PRIME,
	.id_string = "ENTITY_PROPERTY_PROJECTILE_PRIME",
	.config_flags = PROPERTY_ACCESS_CONFIG_MACRO_DEFAULT,
	.offset = PROPERTY_MEMBER_OFFSET(entity, projectile_prime),
	.type = VT_INTEGER },

	{.property = ENTITY_PROPERTY_RECURSIVE_EFFECT_COLLECTION,
    .id_string = "ENTITY_PROPERTY_RECURSIVE_EFFECT_COLLECTION",
    .config_flags = PROPERTY_ACCESS_CONFIG_READ,
    .offset = PROPERTY_MEMBER_OFFSET(entity, recursive_effect_collection),
    .type = VT_PTR },

	{.property = ENTITY_PROPERTY_RELEASE_TIME,
	.id_string = "ENTITY_PROPERTY_RELEASE_TIME",
	.config_flags = PROPERTY_ACCESS_CONFIG_MACRO_DEFAULT,
	.offset = PROPERTY_MEMBER_OFFSET(entity, releasetime),
	.type = VT_UINTEGER64 },

	{.property = ENTITY_PROPERTY_RISE_ATTACK_DELAY,
	.id_string = "ENTITY_PROPERTY_RISE_ATTACK_DELAY",
	.config_flags = PROPERTY_ACCESS_CONFIG_MACRO_DEFAULT,
	.offset = PROPERTY_MEMBER_OFFSET(entity, staydown.riseattack),
	.type = VT_UINTEGER64 },

	{.property = ENTITY_PROPERTY_RISE_ATTACK_TIME,
	.id_string = "ENTITY_PROPERTY_RISE_ATTACK_TIME",
	.config_flags = PROPERTY_ACCESS_CONFIG_MACRO_DEFAULT,
	.offset = PROPERTY_MEMBER_OFFSET(entity, staydown.riseattack_stall),
	.type = VT_UINTEGER64 },

	{.property = ENTITY_PROPERTY_RISE_DELAY,
	.id_string = "ENTITY_PROPERTY_RISE_DELAY",
	.config_flags = PROPERTY_ACCESS_CONFIG_MACRO_DEFAULT,
	.offset = PROPERTY_MEMBER_OFFSET(entity, staydown.rise),
	.type = VT_UINTEGER64 },

	{.property = ENTITY_PROPERTY_RISE_STATE,
	.id_string = "ENTITY_PROPERTY_RISE_STATE",
	.config_flags = PROPERTY_ACCESS_CONFIG_MACRO_DEFAULT,
	.offset = PROPERTY_MEMBER_OFFSET(entity, rising),
	.type = VT_INTEGER },

	{.property = ENTITY_PROPERTY_RUN_STATE,
	.id_string = "ENTITY_PROPERTY_RUN_STATE",
	.config_flags = PROPERTY_ACCESS_CONFIG_MACRO_DEFAULT,
	.offset = PROPERTY_MEMBER_OFFSET(entity, running),
	.type = VT_INTEGER },

	{.property = ENTITY_PROPERTY_RUSH,
	.id_string = "ENTITY_PROPERTY_RUSH",
	.config_flags = PROPERTY_ACCESS_CONFIG_READ | PROPERTY_ACCESS_CONFIG_STATIC_POINTER,
	.offset = PROPERTY_MEMBER_OFFSET(entity, rush),
	.type = VT_PTR },

	{.property = ENTITY_PROPERTY_SCRIPT,
	.id_string = "ENTITY_PROPERTY_SCRIPT",
	.config_flags = PROPERTY_ACCESS_CONFIG_MACRO_DEFAULT,
	.offset = PROPERTY_MEMBER_OFFSET(entity, scripts),
	.type = VT_PTR },

	{.property = ENTITY_PROPERTY_SEAL_ENERGY,
	.id_string = "ENTITY_PROPERTY_SEAL_ENERGY",
	.config_flags = PROPERTY_ACCESS_CONFIG_MACRO_DEFAULT,
	.offset = PROPERTY_MEMBER_OFFSET(entity, seal),
	.type = VT_INTEGER64 },

	{.property = ENTITY_PROPERTY_SEAL_TIME,
	.id_string = "ENTITY_PROPERTY_SEAL_TIME",
	.config_flags = PROPERTY_ACCESS_CONFIG_MACRO_DEFAULT,
	.offset = PROPERTY_MEMBER_OFFSET(entity, sealtime),
	.type = VT_UINTEGER64 },

	{.property = ENTITY_PROPERTY_SHADOW_CONFIG_FLAGS,
	.id_string = "ENTITY_PROPERTY_SHADOW_CONFIG_FLAGS",
	.config_flags = PROPERTY_ACCESS_CONFIG_MACRO_DEFAULT,
	.offset = PROPERTY_MEMBER_OFFSET(entity, shadow_config_flags),
	.type = VT_INTEGER },

	{.property = ENTITY_PROPERTY_SLEEP_TIME,
	.id_string = "ENTITY_PROPERTY_SLEEP_TIME",
	.config_flags = PROPERTY_ACCESS_CONFIG_MACRO_DEFAULT,
	.offset = PROPERTY_MEMBER_OFFSET(entity, sleeptime),
	.type = VT_UINTEGER64 },

	{.property = ENTITY_PROPERTY_SORT_ID,
	.id_string = "ENTITY_PROPERTY_SORT_ID",
	.config_flags = PROPERTY_ACCESS_CONFIG_MACRO_DEFAULT,
	.offset = PROPERTY_MEMBER_OFFSET(entity, sortid),
	.type = VT_INTEGER64 },

	{.property = ENTITY_PROPERTY_SPACE_OTHER,
	.id_string = "ENTITY_PROPERTY_SPACE_OTHER",
	.config_flags = PROPERTY_ACCESS_CONFIG_MACRO_DEFAULT | PROPERTY_ACCESS_CONFIG_ENTITY_REFERENCE,
	.offset = PROPERTY_MEMBER_OFFSET(entity, collided_entity),
	.type = VT_PTR },

	{.property = ENTITY_PROPERTY_SPAWN_TYPE,
	.id_string = "ENTITY_PROPERTY_SPAWN_TYPE",
	.config_flags = PROPERTY_ACCESS_CONFIG_MACRO_DEFAULT,
	.offset = PROPERTY_MEMBER_OFFSET(entity, spawntype),
	.type = VT_INTEGER },

	{.property = ENTITY_PROPERTY_SPEED_MULTIPLIER,
	.id_string = "ENTITY_PROPERTY_SPEED_MULTIPLIER",
	.config_flags = PROPERTY_ACCESS_CONFIG_MACRO_DEFAULT | PROPERTY_ACCESS_CONFIG_BINARY64,
	.offset = PROPERTY_MEMBER_OFFSET(entity, speedmul),
	.type = VT_DECIMAL },

	{.property = ENTITY_PROPERTY_STALL_TIME,
	.id_string = "ENTITY_PROPERTY_STALL_TIME",
	.config_flags = PROPERTY_ACCESS_CONFIG_MACRO_DEFAULT,
	.offset = PROPERTY_MEMBER_OFFSET(entity, stalltime),
	.type = VT_UINTEGER64 },

	{.property = ENTITY_PROPERTY_THINK_TIME,
	.id_string = "ENTITY_PROPERTY_THINK_TIME",
	.config_flags = PROPERTY_ACCESS_CONFIG_MACRO_DEFAULT,
	.offset = PROPERTY_MEMBER_OFFSET(entity, nextthink),
	.type = VT_UINTEGER64 },

	{.property = ENTITY_PROPERTY_TIMESTAMP,
	.id_string = "ENTITY_PROPERTY_TIMESTAMP",
	.config_flags = PROPERTY_ACCESS_CONFIG_MACRO_DEFAULT,
	.offset = PROPERTY_MEMBER_OFFSET(entity, timestamp),
	.type = VT_UINTEGER64 },

	{.property = ENTITY_PROPERTY_TO_COST,
	.id_string = "ENTITY_PROPERTY_TO_COST",
	.config_flags = PROPERTY_ACCESS_CONFIG_MACRO_DEFAULT | PROPERTY_ACCESS_CONFIG_BOOLEAN,
	.offset = PROPERTY_MEMBER_OFFSET(entity, tocost),
	.type = VT_INTEGER },

	{.property = ENTITY_PROPERTY_TOSS_TIME,
	.id_string = "ENTITY_PROPERTY_TOSS_TIME",
	.config_flags = PROPERTY_ACCESS_CONFIG_MACRO_DEFAULT,
	.offset = PROPERTY_MEMBER_OFFSET(entity, toss_time),
	.type = VT_UINTEGER64 },

	{.property = ENTITY_PROPERTY_TURN_STATE,
	.id_string = "ENTITY_PROPERTY_TURN_STATE",
	.config_flags = PROPERTY_ACCESS_CONFIG_MACRO_DEFAULT | PROPERTY_ACCESS_CONFIG_BOOLEAN,
	.offset = PROPERTY_MEMBER_OFFSET(entity, turning),
	.type = VT_INTEGER },

	{.property = ENTITY_PROPERTY_TURN_TIME,
	.id_string = "ENTITY_PROPERTY_TURN_TIME",
	.config_flags = PROPERTY_ACCESS_CONFIG_MACRO_DEFAULT,
	.offset = PROPERTY_MEMBER_OFFSET(entity, turntime),
	.type = VT_UINTEGER64 },

	{.property = ENTITY_PROPERTY_UNIQUE_ID,
	.id_string = "ENTITY_PROPERTY_UNIQUE_ID",
	.config_flags = PROPERTY_ACCESS_CONFIG_READ,
	.offset = PROPERTY_MEMBER_OFFSET(entity, unique_id),
	.type = VT_UINTEGER64 },

	{.property = ENTITY_PROPERTY_UPDATE_MARK,
	.id_string = "ENTITY_PROPERTY_UPDATE_MARK",
	.config_flags = PROPERTY_ACCESS_CONFIG_MACRO_DEFAULT,
	.offset = PROPERTY_MEMBER_OFFSET(entity, update_mark),
	.type = VT_INTEGER },

	{.property = ENTITY_PROPERTY_VELOCITY_X,
	.id_string = "ENTITY_PROPERTY_VELOCITY_X",
	.config_flags = PROPERTY_ACCESS_CONFIG_MACRO_DEFAULT | PROPERTY_ACCESS_CONFIG_BINARY64,
	.offset = PROPERTY_MEMBER_OFFSET(entity, velocity.x),
	.type = VT_DECIMAL },

	{.property = ENTITY_PROPERTY_VELOCITY_Y,
	.id_string = "ENTITY_PROPERTY_VELOCITY_Y",
	.config_flags = PROPERTY_ACCESS_CONFIG_MACRO_DEFAULT | PROPERTY_ACCESS_CONFIG_BINARY64,
	.offset = PROPERTY_MEMBER_OFFSET(entity, velocity.y),
	.type = VT_DECIMAL },

	{.property = ENTITY_PROPERTY_VELOCITY_Z,
	.id_string = "ENTITY_PROPERTY_VELOCITY_Z",
	.config_flags = PROPERTY_ACCESS_CONFIG_MACRO_DEFAULT | PROPERTY_ACCESS_CONFIG_BINARY64,
	.offset = PROPERTY_MEMBER_OFFSET(entity, velocity.z),
	.type = VT_DECIMAL },

	{.property = ENTITY_PROPERTY_WALK_STATE,
	.id_string = "ENTITY_PROPERTY_WALK_STATE",
	.config_flags = PROPERTY_ACCESS_CONFIG_MACRO_DEFAULT | PROPERTY_ACCESS_CONFIG_BOOLEAN,
	.offset = PROPERTY_MEMBER_OFFSET(entity, walking),
	.type = VT_INTEGER },

	{.property = ENTITY_PROPERTY_WAYPOINT,
	.id_string = "ENTITY_PROPERTY_WAYPOINT",
	.config_flags = PROPERTY_ACCESS_CONFIG_MACRO_DEFAULT,
	.offset = PROPERTY_MEMBER_OFFSET(entity, waypoints),
	.type = VT_PTR },

	{.property = ENTITY_PROPERTY_WAYPOINT_COUNT,
	.id_string = "ENTITY_PROPERTY_WAYPOINT_COUNT",
	.config_flags = PROPERTY_ACCESS_CONFIG_MACRO_DEFAULT,
	.offset = PROPERTY_MEMBER_OFFSET(entity, numwaypoints),
	.type = VT_UINTEGER64 },

	{.property = ENTITY_PROPERTY_WEAPON_ITEM,
	.id_string = "ENTITY_PROPERTY_WEAPON_ITEM",
	.config_flags = PROPERTY_ACCESS_CONFIG_MACRO_DEFAULT | PROPERTY_ACCESS_CONFIG_ENTITY_REFERENCE,
	.offset = PROPERTY_MEMBER_OFFSET(entity, weapent),
	.type = VT_PTR },

	{.property = ENTITY_PROPERTY_WEAPON_STATE,
	.id_string = "ENTITY_PROPERTY_WEAPON_STATE",
	.config_flags = PROPERTY_ACCESS_CONFIG_MACRO_DEFAULT,
	.offset = PROPERTY_MEMBER_OFFSET(entity, weapon_state),
	.type = VT_INTEGER },

	{.property = ENTITY_PROPERTY_MESHMAP_ENABLED,
	.id_string = "ENTITY_PROPERTY_MESHMAP_ENABLED",
	.config_flags = PROPERTY_ACCESS_CONFIG_MACRO_DEFAULT,
	.offset = PROPERTY_MEMBER_OFFSET(entity, meshmap.enabled),
	.type = VT_INTEGER },

	{.property = ENTITY_PROPERTY_MESHMAP_MAX_SLOPE,
	.id_string = "ENTITY_PROPERTY_MESHMAP_MAX_SLOPE",
	.config_flags = PROPERTY_ACCESS_CONFIG_MACRO_DEFAULT | PROPERTY_ACCESS_CONFIG_BINARY64,
	.offset = PROPERTY_MEMBER_OFFSET(entity, meshmap.max_slope_degrees),
	.type = VT_DECIMAL },

	{.property = ENTITY_PROPERTY_MESHMAP_STEP_HEIGHT,
	.id_string = "ENTITY_PROPERTY_MESHMAP_STEP_HEIGHT",
	.config_flags = PROPERTY_ACCESS_CONFIG_MACRO_DEFAULT | PROPERTY_ACCESS_CONFIG_BINARY64,
	.offset = PROPERTY_MEMBER_OFFSET(entity, meshmap.max_step_height),
	.type = VT_DECIMAL },

	{.property = ENTITY_PROPERTY_MESHMAP_MOVEMENT_PLANE,
	.id_string = "ENTITY_PROPERTY_MESHMAP_MOVEMENT_PLANE",
	.config_flags = PROPERTY_ACCESS_CONFIG_MACRO_DEFAULT,
	.offset = PROPERTY_MEMBER_OFFSET(entity, meshmap.movement_plane),
	.type = VT_INTEGER },

	{.property = ENTITY_PROPERTY_MESHMAP_SUPPORT_ID,
	.id_string = "ENTITY_PROPERTY_MESHMAP_SUPPORT_ID",
	.config_flags = PROPERTY_ACCESS_CONFIG_READ,
	.offset = PROPERTY_MEMBER_OFFSET(entity, meshmap.support_id),
	.type = VT_INTEGER },

	{.property = ENTITY_PROPERTY_MESHMAP_SUPPORT_GROUP,
	.id_string = "ENTITY_PROPERTY_MESHMAP_SUPPORT_GROUP",
	.config_flags = PROPERTY_ACCESS_CONFIG_READ,
	.offset = PROPERTY_MEMBER_OFFSET(entity, meshmap.support_group),
	.type = VT_INTEGER },

	{.property = ENTITY_PROPERTY_MESHMAP_SUPPORT_GENERATION,
	.id_string = "ENTITY_PROPERTY_MESHMAP_SUPPORT_GENERATION",
	.config_flags = PROPERTY_ACCESS_CONFIG_READ,
	.offset = PROPERTY_MEMBER_OFFSET(entity, meshmap.support_generation),
	.type = VT_UINTEGER64 },

	{.property = ENTITY_PROPERTY_MESHMAP_SUPPORT_Y,
	.id_string = "ENTITY_PROPERTY_MESHMAP_SUPPORT_Y",
	.config_flags = PROPERTY_ACCESS_CONFIG_READ | PROPERTY_ACCESS_CONFIG_BINARY64,
	.offset = PROPERTY_MEMBER_OFFSET(entity, meshmap.support_y),
	.type = VT_DECIMAL },

	{.property = ENTITY_PROPERTY_MESHMAP_DROP_REQUEST,
	.id_string = "ENTITY_PROPERTY_MESHMAP_DROP_REQUEST",
	.config_flags = PROPERTY_ACCESS_CONFIG_MACRO_DEFAULT,
	.offset = PROPERTY_MEMBER_OFFSET(entity, meshmap.drop_id),
	.type = VT_INTEGER },

	{.property = ENTITY_PROPERTY_MESHMAP_DROP_ID,
	.id_string = "ENTITY_PROPERTY_MESHMAP_DROP_ID",
	.config_flags = PROPERTY_ACCESS_CONFIG_READ,
	.offset = PROPERTY_MEMBER_OFFSET(entity, meshmap.drop_id),
	.type = VT_INTEGER },

	{.property = ENTITY_PROPERTY_MESHMAP_DROP_GROUP,
	.id_string = "ENTITY_PROPERTY_MESHMAP_DROP_GROUP",
	.config_flags = PROPERTY_ACCESS_CONFIG_READ,
	.offset = PROPERTY_MEMBER_OFFSET(entity, meshmap.drop_group),
	.type = VT_INTEGER },

	{.property = ENTITY_PROPERTY_MESHMAP_DROP_GENERATION,
	.id_string = "ENTITY_PROPERTY_MESHMAP_DROP_GENERATION",
	.config_flags = PROPERTY_ACCESS_CONFIG_READ,
	.offset = PROPERTY_MEMBER_OFFSET(entity, meshmap.drop_generation),
	.type = VT_UINTEGER64 },

	{.property = ENTITY_PROPERTY_MESHMAP_DROP_Y,
	.id_string = "ENTITY_PROPERTY_MESHMAP_DROP_Y",
	.config_flags = PROPERTY_ACCESS_CONFIG_READ | PROPERTY_ACCESS_CONFIG_BINARY64,
	.offset = PROPERTY_MEMBER_OFFSET(entity, meshmap.drop_y),
	.type = VT_DECIMAL },

	{.property = ENTITY_PROPERTY_POOL_ID,
	.id_string = "ENTITY_PROPERTY_POOL_ID",
	.config_flags = PROPERTY_ACCESS_CONFIG_READ,
	.offset = PROPERTY_MEMBER_OFFSET(entity, pool_id),
	.type = VT_UINTEGER64 },

	{.property = ENTITY_PROPERTY_END,
	.id_string = "Entity",
	.config_flags = PROPERTY_ACCESS_CONFIG_NONE,
	.offset = 0,
	.type = VT_EMPTY }
};

#undef PROPERTY_MEMBER_OFFSET

const s_property_access_map entity_get_property_map(const void* acting_object_param, const unsigned int property_index_param)
{
	s_property_access_map property_map = { 0 };
	const entity* acting_object = acting_object_param;

	if (property_index_param < ENTITY_PROPERTY_END) {
		const entity_property_info* info = &entity_properties[property_index_param];
		property_map.config_flags = info->config_flags;
		property_map.id_string = info->id_string;
		property_map.field = (const void*)((const char*)acting_object + info->offset);
		property_map.type = info->type;
	}
	else {
		property_map.config_flags = PROPERTY_ACCESS_CONFIG_NONE;
		property_map.id_string = "Entity";
		property_map.field = NULL;
		property_map.type = VT_EMPTY;
	}

	return property_map;
}

/*
* Caskey, Damon  V.
* 2023-03-03
*
* Return a property. Requires
* an object pointer and property
* constant to access.
*/
HRESULT openbor_get_entity_property(const ScriptVariant* const* varlist, ScriptVariant** const pretvar, const int paramCount)
{
	const char* SELF_NAME = "openbor_get_entity_property(void entity, int property)";
	const unsigned int ARG_OBJECT = 0;
	const unsigned int ARG_PROPERTY = 1;

	/*
	* Clear pass by reference argument used to send
	* property data back to calling script.
	*/
	ScriptVariant_Clear(*pretvar);

	/*
	* Should at least be a pointer to the
	* acting object and a property id.
	*/

    /* Damon V. Caskey - 2026-12-02
     * Validate retained identity and reject container kinds before reading
     * object_type through a candidate entity pointer. */
	if (paramCount < 2 || !varlist
        || !varlist[ARG_OBJECT] || !varlist[ARG_PROPERTY]
        || varlist[ARG_OBJECT]->vt != VT_PTR || !varlist[ARG_OBJECT]->ptrVal
        || !ScriptVariant_ValidateReference(varlist[ARG_OBJECT])
        || ScriptVariant_IsVarlistReference(varlist[ARG_OBJECT])
		|| varlist[ARG_PROPERTY]->vt != VT_INTEGER) {
		printf("\n\n Script error: %s. You must provide a valid object pointer and property id.\n\n", SELF_NAME);
		return E_FAIL;
	}

	/*
	* Now let's make sure the object type is
	* correct (ex. entity vs. model) so we
	* can shut down gracefully if there's
	* a mismatch.
	*/

	const entity* const acting_object = (const entity* const)varlist[ARG_OBJECT]->ptrVal;

	if (acting_object->object_type != OBJECT_TYPE_ENTITY) {
		printf("\n\nScript error: %s. Object pointer is not correct type.\n\n", SELF_NAME);
		*pretvar = NULL;
		return E_FAIL;
	}

	const int property_id_param = (const int)varlist[ARG_PROPERTY]->lVal;

	const e_entity_properties property_id = (e_entity_properties)(property_id_param);
    if(property_id == ENTITY_PROPERTY_MESHMAP_SUPPORT_GROUP
       || property_id == ENTITY_PROPERTY_MESHMAP_DROP_GROUP)
    {
        ScriptVariant_ChangeType(*pretvar, VT_UINTEGER64);
        (*pretvar)->ullVal = property_id == ENTITY_PROPERTY_MESHMAP_SUPPORT_GROUP
            ? acting_object->meshmap.support_group : acting_object->meshmap.drop_group;
        return S_OK;
    }
    if(property_id == ENTITY_PROPERTY_MESHMAP_DROP_REQUEST)
    {
        ScriptVariant_ChangeType(*pretvar, VT_INTEGER);
        (*pretvar)->lVal = acting_object->meshmap.drop_id >= 0;
        return S_OK;
    }

	const s_property_access_map property_map = entity_get_property_map(acting_object, property_id);

	/*
	* If property id is in range, we send
	* the property map and return parameter
	* for population, then exit.
	*/

	if (property_id_param >= 0 && property_id_param < ENTITY_PROPERTY_END) {
		return property_access_get_member(&property_map, *pretvar);
	}

	/*
	* Is this a dump request? If not, then
	* the property id is invalid.
	*/

	if (property_id_param == PROPERTY_ACCESS_DUMP) {
		property_access_dump_members(entity_get_property_map, ENTITY_PROPERTY_END, acting_object);
	}
	else {
		printf("\n\nScript error: %s. Unknown property id (%d). \n\n", SELF_NAME, property_id_param);
		return E_FAIL;
	}

	return S_OK;
}


/*
* Caskey, Damon  V.
* 2018-04-03
*
* Mutate a property. Requires
* the object pointer, a property
* id, and a new value.
*/
HRESULT openbor_set_entity_property(ScriptVariant** varlist, ScriptVariant** const pretvar, const int paramCount)
{
	const char* SELF_NAME = "openbor_set_entity_property(void entity, int property, <mixed> value)";
	const unsigned int ARG_OBJECT = 0;
	const unsigned int ARG_PROPERTY = 1;
	const unsigned int ARG_VALUE = 2;
	const unsigned int ARG_MINIMUM = 3;

	/*
	* Should at least be a pointer to the
	* acting object, a property id, and
	* a new value.
	*/

	if (paramCount < ARG_MINIMUM || !varlist
        || !varlist[ARG_OBJECT] || !varlist[ARG_PROPERTY] || !varlist[ARG_VALUE]
        || varlist[ARG_OBJECT]->vt != VT_PTR || !varlist[ARG_OBJECT]->ptrVal
        || !ScriptVariant_ValidateReference(varlist[ARG_OBJECT])
        || ScriptVariant_IsVarlistReference(varlist[ARG_OBJECT])
		|| varlist[ARG_PROPERTY]->vt != VT_INTEGER) {
		printf("\n\n Script error: %s. You must provide a valid object pointer, property id, and new value.\n\n", SELF_NAME);
		*pretvar = NULL;
		return E_FAIL;
	}

	/*
	* Now let's make sure the object type is
	* correct (ex. entity vs. model) so we
	* can shut down gracefully if there's
	* a mismatch.
	*/

	const entity* const acting_object = (const entity* const)varlist[ARG_OBJECT]->ptrVal;

	if (acting_object->object_type != OBJECT_TYPE_ENTITY) {
		printf("\n\nScript error: %s. Object pointer is not correct type.\n\n", SELF_NAME);
		*pretvar = NULL;
		return E_FAIL;
	}

	const int property_id_param = (const int)varlist[ARG_PROPERTY]->lVal;
	const e_entity_properties property_id = (e_entity_properties)(property_id_param);

	if (property_id_param < 0 || property_id_param >= ENTITY_PROPERTY_END) {
		printf("\n\nScript error: %s. Unknown property id (%d). \n\n", SELF_NAME, property_id_param);
		return E_FAIL;
	}

	/*
	* Get map of property. This is a struct
	* that contains the property variable
	* type, reference to the acting object's
	* appropriate data member, text name,
	* read only, etc.
	*/

    /* Terrain capabilities are validated here before they reach the common
     * property writer. Drop is an action on the current permitted support;
     * it cannot be implemented by assigning an arbitrary support pointer. */
    if(property_id >= ENTITY_PROPERTY_MESHMAP_ENABLED
       && property_id <= ENTITY_PROPERTY_MESHMAP_DROP_Y)
    {
        entity *mutable_entity = (entity *)acting_object;
        DOUBLE number;
        int64_t integer;
        switch(property_id)
        {
        case ENTITY_PROPERTY_MESHMAP_ENABLED:
            if(!(varlist[ARG_VALUE]->vt & VT_INTANY)
               || FAILED(ScriptVariant_Integer64Value(varlist[ARG_VALUE], &integer))
               || (integer != 0 && integer != 1)) return E_FAIL;
            mutable_entity->meshmap.enabled = (int)integer;
            return S_OK;
        case ENTITY_PROPERTY_MESHMAP_MAX_SLOPE:
            if(FAILED(ScriptVariant_DecimalValue(varlist[ARG_VALUE], &number))
               || !isfinite(number) || number < 0.0 || number > 90.0) return E_FAIL;
            mutable_entity->meshmap.max_slope_degrees = (simulation_real_t)number;
            return S_OK;
        case ENTITY_PROPERTY_MESHMAP_STEP_HEIGHT:
            if(FAILED(ScriptVariant_DecimalValue(varlist[ARG_VALUE], &number))
               || !isfinite(number) || number < 0.0) return E_FAIL;
            mutable_entity->meshmap.max_step_height = (simulation_real_t)number;
            return S_OK;
        case ENTITY_PROPERTY_MESHMAP_MOVEMENT_PLANE:
            if(!(varlist[ARG_VALUE]->vt & VT_INTANY)
               || FAILED(ScriptVariant_Integer64Value(varlist[ARG_VALUE], &integer))
               || integer < MESHMAP_PLANE_NONE || integer > MESHMAP_AXIS_Z) return E_FAIL;
            mutable_entity->meshmap.movement_plane = (int)integer;
            return S_OK;
        case ENTITY_PROPERTY_MESHMAP_DROP_REQUEST:
            if(!(varlist[ARG_VALUE]->vt & VT_INTANY)
               || FAILED(ScriptVariant_Integer64Value(varlist[ARG_VALUE], &integer))
               || (integer != 0 && integer != 1)) return E_FAIL;
            ScriptVariant_ChangeType(*pretvar, VT_INTEGER);
            if(integer)
                (*pretvar)->lVal = meshmap_entity_drop(mutable_entity);
            else
            {
                mutable_entity->meshmap.drop_id = -1;
                mutable_entity->meshmap.drop_group = MESHMAP_GROUP_NONE;
                mutable_entity->meshmap.drop_generation = 0;
                (*pretvar)->lVal = 1;
            }
            return S_OK;
        default:
            printf("\nScript error: %s. Meshmap contact state is read-only.\n", SELF_NAME);
            return E_FAIL;
        }
    }

	const s_property_access_map property_map = entity_get_property_map(acting_object, property_id);

	/*
	* Populate the property value on
	* acting object and return OK/FAIL.
	*/

    if(property_id == ENTITY_PROPERTY_ENTVAR_COLLECTION)
    {
        /* Damon V. Caskey - 2026-12-02
         * Resolve a registered container before changing either owner. Stale
         * typed handles cannot rebind a replacement at the same address, and
         * foreign pointers never reach lifetime bookkeeping. Raw registered
         * legacy handles remain usable without gaining checkpoint identity. */
        if(varlist[ARG_VALUE]->vt != VT_PTR ||
           !ScriptVariant_ValidateReference(varlist[ARG_VALUE]) ||
           (varlist[ARG_VALUE]->ptrVal &&
            !ScriptVariant_GetVarlist(varlist[ARG_VALUE])))
        {
            return E_FAIL;
        }
        Varlist *previous = acting_object->varlist;
        HRESULT result = property_access_set_member(acting_object, &property_map,
            varlist[ARG_VALUE]);
        if(SUCCEEDED(result) && previous != acting_object->varlist)
        {
            Varlist_Checkpoint_BeginLifetime(previous);
            Varlist_Checkpoint_BeginLifetime(acting_object->varlist);
        }
        return result;
    }
    if(property_id == ENTITY_PROPERTY_SCRIPT)
    {
        s_scripts *previous = acting_object->scripts;
        HRESULT result = property_access_set_member(acting_object, &property_map,
            varlist[ARG_VALUE]);
        if(SUCCEEDED(result) && previous != acting_object->scripts)
        {
            entity_property_renew_script_lifetimes(previous);
            entity_property_renew_script_lifetimes(acting_object->scripts);
        }
        return result;
    }
    if(property_id == ENTITY_PROPERTY_EXISTS)
    {
        LONG exists;
        const int previous = acting_object->exists != 0;
        HRESULT result;
        if(FAILED(ScriptVariant_IntegerValue(varlist[ARG_VALUE], &exists))) return E_FAIL;
        if(previous && !exists) meshmap_events_runtime_remove((entity *)acting_object);
        result = property_access_set_member(acting_object, &property_map, varlist[ARG_VALUE]);
        if(SUCCEEDED(result) && previous != (acting_object->exists != 0))
        {
            /* Damon V. Caskey - 2026-12-02
             * Re-enabling EXISTS keeps its spawn ID for native owner queries,
             * but must never revive references captured before deactivation.
             * Entity-owned variables likewise belong to this new lifetime.
             */
            Varlist_Checkpoint_BeginLifetime(acting_object->varlist);
            entity_property_renew_script_lifetimes(acting_object->scripts);
            if(!acting_object->exists)
                entity_pool_end_lifetime(acting_object->pool_id, acting_object);
            else
            {
                if(!entity_pool_begin_lifetime(acting_object->pool_id,
                    (entity *)acting_object, acting_object->unique_id))
                {
                    borShutdown(1, "Cannot establish entity reference lifetime after enabling EXISTS.\n");
                    return E_FAIL;
                }
                meshmap_events_runtime_refresh((entity *)acting_object, MESHMAP_EVENT_REASON_UPDATE);
            }
        }
        return result;
    }
	return property_access_set_member(acting_object, &property_map, varlist[ARG_VALUE]);

	return S_OK;
}

/*
* Caskey, Damon V.
* 2021-08-04
*
* Return an attack ID array element value.
*/
HRESULT openbor_get_attack_id_value(ScriptVariant** varlist, ScriptVariant** pretvar, int paramCount)
{
#define SELF_NAME       "get_attack_id_value(void handle, int element)"
#define ARG_MINIMUM     2   // Minimum required arguments.
#define ARG_OBJECT      0   // Handle (pointer to property structure).
#define ARG_ELEMENT		1   // Array element to access.

	LONG* handle = NULL; // Property handle.
	int  element = 0;    // Property argument.

	/*
	* Clear pass by reference argument used to send
	* property data back to calling script.
	*/
	ScriptVariant_Clear(*pretvar);

	/*
	* Verify arguments.There should at least
	* be a pointer for the property handle and an integer
	* to determine which element of the array is accessed.
	*/
	if (paramCount < ARG_MINIMUM
		|| varlist[ARG_OBJECT]->vt != VT_PTR
		|| varlist[ARG_ELEMENT]->vt != VT_INTEGER)
	{
		*pretvar = NULL;
		goto error_local;
	}
	else
	{
		// Populate local vars for readability.
		handle = (LONG*)varlist[ARG_OBJECT]->ptrVal;
		element = (LONG)varlist[ARG_ELEMENT]->lVal;
	}

	/* Don't allow an out of bounds element. */
	if (element < 0 || element > MAX_ATTACK_IDS)
	{
		element = 0;
	}

	ScriptVariant_ChangeType(*pretvar, VT_INTEGER);
	(*pretvar)->lVal = (LONG)handle[element];

	return S_OK;

error_local:

	printf("\nYou must provide a valid handle and element: " SELF_NAME "\n");
	*pretvar = NULL;

	return E_FAIL;

#undef SELF_NAME
#undef ARG_MINIMUM
#undef ARG_ELEMENT
}

/*
* Caskey, Damon  V.
* 2018-04-03
*
* Mutate an entity property. Requires
* the entity handle, a string property
* name, and a new value.
*/
HRESULT openbor_set_attack_id_value(ScriptVariant** varlist, ScriptVariant** pretvar, int paramCount)
{
#define SELF_NAME           "set_attack_id_value(void handle, char property, value)"
#define ARG_MINIMUM         3   // Minimum required arguments.
#define ARG_OBJECT          0   // Handle (pointer to property structure).
#define ARG_ELEMENT        1	// Element to access.
#define ARG_VALUE           2   // New value to apply.

	int     result = S_OK; // Success or error?
	LONG*	handle = NULL; // Property handle.
	int		element = 0;    // Array element to access.

	/*
	* Value carriers to apply on properties after
	* taken from argument.
	*/
	LONG    temp_int;

	/*
	* Verify incoming arguments. There should at least
	* be a pointer for the property handle and an integer
	* to determine which property is accessed.
	*/
	if (paramCount < ARG_MINIMUM
		|| varlist[ARG_OBJECT]->vt != VT_PTR
		|| varlist[ARG_ELEMENT]->vt != VT_INTEGER)
	{
		*pretvar = NULL;
		goto error_local;
	}

	// Populate local handle and property vars.
	handle = (LONG*)varlist[ARG_OBJECT]->ptrVal;
	element = (LONG)varlist[ARG_ELEMENT]->lVal;

	/* Don't allow an out of bounds element. */
	if (element < 0 || element > MAX_ATTACK_IDS)
	{
		element = 0;
	}

	if (SUCCEEDED(ScriptVariant_IntegerValue(varlist[ARG_VALUE], &temp_int)))
	{
		handle[element] = temp_int;
	}

	return result;

	/* Error trapping. */
error_local:

	printf("\nYou must provide a valid handle, element, and new value: " SELF_NAME "\n");

	result = E_FAIL;
	return result;

#undef SELF_NAME
#undef ARG_MINIMUM
#undef ARG_OBJECT
#undef ARG_ELEMENT
#undef ARG_VALUE
}
