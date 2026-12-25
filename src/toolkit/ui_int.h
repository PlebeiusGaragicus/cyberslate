/*
 * ui_int.h — private shared state between ui.c (screen stack, hotspots, input, main loop),
 * ui_fb.c (framebuffer geometry, FBInk refresh queue, collision-free tracking, tap settle),
 * and ui_widgets.c (headers, buttons, pager, scroller, toast, confirm, tabs).
 */
#ifndef CYBERSLATE_UI_INT_H
#define CYBERSLATE_UI_INT_H

#include "ui.h"

/* Shared state owned by ui.c */
extern double ui_last_input_ms;
extern Screen *ui_drawing_screen;
extern Screen *ui_hex_owner;
extern double ui_hex_x, ui_hex_y, ui_hex_w, ui_hex_h;
extern int ui_overlay_fresh;
void ui_deliver_ev(Ev *e);

/* Framebuffer & refresh layer (ui_fb.c) */
int ui_fb_open(void);
void ui_fb_close(void);
void ui_fb_info(const char **name, const char **codename);
double ui_fb_want_at(void);
void ui_fb_send_wanted(void);
int ui_fb_settling(void);
void ui_fb_arm_settle(int flash);

#endif
