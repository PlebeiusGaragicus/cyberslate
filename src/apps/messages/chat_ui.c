/* chat_ui.c — see chat_ui.h */
#include <math.h>
#include <string.h>

#include "chat_ui.h"
#include "editor.h"
#include "keyboard.h"
#include "ui.h"

void chat_clock_str(time_t t, char *o, size_t n) {   /* "2:41 PM" */
	struct tm a;
	localtime_r(&t, &a);
	strftime(o, n, "%I:%M %p", &a);
	if (o[0] == '0') memmove(o, o + 1, strlen(o));
}

double chat_box_bottom(void) { return ed_osk() ? KB_TOP - 12 : DH - 18; }
double chat_box_h(int lines) { return lines * ed_line_h() + 2 * CHAT_BOX_PY; }
double chat_box_top(int lines) { return chat_box_bottom() - chat_box_h(lines); }
double chat_box_x(void) { return MARGIN - 6; }
double chat_box_w(void) { return DW - 2 * MARGIN + 6 - CHAT_SB - 12; }
double chat_msgs_bottom(int lines) { return chat_box_top(lines) - 14; }

void chat_place_editor(int lines) {
	double y = chat_box_top(lines) + CHAT_BOX_PY, b = y + lines * ed_line_h();
	ed_area(y, b, b);
}

int chat_box_empty(void) {
	int n;
	const char *t = ed_text(&n);
	for (int i = 0; i < n; i++)
		if (t[i] != ' ' && t[i] != '\n') return 0;
	return 1;
}

void chat_send_xy(double *x, double *y) {
	*x = DW - MARGIN - CHAT_SB / 2;
	*y = chat_box_bottom() - (ed_line_h() + 2 * CHAT_BOX_PY) / 2;
}

void chat_draw_send(int hot_id, int enabled) {
	double cx, cy;
	chat_send_xy(&cx, &cy);
	fill_rect(cx - CHAT_SB / 2 - 4, cy - CHAT_SB / 2 - 4, CHAT_SB + 8, CHAT_SB + 8, WHITE);
	disc(cx, cy, CHAT_SB / 2, !chat_box_empty() && enabled ? BLACK : LIGHT);
	line(cx, cy + 13, cx, cy - 13, 5, WHITE);
	line(cx - 11, cy - 2, cx, cy - 13, 5, WHITE);
	line(cx + 11, cy - 2, cx, cy - 13, 5, WHITE);
	hot_shape(hot_id, cx - CHAT_SB / 2 - 12, cy - CHAT_SB / 2 - 12, CHAT_SB + 24, CHAT_SB + 24,
		  cx - CHAT_SB / 2, cy - CHAT_SB / 2, CHAT_SB, CHAT_SB, CHAT_SB / 2);
}

void chat_repaint_send(int hot_id, int enabled) {
	double cx, cy;
	chat_draw_send(hot_id, enabled);
	chat_send_xy(&cx, &cy);
	update(drect(cx - CHAT_SB / 2 - 4, cy - CHAT_SB / 2 - 4, CHAT_SB + 8, CHAT_SB + 8), WF_GL16, 0);
}

void chat_draw_box(int lines, int hot_send, int enabled, const char *placeholder) {
	double x = chat_box_x(), y = chat_box_top(lines), w = chat_box_w(), h = chat_box_h(lines);
	fill_rect(0, y - 12, DW, h + 24, WHITE);
	round_rect(x, y, w, h, CHAT_BOX_R, WHITE);
	round_frame(x, y, w, h, CHAT_BOX_R, 2.5, ed_kb_on() ? BLACK : GRAY);
	ed_draw_text();
	if (chat_box_empty() && !ed_kb_on() && placeholder)
		text(SANS, CHAT_E_PT, x + CHAT_BOX_PX, y + CHAT_BOX_PY, GRAY, placeholder);
	chat_draw_send(hot_send, enabled);
}

void chat_draw_down_arrow(double msgs_bot) {
	double cx = DW / 2, cy = msgs_bot - CHAT_DOWN_R - 14;
	disc(cx, cy, CHAT_DOWN_R + 4, WHITE);
	disc(cx, cy, CHAT_DOWN_R, BLACK);
	line(cx, cy - 13, cx, cy + 13, 5, WHITE);
	line(cx - 11, cy + 2, cx, cy + 13, 5, WHITE);
	line(cx + 11, cy + 2, cx, cy + 13, 5, WHITE);
}

int chat_on_down_arrow(double x, double y, double off, double msgs_bot) {
	double cx = DW / 2, cy = msgs_bot - CHAT_DOWN_R - 14;
	return off > 1 && hypot(x - cx, y - cy) <= CHAT_DOWN_R + 14;
}
