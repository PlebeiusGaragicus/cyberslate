#ifndef CYBERSLATE_APPS_H
#define CYBERSLATE_APPS_H
#include "chatdoor.h"
#include "ical.h"
#include "models.h"
#include "ui.h"

/* System screens and shell globals shared across src/shell/ and src/boot/ */
extern Screen ssh_screen, app_info_screen;
extern char self_exe[];   /* path to this binary for spawning subcommands */

/* Radio modes and sleep/awake hooks (wifi.c, radio.c, awake.c) */
#define RADIO_WIFI 1
#define RADIO_BT 2
extern const char *(*radio_hold_hook)(int which);   /* mode name holding radio off, or NULL */
const char *wifi_mode_held(void);
const char *bt_mode_held(void);
const char *wifi_off_say(const char *otherwise);
extern int sleep_ssh_on_wake_file;

#endif
