/*
 * media_session.h — Single OS-layer media coordinator: exclusive audio ownership, AVRCP routing,
 * Now Playing bridge for Control Center, and unified playback state queries.
 */
#ifndef CYBERSLATE_MEDIA_SESSION_H
#define CYBERSLATE_MEDIA_SESSION_H
#include <stddef.h>

#include "os.h"

/* The apps' players are the rows given to os_player (os.h). These two are the system's own: a Python app's sound, and the
 * voice that reads aloud */
extern const OsPlayer player_pyapp, player_speak;
const OsPlayer *media_player_of(const char *app);   /* the row in which the app APP's recordings play (NULL: none) */
int media_has_face(const StandbyFace *f);           /* 1 if F is a registered audio player's StandbyFace */

/* Exclusive audio ownership (audio_claim / audio_quiet / audio_back delegate directly to these) */
void media_claim(const char *who, const OsPlayer *keep);   /* every player but KEEP (NULL: every one) stops */
void media_quiet(const char *who);
void media_back(const char *who);

/* Queries (used by awake.c, app_button.c, status.c, cyberslate.c) */
const char *media_sounding(void);       /* NULL if nothing playing/recording/in-call; else human label */
int media_is_playing(void);             /* 1 if any media player (not mic/call) is playing */
int media_any_paused(void);             /* 1 if any registered player is loaded & paused */

int media_program_running(const OsPlayer *but);   /* 1 if a player's program runs (playing or not), but for BUT's: it has the headphones */

/* What the system asks of whichever players there are (os.h: OsPlayer) */
int media_bookmark(int dry);            /* what is in a player, bookmarked where it is: 1 done (DRY: there is something) */
const char *media_fetching(void);       /* a player's app fetches from the network: which, said so; NULL: none */
void media_sync(void);                  /* the owner's sync: what the players' apps have to fetch */
void media_again(const char *screen);   /* the shell started again with SCREEN in front before: its player shows it */
void media_quit(void);                  /* the shell ends */

/* Centralized AVRCP & page-button media dispatch (0=Play, 1=Pause, 2=Stop, 3=Next, 4=Prev) */
void media_avrcp(int btn);
int media_route_button(int btn);

/* Control Center Now Playing & Resume Last Played */
int media_last_state(char *title, size_t tn, char *sub, size_t sn);
void media_last_toggle(void);
void media_last_open(void);
void media_resume_last(int play, const char *why);

#endif
