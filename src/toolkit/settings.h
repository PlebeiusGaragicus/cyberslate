/*
 * settings.h — the rows a Settings page is made of. An app's page in Apps (hold its tile) is the app's own:
 *   double myapp_settings(double y)          draws its rows from Y with these, returns the next y
 *   int myapp_settings_tap(const Ev *e)      a tap on one of its hots: 1 if it was its own
 * named in its row of the app table (RApp.settings, .settings_tap: cyberslate.h; docs/writing-an-app.md). Its hot ids
 * start at SETTING_HOT0 (the page's own, Back and Open, are below it).
 */
#ifndef SETTINGS_H
#define SETTINGS_H
#define SETTING_HOT0 300
double setting_section(double y, const char *title);                                  /* a grey heading and a rule */
double setting_row(double y, int hot_id, const char *name, const char *value);        /* name … value › */
double setting_switch(double y, int hot_id, const char *name, const char *sub, int on);   /* name, a line under it, a switch */
/* NAME over a row of N choices, CUR black; choice K's hot is HOT0 + K */
double setting_choice(double y, const char *name, const char *const *labels, int n, int cur, int hot0);
double setting_check(double y, int hot_id, const char *name, int on);                 /* one of a list to pick from: name … ✓ */
double setting_stepper(double y, int hot_minus, int hot_plus, const char *name, const char *value);   /* a number: name … − value + */
#endif
