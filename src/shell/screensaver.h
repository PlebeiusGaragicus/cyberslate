/*
 * screensaver.h — what the slate shows while it sleeps (screensaver.c; config/screensaver.conf).
 */
#ifndef CYBERSLATE_SCREENSAVER_H
#define CYBERSLATE_SCREENSAVER_H
#include <stddef.h>
#include "ui.h"

const char *screensaver_mode(void);   /* "today" (the default), "blockclock", "photo", "none" or an app's id */
const char *screensaver_mode_name(void);   /* its name ("Today", "Block Clock", …) */
void screensaver_set(const char *id);
int screensaver_updates(void);        /* Updates while asleep: wakes a day, 0 (Off), 1 (midnight) or 4 */
void screensaver_updates_set(const char *id);   /* off, midnight or 4 */
void screensaver_photo_path(char *p, size_t n);   /* the Photo mode's picture: config/sleep-photo.jpg */
int screensaver_have_photo(void);

/* the modes there are: the fixed ones, then the Python apps' sleep faces */
#define SS_MAX 16
#define SS_FIXED 4
#define SS_PHOTO 2   /* (indexes in ss_modes) */
#define SS_NONE 3
typedef struct { const char *id, *name; } SsMode;
extern SsMode ss_modes[SS_MAX];
extern int ss_nmodes;
void screensaver_modes_load(void);    /* the apps' faces read again */
int screensaver_order(int *o);        /* the modes offered, in order, as indexes (O holds SS_MAX): how many */
int screensaver_offered(int i);

extern Screen sleepphoto_screen;      /* `cyberslate sleepscreen photo`: that picture filling the screen (cropped, no bars) */
extern Screen sleepblur_screen;       /* `cyberslate sleepscreen none`: the screen it went to sleep on, blurred */
const char *sleep_under_path(void);   /* the grab None draws (SLEEP_UNDER; CYBERSLATE_SLEEP_UNDER: tests) */
Gray cover_load(const char *path, int w, int h);   /* a picture as large as covers W × H device px */
void cover_draw(const Gray *g, Rect box);          /* … centred on BOX, clipped to it */
#endif
