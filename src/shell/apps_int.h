/*
 * apps_int.h — private declarations shared across app_apps.c, app_icons.c, app_wordmark.c, and app_info.c.
 */
#ifndef CYBERSLATE_APPS_INT_H
#define CYBERSLATE_APPS_INT_H
#include "cyberslate.h"

enum { HOT_APP0 = 100, HOT_WORDMARK = 90 };

/* Built-in vector tile icons (app_icons.c) */
void icon_kindle_kid(double cx, double cy, double s, int g);
void icon_readalong(double cx, double cy, double s, int g);
void icon_audiobooks(double cx, double cy, double s, int g);
void icon_podcasts(double cx, double cy, double s, int g);
void icon_journal_paper(double cx, double cy, double s, int g);
void icon_cyber_eye(double cx, double cy, double s, int g);
void icon_news_pile(double cx, double cy, double s, int g);
void icon_papers(double cx, double cy, double s, int g);
void icon_calendar_page(double cx, double cy, double s, int g);
void icon_hotspot(double cx, double cy, double s, int g);

/* Wordmark font selector & renderer (app_wordmark.c) */
void apps_wm_draw(double wm_l, double wm_w);
extern Screen wordmark_screen;

/* Per-app Settings page & Top-Bar Genie Settings hook (app_info.c) */
void apps_info_open(int i);
int apps_genie_show(void);
void apps_genie_open(void);
extern Screen app_info_screen;

/* Shared app table and tile helpers (app_apps.c) */
int apps_count(void);
const RApp *apps_row(int i);
int apps_find_idx(const char *id);
void apps_draw_tile(int i, double cx, double cy, double s);
double apps_wm_side(void);

#endif
