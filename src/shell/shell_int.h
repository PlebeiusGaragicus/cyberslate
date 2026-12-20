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

extern Live *shell_live;
extern pid_t shell_main_pid;
extern char shell_fifo[300];

int shell_power_state(char *st, size_t n);
void power_state_tick(void);

void watchers_start_all(int children, int evdev_child);
void watchers_start_input(int evdev_child);
void watchers_tick(void);
void watchers_kill_all(void);

#endif
