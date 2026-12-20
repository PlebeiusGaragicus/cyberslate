/*
 * shell.h — what the shared process (shell.c: the window, the input, power, radio and power-key helpers, the wake,
 * `shot`, `sleepscreen`, main) asks of the program built with it.
 * Each program defines every prog_* once: the CyberSlate in src/system/cyberslate.c, Bitchit in
 * chit/src/bitchit_main.c.
 */
#ifndef SHELL_H
#define SHELL_H

#include "cyberslate.h"

/* What the command line names: an app, or a deep link to a screen further in (prog_start_parse). Fields a program
 * doesn't use stay 0 */
typedef struct {
	const char *app, *open, *info;   /* app: the table's name; open: then cyberslate_open(open); info: apps:info's ID */
	Screen *first;
	int st, ph, light, util;         /* (the CyberSlate's deep links: Storytime's, Photos'; light: apps:status) */
} Start;

/* ---- each program's ---------------------------------------------------------------------------------------------- */
extern const char *const prog_dir;   /* its folder on the Kindle (CYBERSLATE_DIR's default): /mnt/us/cyberslate, /mnt/us/chit */
extern const char *const prog_exe;   /* its program's name in DIR/bin: rossini, chit */
extern const char *const prog_usage; /* its own commands and deep links, for the usage line */
/* first thing in main, in every process (the app, the watcher, a child): the shared files' settings for it */
void prog_init(void);
/* a command of its own (a child with no window: a page, a sync …): 1 if it was one, its exit code in *RC */
int prog_command(const char *cmd, int argc, char **argv, int *rc);
int prog_start_parse(const char *app, Start *st);   /* 1 if APP opens */
void prog_start_push(const Start *st);              /* its first screens, after setup */
void prog_setup(const Start *st, int shot);         /* the shared screens set for it: before the shell's own settings */
void prog_setup_late(void);                         /* after the header's slot (status_setup): its header and root rules */
Screen *prog_inner_screen(const char *name);        /* `shot APP+NAME`: a screen further in */
extern int (*prog_goto)(const char *name);         /* (NULL: none) `shot APP+NAME` where NAME is no Screen: 1 = the app
                                                    * on top opened it itself (the CyberSlate's Python apps) */
Screen *prog_sleep_screen(const char **mode);      /* `sleepscreen [MODE]`: *MODE NULL → its default; the screen to
                                                    * draw (NULL: nothing, exit 4) */
int prog_is_apps(Screen *t);                        /* the front app's name is "apps" while T is on top (battlog.c) */
void prog_tick(void);                               /* once a second, with the shell's */
void prog_powerkey(void);                           /* a tap of the power button while it's ours (powerkey_take) */
/* a headphone button (AVRCP, acsbtfd's BTavrcpCommand: 0 Play, 3 Next, 4 Previous), heard by the app's own child; the
 * program's (the CyberSlate's: the last played, again), set in prog_init. NULL: not listened for (Bitchit). Our players'
 * helpers hear the same broadcast: the program ignores it while one of them runs */
extern void (*prog_headphones)(int button);
/* a watcher of the program's own (the CyberSlate: the headset's, headset.c), run in a child that ends with the app: its
 * body, given the way to say things, and what the loop does with each `WHAT VALUE` it says. NULL: none (Bitchit) */
extern void (*prog_watch_main)(void (*tell)(const char *what, int value));
extern void (*prog_told)(const char *what, int value);
/* going to sleep (power 1), before the lock is armed: the program's (Bitchit: back to the wallet). NULL: nothing */
extern void (*prog_sleeping)(void);
extern void (*prog_woke)(void);   /* (power 0, after the lock's wake: the CyberSlate's double tap; Bitchit: NULL) */
/* what woke it (Apps mode; the program's log only, nothing acts on them): powerd's wakeupFromSuspend, out of
 * a suspend after SECS (the power button's wake, and an alarm's under the sleep screen): the program's, NULL: nothing
 * (Bitchit); and outOfScreenSaver's own number at the last `power 0` (-1: not said, e.g. the wake made up for a
 * power 0 that never came), for prog_woke to read */
extern void (*prog_resumed)(int secs);
extern int shell_wake_src;
void prog_closing(void);                            /* at the end, before the screens are left */
void prog_closed(void);                             /* at the end, after they are */

/* ---- the shell's, for the programs ----------------------------------------------------------------------------- */
int needs_net(const char *app);   /* the table says opening APP turns Wi-Fi on */
void defenv(const char *k, const char *v);   /* setenv unless set */
int sleep_state_ok(void);         /* powerd says the Kindle is asleep */
void powerkey_take(int on);       /* the power button ours (prog_powerkey gets its taps) or powerd's again */
void powerkey_cede(void);         /* the HAL quiet after Amazon's hold menu: powerd's till the next wake (no take till then) */
void powerkey_rehold(void);       /* held: the hold again (at a wake: the sleep let it go) */
void powerkey_keep(void);         /* held: looked at every few seconds, taken again if something else let it go */
void powerkey_quiet(void);        /* a sleep is being asked for: no powerkey_keep for 15 s */

/* xfbink.c / host_stubs.c window & framebuffer hooks used by shell.c */
extern uint32_t xwin;
extern int x_direct;
extern double cyberslate_t0;
extern int rb_hold_refresh, rb_held, rb_cover_hold, rb_cover_held;
extern double rb_last_refresh_at;
void x_rename(void);
void rb_x_damage_all(void);
void rb_x_events(void);
int x_show(void);
int rb_panel_inverted(void);

#endif
