/*
 * chat_ui.h — shared reply-box, Send button, scroll-to-bottom ↓ pill, and timestamp helpers
 * used by app_whitenoise.c and app_bitchat.c.
 */
#ifndef CYBERSLATE_CHAT_UI_H
#define CYBERSLATE_CHAT_UI_H

#include <stddef.h>
#include <time.h>

#define CHAT_E_PT 11.0
#define CHAT_SB 62.0
#define CHAT_MAX_LINES 4
#define CHAT_BOX_R 28.0
#define CHAT_BOX_PX 22.0
#define CHAT_BOX_PY 12.0
#define CHAT_DOWN_R 30.0

void chat_clock_str(time_t t, char *o, size_t n);
double chat_box_bottom(void);
double chat_box_h(int lines);
double chat_box_top(int lines);
double chat_box_x(void);
double chat_box_w(void);
double chat_msgs_bottom(int lines);
void chat_place_editor(int lines);
int chat_box_empty(void);
void chat_send_xy(double *x, double *y);
void chat_draw_send(int hot_id, int enabled);
void chat_repaint_send(int hot_id, int enabled);
void chat_draw_box(int lines, int hot_send, int enabled, const char *placeholder);
void chat_draw_down_arrow(double msgs_bot);
int chat_on_down_arrow(double x, double y, double off, double msgs_bot);

#endif
