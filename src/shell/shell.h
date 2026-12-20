/*
 * shell.h — interface between the shared shell (shell.c / power_state.c / watchers.c) and cyberslate.c.
 */
#ifndef SHELL_H
#define SHELL_H

#include "cyberslate.h"

typedef struct {
	const char *app, *open, *info;
	Screen *first;
	int st, ph, light, util;
} Start;

/* ---- program hooks (cyberslate.c) -------------------------------------------------------------------------------- */
extern const char *const prog_dir;   /* default CYBERSLATE_DIR: /opt/cyberslate */
extern const char *const prog_exe;   /* cyberslate */
extern const char *const prog_usage;
void prog_init(void);
int prog_command(const char *cmd, int argc, char **argv, int *rc);
int prog_start_parse(const char *app, Start *st);
void prog_start_push(const Start *st);
void prog_setup(const Start *st, int shot);
void prog_setup_late(void);
Screen *prog_inner_screen(const char *name);
extern int (*prog_goto)(const char *name);
Screen *prog_sleep_screen(const char **mode);
int prog_is_apps(Screen *t);
void prog_tick(void);
void prog_powerkey(void);
extern void (*prog_headphones)(int button);
extern void (*prog_told)(const char *what, int value);
extern void (*prog_sleeping)(void);
extern void (*prog_woke)(void);
extern void (*prog_resumed)(int secs);
extern int shell_wake_src;
void prog_closing(void);
void prog_closed(void);

/* ---- shell services ---------------------------------------------------------------------------------------------- */
int needs_net(const char *app);
void defenv(const char *k, const char *v);
int sleep_state_ok(void);
void powerkey_take(int on);
void powerkey_rehold(void);

/* xfbink.c / host_stubs.c framebuffer hooks */
extern double cyberslate_t0;
extern int rb_hold_refresh, rb_held;
extern double rb_last_refresh_at;
int rb_panel_inverted(void);

#endif
