/*
 * OpenBOR - http://www.chronocrash.com
 * -----------------------------------------------------------------------
 * All rights reserved, see LICENSE in OpenBOR root for details.
 *
 * Copyright (c)  OpenBOR Team
 */

// Generic control stuff (keyboard+joystick)

#include "video.h"
#include "globals.h"
#include "control.h"
#include "stristr.h"
#include "sblaster.h"
#include "joysticks.h"
#include "openbor.h"

#define T_AXIS 7000

#ifdef ANDROID
#include "jniutils.h"
#endif

SDL_Joystick *joystick[JOY_LIST_TOTAL];         // SDL struct for joysticks
SDL_Haptic *joystick_haptic[JOY_LIST_TOTAL];   // SDL haptic for joysticks
static int usejoy;						        // To be or Not to be used?
static int numjoy;						        // Number of Joy(s) found
static int lastkey;						        // Last keyboard key Pressed
static int lastjoy;                             // Last joystick button/axis/hat input

/* Damon V. Caskey - 2026-11-29
 * SDL device indices change as pads disconnect; instance IDs identify events.
 * Keep connected pads in their existing OpenBOR slots and reuse only free slots.
 */
static int joystick_slot_for_instance(SDL_JoystickID instance)
{
    int slot;
    if(instance < 0) return -1;
    for(slot = 0; slot < JOY_LIST_TOTAL; ++slot)
    {
        if(joystick[slot] && SDL_JoystickInstanceID(joystick[slot]) == instance)
            return slot;
    }
    return -1;
}

static int open_joystick_device(int device_index);

int sdl_game_started  = 0;

extern int default_keys[MAX_BTN_NUM];
extern s_playercontrols default_control;

#ifdef ANDROID
extern int nativeWidth;
extern int nativeHeight;
static TouchStatus touch_info;
extern unsigned touchstates[MAXTOUCHB];

static void clear_android_touch(void)
{
    memset(&touch_info, 0, sizeof(touch_info));
    memset(touchstates, 0, sizeof(unsigned) * MAXTOUCHB);
}
#endif

/*
Here is where we aquiring all joystick events
and map them to BOR's layout.  Currently support
up to 4 controllers.
*/
void getPads(Uint8* keystate, Uint8* keystate_def)
{
	int i, j, x, axis;
	SDL_Event ev;
	while(SDL_PollEvent(&ev))
	{
#ifdef ANDROID
        /* Damon V. Caskey - 2026-11-20
         * Preserve native screen contents on the rendering thread before SDL
         * suspends the Android surface, and restore presentation on resume. */
        video_handle_event(&ev);
#endif
		switch(ev.type)
		{
			case SDL_KEYDOWN:
				lastkey = ev.key.keysym.scancode;
				if((keystate[SDL_SCANCODE_LALT] || keystate[SDL_SCANCODE_RALT]) && (lastkey == SDL_SCANCODE_RETURN))
				{
					video_fullscreen_flip();
					keystate[SDL_SCANCODE_RETURN] = 0;
				}
				if(lastkey != SDL_SCANCODE_F10) break;
				borShutdown(0, DEFAULT_SHUTDOWN_MESSAGE);
				break;
#ifdef ANDROID
			case SDL_APP_WILLENTERBACKGROUND:
				clear_android_touch();
				break;
			case SDL_WINDOWEVENT:
				if(ev.window.event == SDL_WINDOWEVENT_FOCUS_LOST)
					clear_android_touch();
				break;
			case SDL_FINGERDOWN:
			{
				for(i=0; i<MAX_POINTERS; i++)
				{
					if(touch_info.pstatus[i] == TOUCH_STATUS_UP)
					{
						touch_info.pid[i] = ev.tfinger.fingerId;
						touch_info.px[i] = ev.tfinger.x*nativeWidth;
						touch_info.py[i] = ev.tfinger.y*nativeHeight;
						touch_info.pstatus[i] = TOUCH_STATUS_DOWN;

            // migration for White Dragon's vibration logic from SDLActivity.java
            if (is_touchpad_vibration_enabled() &&
                is_touch_area(touch_info.px[i], touch_info.py[i]))
            {
              jniutils_vibrate_device();
            }

						break;
					}
				}
				control_update_android_touch(&touch_info, MAX_POINTERS, keystate, keystate_def);
			}
				break;
			case SDL_FINGERUP:
			{
				for(i=0; i<MAX_POINTERS; i++)
				{
					if(touch_info.pstatus[i] == TOUCH_STATUS_DOWN
					   && touch_info.pid[i] == ev.tfinger.fingerId)
					{
						touch_info.pstatus[i] = TOUCH_STATUS_UP;
						break;
					}
				}
				control_update_android_touch(&touch_info, MAX_POINTERS, keystate, keystate_def);
			}
				break;
			case SDL_FINGERMOTION:
			{
				for(i=0; i<MAX_POINTERS; i++)
				{
					if(touch_info.pstatus[i] == TOUCH_STATUS_DOWN
					   && touch_info.pid[i] == ev.tfinger.fingerId)
					{
						touch_info.px[i] = ev.tfinger.x*nativeWidth;
						touch_info.py[i] = ev.tfinger.y*nativeHeight;
						touch_info.pstatus[i] = TOUCH_STATUS_DOWN;
						break;
					}
				}
				control_update_android_touch(&touch_info, MAX_POINTERS, keystate, keystate_def);
			}
				break;
#endif
			case SDL_QUIT:
				borShutdown(0, DEFAULT_SHUTDOWN_MESSAGE);
				break;

			case SDL_JOYBUTTONUP:
				for(i=0; i<JOY_LIST_TOTAL; i++)
				{
					if(joystick[i] && SDL_JoystickInstanceID(joystick[i]) == ev.jbutton.which)
					{
						if(joysticks[i].Type == JOY_TYPE_GAMEPARK)
						{
							if(ev.jbutton.button == 0 || ev.jbutton.button == 7 || ev.jbutton.button == 1) joysticks[i].Hats &= ~(JoystickBits[1]);
							if(ev.jbutton.button == 6 || ev.jbutton.button == 5 || ev.jbutton.button == 7) joysticks[i].Hats &= ~(JoystickBits[2]);
							if(ev.jbutton.button == 4 || ev.jbutton.button == 3 || ev.jbutton.button == 5) joysticks[i].Hats &= ~(JoystickBits[3]);
							if(ev.jbutton.button == 2 || ev.jbutton.button == 1 || ev.jbutton.button == 3) joysticks[i].Hats &= ~(JoystickBits[4]);
							if(ev.jbutton.button >= 8 && ev.jbutton.button <= 18) joysticks[i].Buttons &= ~(JoystickBits[ev.jbutton.button - 3]);
						}
						/*else
                        {
                            // add key flag from event
                            #ifdef ANDROID
                            joysticks[i].Buttons &= 0x00 << ev.jbutton.button;
                            #endif
                        }*/
					}
				}
				break;

			case SDL_JOYBUTTONDOWN:
				for(i=0; i<JOY_LIST_TOTAL; i++)
				{
					if (joystick[i] && SDL_JoystickInstanceID(joystick[i]) == ev.jbutton.which
					    && ev.jbutton.button < joysticks[i].NumButtons)
					{
						//printf("Button down: controller %i, button %i\n", i, ev.jbutton.button);
						lastjoy = 1 + i * JOY_MAX_INPUTS + ev.jbutton.button;

						// add key flag from event
						/*#ifdef ANDROID
						joysticks[i].Buttons |= 0x01 << ev.jbutton.button;
						#endif*/
					}
				}
				break;

			case SDL_JOYHATMOTION:
				for(i=0; i<JOY_LIST_TOTAL; i++)
				{
					if (joystick[i] && SDL_JoystickInstanceID(joystick[i]) == ev.jhat.which
					    && ev.jhat.hat < joysticks[i].NumHats)
					{
						int hatfirst = 1 + i * JOY_MAX_INPUTS + joysticks[i].NumButtons + 2*joysticks[i].NumAxes + 4*ev.jhat.hat;
						x = (joysticks[i].Hats >> (4*ev.jhat.hat)) & 0x0F; // hat's previous state
						if(ev.jhat.value & SDL_HAT_UP       && !(x & SDL_HAT_UP))       lastjoy = hatfirst;
						if(ev.jhat.value & SDL_HAT_RIGHT    && !(x & SDL_HAT_RIGHT))	lastjoy = hatfirst + 1;
						if(ev.jhat.value & SDL_HAT_DOWN     && !(x & SDL_HAT_DOWN))	    lastjoy = hatfirst + 2;
						if(ev.jhat.value & SDL_HAT_LEFT     && !(x & SDL_HAT_LEFT))	    lastjoy = hatfirst + 3;
						//if(lastjoy) fprintf(stderr, "SDL_JOYHATMOTION - Joystick %i Hat %i (Index %i)\n", i, ev.jhat.hat, lastjoy);

						// add key flag from event (0x01 0x02 0x04 0x08)
						#ifdef ANDROID
						if(ev.jhat.value & SDL_HAT_UP)      joysticks[i].Hats |= (u64)SDL_HAT_UP         << (ev.jhat.hat*4);
						if(ev.jhat.value & SDL_HAT_RIGHT)   joysticks[i].Hats |= (u64)SDL_HAT_RIGHT      << (ev.jhat.hat*4);
						if(ev.jhat.value & SDL_HAT_DOWN)    joysticks[i].Hats |= (u64)SDL_HAT_DOWN       << (ev.jhat.hat*4);
						if(ev.jhat.value & SDL_HAT_LEFT)    joysticks[i].Hats |= (u64)SDL_HAT_LEFT       << (ev.jhat.hat*4);
						#endif
					}
				}
				break;

			case SDL_JOYAXISMOTION:
				for(i=0; i<JOY_LIST_TOTAL; i++)
				{
					if (joystick[i] && SDL_JoystickInstanceID(joystick[i]) == ev.jaxis.which
					    && ev.jaxis.axis < joysticks[i].NumAxes)
					{
						int axisfirst = 1 + i * JOY_MAX_INPUTS + joysticks[i].NumButtons + 2*ev.jaxis.axis;
						x = (joysticks[i].Axes >> (2*ev.jaxis.axis)) & 0x03; // previous state of axis
						if(ev.jaxis.value <  -1*T_AXIS && !(x & 0x01))		lastjoy = axisfirst;
						if(ev.jaxis.value >     T_AXIS && !(x & 0x02))		lastjoy = axisfirst + 1;
						//if(lastjoy) fprintf(stderr, "SDL_JOYAXISMOTION - Joystick %i Axis %i = Position %i (Index %i)\n", i, ev.jaxis.axis, ev.jaxis.value, lastjoy);

						// add key flag from event
						#ifdef ANDROID
                        if(ev.jaxis.value < -1*T_AXIS)  { joysticks[i].Axes |= UINT64_C(1) << (ev.jaxis.axis*2); }
                        if(ev.jaxis.value >    T_AXIS)  { joysticks[i].Axes |= UINT64_C(2) << (ev.jaxis.axis*2); }
                        #endif
					}
				}
				break;

            // PLUG AND PLAY
            case SDL_JOYDEVICEADDED:
                {
                    int slot = open_joystick_device(ev.jdevice.which);
                    char buffer[MAX_BUFFER_LEN];
                    if(slot < 0) break;
                    get_now_string(buffer, MAX_BUFFER_LEN, TIMESTAMP_PATTERN);
                    numjoy = SDL_NumJoysticks();
                    printf("Joystick: \"%s\" connected at port: %d at %s\n",
                           get_joystick_name(joysticks[slot].Name), slot, buffer);
                }
                break;

            case SDL_JOYDEVICEREMOVED:
                {
                    int slot = joystick_slot_for_instance(ev.jdevice.which);
                    if(slot >= 0)
                    {
                        char buffer[MAX_BUFFER_LEN];
                        get_now_string(buffer, MAX_BUFFER_LEN, TIMESTAMP_PATTERN);
                        printf("Joystick: \"%s\" disconnected from port: %d at %s\n",
                               get_joystick_name(joysticks[slot].Name), slot, buffer);
                        close_joystick(slot);
                        numjoy = SDL_NumJoysticks();
                    }
                }
                break;

            default:
                break;
		}

	}

	if(joysticks[0].Type != JOY_TYPE_GAMEPARK)
	{
		// new PC joystick code - forget about SDL joystick events, just do a state check
		SDL_JoystickUpdate();
		for(i = 0; i < JOY_LIST_TOTAL; i++)
		{
			// reset state
			joysticks[i].Axes = joysticks[i].Hats = joysticks[i].Buttons = 0;
			if (joystick[i] == NULL) continue;

			// check buttons
			for(j = 0; j < joysticks[i].NumButtons; j++)
            {
                joysticks[i].Buttons |= (u64)SDL_JoystickGetButton(joystick[i], j) << j;
            }

			// check axes
			for(j = 0; j < joysticks[i].NumAxes; j++)
			{
				axis = SDL_JoystickGetAxis(joystick[i], j);
				if(axis < -1*T_AXIS)  { joysticks[i].Axes |= UINT64_C(1) << (j*2); }
				if(axis >    T_AXIS)  { joysticks[i].Axes |= UINT64_C(2) << (j*2); }
			}

			// check hats
			for(j = 0; j < joysticks[i].NumHats; j++)
            {
                //joysticks[i].Hats |= SDL_JoystickGetHat(joystick[i], j) << (j*4);

                Uint8 hat_value = SDL_JoystickGetHat(joystick[i], j);
                if(hat_value & SDL_HAT_UP)      joysticks[i].Hats |= (u64)SDL_HAT_UP     << (j*4);
                if(hat_value & SDL_HAT_RIGHT)   joysticks[i].Hats |= (u64)SDL_HAT_RIGHT  << (j*4);
                if(hat_value & SDL_HAT_DOWN)    joysticks[i].Hats |= (u64)SDL_HAT_DOWN   << (j*4);
                if(hat_value & SDL_HAT_LEFT)    joysticks[i].Hats |= (u64)SDL_HAT_LEFT   << (j*4);
            }

			// combine axis, hat, and button state into a single value
			joysticks[i].Data = joysticks[i].Buttons;
			if(joysticks[i].NumAxes)
				joysticks[i].Data |= joysticks[i].Axes << joysticks[i].NumButtons;
			if(joysticks[i].NumHats)
				joysticks[i].Data |= joysticks[i].Hats << (joysticks[i].NumButtons + 2*joysticks[i].NumAxes);
		}
	}

}

/*
Convert binary masked data to indexes
*/
static int flag_to_index(u64 flag)
{
	int index = 0;
	u64 bit = 1;
	while(!((bit<<index)&flag) && index<JOY_MAX_INPUTS-1) ++index;
	return index;
}

char* get_joystick_name(const char* name)
{
    if(!name || !*name) return JOY_UNKNOWN_NAME;
    return (char*)name;
}

/*
 * Damon V. Caskey
 * 2026-11-29
 * Open a device index in a free logical slot. SDL startup events can repeat
 * a device already opened by a scan, so identify it before acquiring handles.
 * The packed input bank contains at most 64 bits: buttons, axes, then hats.
 */
static int open_joystick_device(int device_index)
{
    int slot, j, remaining;
    const char *name;
    SDL_Joystick *handle;
    SDL_JoystickID instance;

    if(device_index < 0 || device_index >= SDL_NumJoysticks()) return -1;
    name = SDL_JoystickNameForIndex(device_index);
    if(name && strcmp(name, "Android Accelerometer") == 0) return -1;
    instance = SDL_JoystickGetDeviceInstanceID(device_index);
    if(instance < 0 || joystick_slot_for_instance(instance) >= 0) return -1;
    for(slot = 0; slot < JOY_LIST_TOTAL && joystick[slot]; ++slot) {}
    if(slot == JOY_LIST_TOTAL) return -1;

    handle = SDL_JoystickOpen(device_index);
    if(!handle)
    {
        printf("\nWarning: Unable to initialize joystick device %d! SDL Error: %s\n",
               device_index, SDL_GetError());
        return -1;
    }
    joystick[slot] = handle;
    reset_joystick_map(slot);
    joysticks[slot].NumButtons = MIN(MAX(SDL_JoystickNumButtons(handle), 0), JOY_MAX_INPUTS);
    remaining = JOY_MAX_INPUTS - joysticks[slot].NumButtons;
    joysticks[slot].NumAxes = MIN(MAX(SDL_JoystickNumAxes(handle), 0), remaining / 2);
    remaining -= 2 * joysticks[slot].NumAxes;
    joysticks[slot].NumHats = MIN(MAX(SDL_JoystickNumHats(handle), 0), remaining / 4);
    snprintf(joysticks[slot].Name, sizeof(joysticks[slot].Name), "%s", get_joystick_name(name));

    joystick_haptic[slot] = SDL_HapticOpenFromJoystick(handle);
    if(joystick_haptic[slot] && SDL_HapticRumbleInit(joystick_haptic[slot]) < 0)
    {
        printf("\nWarning: Unable to initialize rumble for joystick: %s in port: %d! SDL Error: %s\n",
               joysticks[slot].Name, slot, SDL_GetError());
    }
    for(j = 1; j <= JOY_MAX_INPUTS; ++j)
    {
        snprintf(joysticks[slot].KeyName[j], sizeof(joysticks[slot].KeyName[j]),
                 "%s", PC_GetJoystickKeyName(slot, j));
    }
    return slot;
}

void open_joystick(int device_index)
{
    open_joystick_device(device_index);
}

/* Scan physical indices without using them as logical player slots. */
void joystick_scan(int scan)
{
    int device_index, count = 0;
    if(!scan) return;
    numjoy = SDL_NumJoysticks();
    for(device_index = 0; device_index < numjoy; ++device_index)
    {
        int slot = open_joystick_device(device_index);
        if(slot < 0) continue;
        ++count;
        if(scan != 2)
        {
            int rumble = joystick_haptic[slot] && SDL_HapticRumbleSupported(joystick_haptic[slot]);
            printf("%d. %s - %d axes, %d buttons, %d hat(s), rumble support: %s\n",
                   slot + 1, get_joystick_name(joysticks[slot].Name),
                   joysticks[slot].NumAxes, joysticks[slot].NumButtons,
                   joysticks[slot].NumHats, rumble ? "yes" : "no");
        }
    }
    if(scan != 2 && !count) printf("No Joystick(s) Found!\n");
}

void reset_joystick_map(int i)
{
	memset(joysticks[i].Name,0,sizeof(joysticks[i].Name));
	memset(joysticks[i].KeyName,0,sizeof(joysticks[i].KeyName));
	joysticks[i].Type = 0;
	joysticks[i].NumHats = 0;
	joysticks[i].NumAxes = 0;
	joysticks[i].NumButtons = 0;
	joysticks[i].Hats = 0;
	joysticks[i].Axes = 0;
	joysticks[i].Buttons = 0;
	joysticks[i].Data = 0;
    set_default_joystick_keynames(i);
}

/*
Reset All data back to Zero and
destroy all SDL Joystick data.
*/
void control_exit()
{
	int i;
	for(i = 0; i < JOY_LIST_TOTAL; i++)
    {
		close_joystick(i);
	}
	usejoy = 0;
	numjoy = 0;
#ifdef ANDROID
	clear_android_touch();
#endif
}

/*
Reset single joystick
*/
void close_joystick(int i)
{
	if(i < 0 || i >= JOY_LIST_TOTAL) return;
	if(joystick_haptic[i] != NULL) SDL_HapticClose(joystick_haptic[i]);
	if(joystick[i] != NULL) SDL_JoystickClose(joystick[i]);
	joystick[i] = NULL;
	joystick_haptic[i] = NULL;
	reset_joystick_map(i);
}

/*
Create default values for joysticks if enabled.
Then scan for joysticks and update their data.
*/
void control_init(int joy_enable)
{
	int i;

	control_exit();
	usejoy = joy_enable;

	//memset(joysticks, 0, sizeof(s_joysticks) * JOY_LIST_TOTAL);
	for(i = 0; i < JOY_LIST_TOTAL; i++)
	{
        joystick[i] = NULL;
        joystick_haptic[i] = NULL;
		reset_joystick_map(i);
	}
	joystick_scan(usejoy);

#ifdef ANDROID
	clear_android_touch();
#endif
}

void set_default_joystick_keynames(int i)
{
	int j;
	for(j = 0; j < JOY_MAX_INPUTS + 1; j++)
	{
		// Kratus (20-04-21) rename all keys when disconnected
		// Kratus (10-2021) Added constants and automatic translation for some Joystick status
		if(j) strcpy(joysticks[i].KeyName[j], JOY_DISCONNECTED_NAME);
	}
}

char *control_getkeyname(unsigned int keycode)
{
	int i;
	for(i = 0; i < JOY_LIST_TOTAL; i++)
	{
		if((keycode >= (JOY_LIST_FIRST + 1 + (i * JOY_MAX_INPUTS))) && (keycode <= JOY_LIST_FIRST + JOY_MAX_INPUTS + (i * JOY_MAX_INPUTS)))
			return (char*)joysticks[i].KeyName[keycode - (JOY_LIST_FIRST + (i * JOY_MAX_INPUTS))];
	}

	if(keycode > SDLK_FIRST && keycode < SDLK_LAST)
		return JOY_GetKeyName(keycode);
	else
	if(keycode == CONTROL_NONE) // Kratus (20-04-21) value used to clear all keys
		return JOY_NONE_NAME; // Kratus (10-2021) Added constants and automatic translation for some Joystick status
	else
		return "...";
}

/*
Set global variable, which is used for
enabling and disabling all joysticks.
*/
int control_usejoy(int enable)
{
	usejoy = enable;
	/* Damon V. Caskey - 2026-11-29
	 * The input menu may have initialized with pads disabled after their add
	 * events were consumed. Open missing devices while keeping occupied slots. */
	if(usejoy) joystick_scan(2);
	return 0;
}

#if ANDROID
/*
Get if touchscreen vibration is active
*/
int is_touchpad_vibration_enabled()
{
	return savedata.is_touchpad_vibration_enabled;
}
#endif

/*
Only used in openbor.c to get current status
of joystick usage.
*/
int control_getjoyenabled()
{
	return usejoy;
}


void control_setkey(s_playercontrols * pcontrols, u64 flag, int key)
{
	/* Damon V. Caskey - 2026-11-29: one binding addresses one logical bit. */
	if(!pcontrols || !flag || (flag & (flag - 1))) return;
	pcontrols->settings[flag_to_index(flag)] = key;
	pcontrols->keyflags = pcontrols->newkeyflags = 0;
}

#if ANDROID
/*
Android touch logic, the rest of the code is in android/jni/video.c,
maybe they'll be merged someday.
*/
extern float bx[MAXTOUCHB];
extern float by[MAXTOUCHB];
extern float br[MAXTOUCHB];
extern unsigned touchstates[MAXTOUCHB];
int hide_t = 5000;
void control_update_android_touch(TouchStatus *touch_info, int maxp, Uint8* keystate, Uint8* keystate_def)
{
	int i, j;
	float tx, ty, tr;
	float r[MAXTOUCHB];
	float dirx, diry, circlea, circleb, tan;

	/* Touch input is composed as logical actions below, independently of
	 * saved keyboard/joystick bindings and SDL's read-only keyboard state.
	 * Damon V. Caskey - 2026-11-29 */
	(void)keystate;
	(void)keystate_def;
	if(!touch_info) return;
	maxp = MIN(MAX(maxp, 0), MAX_POINTERS);

	memset(touchstates, 0, sizeof(touchstates));

	for(j=0; j<MAXTOUCHB; j++)
	{
		r[j] = br[j]*br[j]*(1.5*1.5);
	}
	dirx = (bx[SDID_MOVERIGHT]+bx[SDID_MOVELEFT])/2.0;
	diry = (by[SDID_MOVEUP]+by[SDID_MOVEDOWN])/2.0;
	circlea = bx[SDID_MOVERIGHT]-dirx-br[SDID_MOVEUP];
	circleb = bx[SDID_MOVERIGHT]-dirx+br[SDID_MOVEUP]*1.5;
	circlea *= circlea;
	circleb *= circleb;
	#define tana 0.577350f
	#define tanb 1.732051f
	for (i=0; i<maxp; i++)
	{
		if(touch_info->pstatus[i] == TOUCH_STATUS_UP) continue;
		tx = touch_info->px[i]-dirx;
		ty = touch_info->py[i]-diry;
		tr = tx*tx + ty*ty;
		//direction button logic is different, check a ring instead of individual buttons
		if(tr>circlea && tr<=circleb)
		{
			if(tx<0)
			{
				tan = ty/tx;
				if(tan>=-tana && tan<=tana)
                {
					touchstates[SDID_MOVELEFT] = 1;
				}
				else if(tan<-tanb)
                {
					touchstates[SDID_MOVEDOWN] = 1;
				}
				else if(tan>tanb)
				{
					touchstates[SDID_MOVEUP] = 1;
				}
				else if(ty<0)
				{
					touchstates[SDID_MOVEUP] = touchstates[SDID_MOVELEFT] = 1;
				}
				else
				{
					touchstates[SDID_MOVELEFT] = touchstates[SDID_MOVEDOWN] = 1;
                }
			}
			else if(tx>0)
			{
				tan = ty/tx;
				if(tan>=-tana && tan<=tana)
                {
					touchstates[SDID_MOVERIGHT] = 1;
				}
				else if(tan<-tanb)
				{
					touchstates[SDID_MOVEUP] = 1;
				}
				else if(tan>tanb)
                {
					touchstates[SDID_MOVEDOWN] = 1;
				}
				else if(ty<0)
                {
					touchstates[SDID_MOVEUP] = touchstates[SDID_MOVERIGHT] = 1;
				}
				else
                {
					touchstates[SDID_MOVERIGHT] = touchstates[SDID_MOVEDOWN] = 1;
                }
			}
			else
			{
				if(ty>0)
				{
                    touchstates[SDID_MOVEDOWN] = 1;
				}
				else
				{
				    touchstates[SDID_MOVEUP] = 1;
                }
			}
		}
		//rest buttons
		for(j=0; j<MAXTOUCHB; j++)
		{
			if(j==SDID_MOVERIGHT || j==SDID_MOVEUP ||
				j==SDID_MOVELEFT || j==SDID_MOVEDOWN)
				continue;
			tx = touch_info->px[i]-bx[j];
			ty = touch_info->py[i]-by[j];
			tr = tx*tx + ty*ty;
			if(tr<=r[j])
            {
                touchstates[j] = 1;
            }
		}
	}
	#undef tana
	#undef tanb

	hide_t = timer_gettick() + 5000;


    return;
}

int is_touch_area(float x, float y)
{
	int j;
	float tx, ty, tr;
	float r[MAXTOUCHB];
	float dirx, diry, circlea, circleb, tan;

	for(j=0; j<MAXTOUCHB; j++)
	{
		r[j] = br[j]*br[j]*(1.5*1.5);
	}
	dirx = (bx[SDID_MOVERIGHT]+bx[SDID_MOVELEFT])/2.0;
	diry = (by[SDID_MOVEUP]+by[SDID_MOVEDOWN])/2.0;
	circlea = bx[SDID_MOVERIGHT]-dirx-br[SDID_MOVEUP];
	circleb = bx[SDID_MOVERIGHT]-dirx+br[SDID_MOVEUP]*1.5;
	circlea *= circlea;
	circleb *= circleb;
	#define tana 0.577350f
	#define tanb 1.732051f
    tx = x-dirx;
    ty = y-diry;
    tr = tx*tx + ty*ty;
    //direction button logic is different, check a ring instead of individual buttons
    if(tr>circlea && tr<=circleb)
    {
        if(tx<0)
        {
            tan = ty/tx;
            if(tan>=-tana && tan<=tana)
            {
                return 1;
            }
            else if(tan<-tanb)
            {
                return 1;
            }
            else if(tan>tanb)
            {
                return 1;
            }
            else if(ty<0)
            {
                return 1;
            }
            else
            {
                return 1;
            }
        }
        else if(tx>0)
        {
            tan = ty/tx;
            if(tan>=-tana && tan<=tana)
            {
                return 1;
            }
            else if(tan<-tanb)
            {
                return 1;
            }
            else if(tan>tanb)
            {
                return 1;
            }
            else if(ty<0)
            {
                return 1;
            }
            else
            {
                return 1;
            }
        }
        else
        {
            if(ty>0)
            {
                return 1;
            }
            else
            {
                return 1;
            }
        }
    }
    //rest buttons
    for(j=0; j<MAXTOUCHB; j++)
    {
        if(j==SDID_MOVERIGHT || j==SDID_MOVEUP ||
            j==SDID_MOVELEFT || j==SDID_MOVEDOWN)
            continue;
        tx = x-bx[j];
        ty = y-by[j];
        tr = tx*tx + ty*ty;
        if(tr<=r[j])
        {
            return 1;
        }
    }
	#undef tana
	#undef tanb

	return 0;
}
#endif

int keyboard_getlastkey()
{
		int i, ret = lastkey;
		lastkey = 0;
		for(i = 0; i < JOY_LIST_TOTAL; i++) joysticks[i].Buttons = 0;
		return ret;
}


// Scan input for newly-pressed keys.
// Return value:
// 0  = no key was pressed
// >0 = key code for pressed key
// <0 = error
int control_scankey()
{
	static unsigned ready = 0;
	unsigned k = 0, j = 0;

	k = keyboard_getlastkey();
	j = lastjoy;
	lastjoy = 0;

	if(ready && (k || j))
	{
		ready = 0;
		if(k) return k;
		if(j) return JOY_LIST_FIRST+j;
		else return -1;
	}
	ready = (!k || !j);
	return 0;
}

void control_update(s_playercontrols ** playercontrols, int numplayers)
{
	u64 k;
	unsigned i;
	int player;
	int t;
	s_playercontrols * pcontrols;
	Uint8* keystate = (Uint8*)SDL_GetKeyState(NULL); // Here retrieve keyboard state
	Uint8* keystate_def = (Uint8*)SDL_GetKeyState(NULL); // Here retrieve keyboard state for default
	if(!playercontrols || numplayers < 1 || numplayers > MAX_PLAYERS) return;

	getPads(keystate,keystate_def);

	for(player = 0; player < numplayers; player++){

		pcontrols = playercontrols[player];
		if(!pcontrols) continue;

		k = 0;

		for(i = 0; i < JOY_MAX_INPUTS; i++)
		{
			t = pcontrols->settings[i];
			if(t >= SDLK_FIRST && t < SDLK_LAST){
                if(keystate[t]) k |= (UINT64_C(1)<<i);
			}
		}

        //White Dragon: Set input from default keys overriding previous keys
        //Default keys are available just if no configured keys are pressed!
        if (player <= 0 && !k)
        {
            for(i = 0; i < JOY_MAX_INPUTS; i++)
            {
                t = default_control.settings[i];
                if(t >= SDLK_FIRST && t < SDLK_LAST){
                    if(keystate_def[t]) k |= (UINT64_C(1)<<i);
                }
            }
        }

		if(usejoy)
		{
			for(i = 0; i < JOY_MAX_INPUTS; i++)
			{
				t = pcontrols->settings[i];
				if(t > JOY_LIST_FIRST && t <= JOY_LIST_LAST)
				{
					int portnum = (t-JOY_LIST_FIRST-1) / JOY_MAX_INPUTS;
					int shiftby = (t-JOY_LIST_FIRST-1) % JOY_MAX_INPUTS;
					if(portnum >= 0 && portnum <= JOY_LIST_TOTAL-1)
					{
						if((joysticks[portnum].Data >> shiftby) & 1) k |= (UINT64_C(1)<<i);
					}
				}
			}
		}

#ifdef ANDROID
		/* Touch actions belong to player 1 and also work with menu defaults. */
		if(player == 0)
		{
			for(i = 0; i < MAXTOUCHB && i < JOY_MAX_INPUTS; ++i)
				if(touchstates[i]) k |= UINT64_C(1) << i;
		}
#endif
		pcontrols->kb_break = 0;
		pcontrols->newkeyflags = k & (~pcontrols->keyflags);
		pcontrols->keyflags = k;

		//if (player <= 0) debug_printf("hats: %d, axes: %d, data: %d",joysticks[0].Hats,joysticks[0].Axes,joysticks[0].Data);
	}
}

void control_rumble(int port, int ratio, int msec)
{
    #if SDL
    if(port < 0 || port >= JOY_LIST_TOTAL) return;
    if (joystick[port] != NULL && joystick_haptic[port] != NULL) {
        if(SDL_HapticRumblePlay(joystick_haptic[port], ratio, msec) != 0)
        {
            //printf( "Warning: Unable to play rumble! %s\n", SDL_GetError() );
        }
    }
    #endif
}

