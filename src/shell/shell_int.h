/*
 * shell_int.h — private declarations shared across shell.c, power_state.c, and watchers.c (in-process sysbus).
 */
#ifndef CYBERSLATE_SHELL_INT_H
#define CYBERSLATE_SHELL_INT_H
#include <stddef.h>
#include <sys/types.h>
#include "cyberslate.h"
#include "shell.h"

extern pid_t shell_main_pid;

int shell_power_state(char *st, size_t n);
int shell_render_sleepscreen(const char *why);
void power_state_tick(void);

void watchers_start_all(int live_hw, int live_bus);
void watchers_start_input(int live_bus);
void watchers_tick(void);
void watchers_kill_all(void);

#endif
