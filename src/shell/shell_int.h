/*
 * shell_int.h — private declarations shared across shell.c, power_state.c, and watchers.c.
 */
#ifndef CYBERSLATE_SHELL_INT_H
#define CYBERSLATE_SHELL_INT_H
#include <stddef.h>
#include <sys/types.h>
#include "cyberslate.h"
#include "shell.h"

typedef struct { volatile unsigned beat; volatile int hung; } Live;

#define WOKE_MARK run_path("woke")   /* the last power 0 (seconds, CLOCK_MONOTONIC): the input process reads it */
#define LATE_SS_S 6                  /* covered this soon after a wake: Amazon's sleep screen's window, late */

/* Shared process state (shell.c) */
extern Live *shell_live;
extern pid_t shell_main_pid;
extern char shell_fifo[300];
extern int shell_from_library;

/* Framebuffer wake watch (xfbink.c / host_stubs.c) */
void rb_watch(int on);
long rb_watch_check(int *x0, int *y0, int *x1, int *y1);
void rb_watch_dump(const char *seen, const char *ours);

/* Sleep, wake, radio suspension, and power event dispatch (power_state.c) */
int shell_power_state(char *st, size_t n);
void power_state_tick(void);

/* Helper watcher children and power-button capture (watchers.c) */
void watchers_start_all(int children, int evdev_child, int btd_unified);
void watchers_start_input(int children, int evdev_child);
void watchers_tick(void);
void watchers_kill_all(void);
int powerkey_clear_cede(void);

#endif
