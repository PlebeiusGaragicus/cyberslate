/*
 * app_example.h — what Tally's row in the app table names (src/shell/app_apps.c, the one file of the system that
 * includes an app's header). The app itself includes the toolkit and, for anything of the system's, src/shell/os.h.
 */
#ifndef APP_EXAMPLE_H
#define APP_EXAMPLE_H
#include "ui.h"

extern Screen example_screen;
void icon_example(double cx, double cy, double s, int g);
double example_settings(double y);
int example_settings_tap(const Ev *e);

#endif
