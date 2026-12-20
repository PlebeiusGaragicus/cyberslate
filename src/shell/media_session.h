/*
 * media_session.h — Single OS-layer media coordinator: exclusive audio ownership, AVRCP routing,
 * Now Playing bridge for Control Center, and unified playback state queries.
 */
#ifndef CYBERSLATE_MEDIA_SESSION_H
#define CYBERSLATE_MEDIA_SESSION_H
#include <stddef.h>

typedef struct {
	unsigned mask;          /* AUDIO_ABOOK, AUDIO_READER, AUDIO_SPEAK, AUDIO_PINKNOISE, AUDIO_PYAPP */
	const char *label;      /* human-readable label for awake/logs ("the player", "Pink Noise", …) */
	int (*playing)(void);   /* 1 if actively outputting audio right now */
	int (*paused)(void);    /* 1 if loaded and paused right now */
	void (*release)(void);  /* stop playback & close audio device cleanly */
	int (*avrcp)(int btn);  /* handle AVRCP 0=Play,1=Pause,2=Stop,3=Next,4=Prev; return 1 if handled */
	int (*legacy_busy)(void); /* 1 if a helper is running when btd is inactive */
} MediaEngine;

/* Registration & startup */
void media_init(void);
void media_register(const MediaEngine *eng);

/* Exclusive audio ownership (audio_claim / audio_quiet / audio_back delegate directly to these) */
void media_claim(const char *who, unsigned keep_mask);
void media_quiet(const char *who);
void media_back(const char *who);
void media_stop_all(const char *why);
void media_sleep_prep(void);

/* Queries (used by awake.c, app_button.c, status.c, cyberslate.c) */
const char *media_sounding(void);       /* NULL if nothing playing/recording/in-call; else human label */
int media_is_playing(void);             /* 1 if any media player (not mic/call) is playing */
int media_any_paused(void);             /* 1 if any registered player is loaded & paused */
unsigned media_owner(void);             /* last claimed AUDIO_* mask (0 if none) */

/* Centralized AVRCP & page-button media dispatch (0=Play, 1=Pause, 2=Stop, 3=Next, 4=Prev) */
void media_avrcp(int btn);
int media_route_button(int btn);

/* Control Center Now Playing & Resume Last Played */
int media_last_state(char *title, size_t tn, char *sub, size_t sn);
void media_last_toggle(void);
void media_last_open(void);
void media_resume_last(int play, const char *why);

#endif
