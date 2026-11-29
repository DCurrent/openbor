/*
 * OpenBOR - http://www.chronocrash.com
 * -----------------------------------------------------------------------
 * All rights reserved, see LICENSE in OpenBOR root for details.
 *
 * Copyright (c)  OpenBOR Team
 */

#include "sdlport.h"
#include "packfile.h"
#include "ram.h"
#include "video.h"
#include "opengl.h"
#include "menu.h"
#include "engine_profile.h"
#include "spriteq.h"
#include <time.h>
#include <unistd.h>

#undef usleep

#ifdef DARWIN
#include <CoreFoundation/CoreFoundation.h>
#elif WIN
#undef main
#endif

char packfile[MAX_FILENAME_LEN] = {"bor.pak"};
#if ANDROID
#include <unistd.h>
char rootDir[MAX_BUFFER_LEN] = {""};
#endif
char paksDir[MAX_FILENAME_LEN] = {"Paks"};
char savesDir[MAX_FILENAME_LEN] = {"Saves"};
char logsDir[MAX_FILENAME_LEN] = {"Logs"};
char screenShotsDir[MAX_FILENAME_LEN] = {"ScreenShots"};

// sleeps for the given number of microseconds
#if _POSIX_C_SOURCE >= 199309L
void _usleep(u32 usec)
{
    struct timespec sleeptime;
    sleeptime.tv_sec = usec / 1000000LL;
    sleeptime.tv_nsec = (usec % 1000000LL) * 1000;
    nanosleep(&sleeptime, NULL);
}
#endif

#if ANDROID
char* AndroidRoot(char *relPath)
{
	static char filename[MAX_FILENAME_LEN];
	strcpy(filename, rootDir);
	strcat(filename, relPath);
	return filename;
}
#endif

/*
 * Damon V. Caskey
 * 2026-11-12
 * 2026-11-20 - Release Android's owned GLES context before SDL shutdown.
 * End the platform session after native rendering has released its resources.
 * SDL must remain available until the renderer has synchronized live screens
 * and destroyed the graphics context that owns their texture storage.
 */
void borExit(int reset)
{
	/* Flush the final partial measurement window before the shutdown delay or
	 * context teardown can be mistaken for gameplay work. */
	engine_profile_shutdown();

	/*
	 * Damon V. Caskey
	 * 2026-11-29
	 * Command blocks and their sorting/depth workspaces retain the largest
	 * queue used during this process. Release that storage only at terminal
	 * shutdown, including failures that exit before initialization completes.
	 * Queue cleanup owns bookkeeping alone; its borrowed images and mesh
	 * resources remain under their existing renderer/game lifetimes.
	 */
	spriteq_shutdown();
	SDL_Delay(1000);

	/* Drain native drawing while its SDL window and GL context remain valid. */
#ifdef ANDROID
    video_shutdown();
#else
	video_gl_shutdown();
#endif

	/* All context-dependent cleanup is complete before SDL shuts down its devices. */
	SDL_Quit(); // call this instead of atexit(SDL_Quit); It's best practice!
    exit(reset);
}

int main(int argc, char *argv[])
{
#ifndef SKIP_CODE
	char pakname[MAX_FILENAME_LEN] = {""};
#endif
#ifdef CUSTOM_SIGNAL_HANDLER
	struct sigaction sigact;
#endif

#ifdef DARWIN
	char resourcePath[PATH_MAX] = {""};
	CFBundleRef mainBundle;
	CFURLRef resourcesDirectoryURL;
	mainBundle = CFBundleGetMainBundle();
	resourcesDirectoryURL = CFBundleCopyResourcesDirectoryURL(mainBundle);
	if(!CFURLGetFileSystemRepresentation(resourcesDirectoryURL, true, (UInt8 *) resourcePath, PATH_MAX))
	{
		borExit(0);
	}
	CFRelease(resourcesDirectoryURL);
	chdir(resourcePath);
#endif

#ifdef CUSTOM_SIGNAL_HANDLER
	sigact.sa_sigaction = handleFatalSignal;
	sigact.sa_flags = SA_RESTART | SA_SIGINFO;

	if(sigaction(SIGSEGV, &sigact, NULL) != 0)
	{
		printf("Error setting signal handler for %d (%s)\n", SIGSEGV, strsignal(SIGSEGV));
		borExit(EXIT_FAILURE);
	}
#endif

	setSystemRam();
	initSDL();

	packfile_mode(0);

#ifdef ANDROID

        strcpy(rootDir, SDL_AndroidGetExternalStoragePath());
        strcat(rootDir, "/");
        strcpy(paksDir, SDL_AndroidGetExternalStoragePath());
        strcat(paksDir, "/Paks");
        strcpy(savesDir, SDL_AndroidGetExternalStoragePath());
        strcat(savesDir, "/Saves");
        strcpy(logsDir, SDL_AndroidGetExternalStoragePath());
        strcat(logsDir, "/Logs");
        strcpy(screenShotsDir, SDL_AndroidGetExternalStoragePath());
        strcat(screenShotsDir, "/ScreenShots");
        
	dirExists(rootDir, 1);
    chdir(rootDir);
#endif

	dirExists(paksDir, 1);
	dirExists(savesDir, 1);
	dirExists(logsDir, 1);
	dirExists(screenShotsDir, 1);

	/*
	 * Damon V. Caskey
	 * 2026-11-29
	 * Prepare the first 256 command slots and their workspaces before either
	 * the launcher or the game can submit drawings. Later peaks add blocks;
	 * ordinary clears and level/video changes reuse the retained allocation.
	 * Directory setup precedes allocation so startup failures can be logged.
	 */
	spriteq_init();

   // Test command line argument to launch MOD
   int romArg = 0;
   if(argc == 2) {
      memcpy(packfile, argv[1], strlen(argv[1]));
      if(fileExists(packfile)) {
         romArg = 1;
      }
   }

   if(!romArg) {
       Menu();
   }

#ifndef SKIP_CODE
	getPakName(pakname, -1);
	video_set_window_title(pakname);
#endif
	openborMain(argc, argv);
	borExit(0);
	return 0;
}

