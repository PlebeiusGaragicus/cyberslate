/*
 * app_storytime.h — what Storytime's row in the app table names (src/shell/app_apps.c), and its screens.
 */
#ifndef APP_STORYTIME_H
#define APP_STORYTIME_H
#include "ui.h"

extern Screen storytime_screen, storytime_new_screen, storytime_pick_screen, storytime_story_screen;
extern Screen storytime_style_screen, storytime_view_screen;   /* Illustrated: Choose a style, the booklet viewer */
void storytime_show(const char *id, int read);   /* the story page's story, before storytime_story_screen is pushed (a
						 * deep link); READ: then Read it */
double storytime_settings(double y);
int storytime_settings_tap(const Ev *e);

#endif
