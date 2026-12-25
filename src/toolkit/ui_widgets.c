/*
 * ui_widgets.c — standard e-ink UI widgets (headers, buttons, pager, scroller,
 * toast, confirm popup, switch pills, text tabs, segmented pills).
 */
#include <math.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>

#include "icons.h"
#include "ui_int.h"

double header_extra_w;
void (*header_extra_draw)(double x, double y, double w, double h);
void (*header_extra_tap)(void);
int (*header_extra_drag)(int what, double x, double y);
int (*ui_home)(void);
int ui_kb_up;
int (*header_extra_show)(void);
int (*header_is_close)(void);
int (*header_no_back)(void);
int (*header_genie_show)(void);
void (*header_genie_tap)(void);
void (*ui_dock_tap)(int which, int how);
double header_extra2_w;
void (*header_extra2_draw)(double x, double y, double w, double h);
void (*header_extra2_tap)(void);
int (*header_extra2_show)(void);

static double hx_x, hx_w, hxg_x, hxg_w, hx2_x, hx2_w, hr_x;

void header_extra_mark(double x, double y, double w, double h) {
	if (!ui_drawing_screen) return;
	ui_hex_owner = ui_drawing_screen, ui_hex_x = x, ui_hex_y = y, ui_hex_w = w, ui_hex_h = h;
}
Rect header_extra_rect(void) { return hx_w > 0 ? drect(hx_x, 8, hx_w, HEADER_H - 16) : (Rect){0, 0, 0, 0}; }
Rect header_extra2_rect(void) { return hx2_w > 0 ? drect(hx2_x, 8, hx2_w, HEADER_H - 16) : (Rect){0, 0, 0, 0}; }
double header_right_x(void) { return hr_x; }

void header(const char *title, const char *right_label, int right_hot) {
	HeaderBtn b = {right_label, right_hot};
	header_n(title, &b, right_label ? 1 : 0);
}

#define HB_ICON_W 64.0
static double header_btn_w(const char *l) {
	return !strcmp(l, "+") || !strcmp(l, "\xe2\x80\xa6") || !strcmp(l, "trash") || !strcmp(l, "localsend") ||
	       !strcmp(l, "sort_recent") || !strcmp(l, "sort_az") ? HB_ICON_W : text_w(SEMI, 10, l) + 44;
}
static void header_btn(const HeaderBtn *b, double x, double w) {
	double y = 16, h = HEADER_H - 32, cx = x + w / 2, cy = y + h / 2;
	int plus = !strcmp(b->label, "+"), dots = !strcmp(b->label, "\xe2\x80\xa6"), bin = !strcmp(b->label, "trash"),
	    ls = !strcmp(b->label, "localsend"), srec = !strcmp(b->label, "sort_recent"), saz = !strcmp(b->label, "sort_az");
	if (!plus && !dots && !bin && !ls && !srec && !saz) { small_button(b->hot, x, y, w, h, b->label, 0); return; }
	int g = b->hot ? BLACK : GRAY;
	round_rect(x, y, w, h, h / 2, WHITE);
	round_frame(x, y, w, h, h / 2, 3, g);
	if (plus) line(cx - 13, cy, cx + 13, cy, 4.5, g), line(cx, cy - 13, cx, cy + 13, 4.5, g);
	else if (bin) icon_trash(cx, cy + 2, 36, g);
	else if (ls) icon_localsend(cx, cy + 1, 42, g);
	else if (srec) {
		/* Crisp clock icon (Sort by Recent) */
		ring(cx, cy, 13.5, 2.8, g);
		line(cx, cy, cx, cy - 8.5, 2.8, g);
		line(cx, cy, cx + 6.5, cy + 3.5, 2.8, g);
	} else if (saz) {
		/* Crisp A-Z / descending sort bars + arrow icon */
		line(cx - 13, cy - 9, cx + 1, cy - 9, 2.8, g);
		line(cx - 13, cy, cx - 2, cy, 2.8, g);
		line(cx - 13, cy + 9, cx - 5, cy + 9, 2.8, g);
		line(cx + 8, cy - 10, cx + 8, cy + 10, 2.8, g);
		line(cx + 3, cy + 5, cx + 8, cy + 11, 2.8, g);
		line(cx + 13, cy + 5, cx + 8, cy + 11, 2.8, g);
	} else for (int i = -1; i <= 1; i++) disc(cx + i * 13, cy, 4, g);
	if (b->hot) hot(b->hot, x, y, w, h, h / 2);
}

double end_pill(int id, double x, double y, double h, const char *label) {
	double tw = text_w(BOLD, 11.5, label), w = 30 + 18 + 12 + tw + 26, cy = y + h / 2;
	round_rect(x, y, w, h, h / 2, WHITE);
	round_frame(x, y, w, h, h / 2, 3.5, BLACK);
	line(x + 40, cy - 13, x + 28, cy, 5, BLACK);
	line(x + 28, cy, x + 40, cy + 13, 5, BLACK);
	text_box(BOLD, 11.5, x + 30 + 18 + 12, y, tw + 6, h, LEFT, BLACK, label);
	hot_shape(id, x - 10, y - 10, w + 20, h + 20, x, y, w, h, h / 2);
	return w;
}

static const char *end_label;
static char end_buf[64];
void header_end(const char *label) { snprintf(end_buf, sizeof(end_buf), "%s", label ? label : "End"), end_label = end_buf; }

void header_n(const char *title, const HeaderBtn *b, int n) {
	fill_rect(0, 0, DW, HEADER_H, WHITE);
	if (ui_input_off) {
		end_label = NULL, hx_w = hxg_w = hx2_w = 0, hr_x = DW - MARGIN;
		if (title && title[0]) text_box(SEMI, 15, MARGIN, 0, DW - 2 * MARGIN, HEADER_H, LEFT, BLACK, title);
		hline(0, DW, HEADER_H - 2, 2, BLACK);
		return;
	}
	double tx = 76;
	if (end_label) {
		tx = 12 + end_pill(HOT_BACK, 12, 14, HEADER_H - 28 - 4, end_label) + 20;
		end_label = NULL;
	} else if (header_no_back && header_no_back()) {
	} else if ((hot(HOT_BACK, 12, 12, 64, HEADER_H - 24, 32), header_is_close && header_is_close())) {
		line(32, 32, 56, 56, 5, BLACK);
		line(56, 32, 32, 56, 5, BLACK);
	} else {
		line(52, 28, 34, 44, 5, BLACK);
		line(34, 44, 52, 60, 5, BLACK);
	}
	double rw = 0;
	double ew = header_extra_draw && (!header_extra_show || header_extra_show()) ? header_extra_w : 0;
	hx_w = ew;
	if (ew > 0) {
		hx_x = DW - MARGIN - ew;
		header_extra_draw(hx_x, 14, ew, HEADER_H - 28);
		double pw = ew + 16, ph = HEADER_H - 28;
		hot_shape(HOT_HEADER_EXTRA, hx_x - 6, 0, DW - hx_x + 6, HEADER_H - 2, hx_x, 14, pw, ph, ph / 2);
		rw += ew;
	}
	double gw = header_genie_tap && header_genie_show && header_genie_show() ? 58.0 : 0;
	hxg_w = gw;
	if (gw > 0) {
		hxg_x = DW - MARGIN - (rw > 0 ? rw + 12 : 0) - gw;
		double gy = 14, gh = HEADER_H - 28, gcx = hxg_x + gw / 2, gcy = gy + gh / 2;
		round_rect(hxg_x, gy, gw, gh, gh / 2, WHITE);
		round_frame(hxg_x, gy, gw, gh, gh / 2, 3, BLACK);
		/* Aladdin Genie lamp with curved handle, upturned spout, pedestal foot, and curling wisps */
		double foot[] = {gcx - 8.5, gcy + 15.5, gcx + 6.5, gcy + 15.5, gcx + 3.0, gcy + 11.5, gcx - 5.0, gcy + 11.5};
		polygon(foot, 4, BLACK);
		double lamp[] = {
			gcx - 10.5, gcy + 3.5,
			gcx - 7.5,  gcy + 11.5,
			gcx + 4.5,  gcy + 11.5,
			gcx + 12.5, gcy + 5.5,
			gcx + 18.0, gcy - 1.5,
			gcx + 15.0, gcy - 3.0,
			gcx + 8.0,  gcy + 2.5,
			gcx + 2.5,  gcy + 1.5,
			gcx - 4.5,  gcy + 1.5,
		};
		polygon(lamp, 9, BLACK);
		disc(gcx - 1.0, gcy + 1.0, 3.2, BLACK);     /* domed lid */
		disc(gcx - 1.0, gcy - 2.8, 1.5, BLACK);     /* lid finial */
		arc(gcx - 11.5, gcy + 6.0, 4.6, 2.3, 95, 290, BLACK);   /* C-handle loop */
		/* Curling smoke wisps rising gracefully from the spout tip */
		line(gcx + 16.5, gcy - 4.5, gcx + 12.5, gcy - 9.0, 2.1, BLACK);
		line(gcx + 12.5, gcy - 9.0, gcx + 15.5, gcy - 13.5, 1.9, BLACK);
		line(gcx + 15.5, gcy - 13.5, gcx + 11.5, gcy - 17.5, 1.6, BLACK);
		line(gcx + 9.5,  gcy - 7.0, gcx + 6.5,  gcy - 11.0, 1.7, DARK);
		line(gcx + 6.5,  gcy - 11.0, gcx + 9.0, gcy - 15.0, 1.5, DARK);
		disc(gcx + 17.0, gcy - 16.5, 1.3, DARK);    /* tiny magic wisp speck */
		hot_shape(HOT_HEADER_GENIE, hxg_x - 4, 4, gw + 8, HEADER_H - 8, hxg_x, gy, gw, gh, gh / 2);
		rw += (rw > 0 ? 12 : 0) + gw;
	}
	double ew2 = header_extra2_draw && (!header_extra2_show || header_extra2_show()) ? header_extra2_w : 0;
	hx2_w = ew2;
	if (ew2 > 0) {
		hx2_x = DW - MARGIN - (rw > 0 ? rw + 12 : 0) - ew2;
		header_extra2_draw(hx2_x, 8, ew2, HEADER_H - 16);
		hot(HOT_HEADER_EXTRA2, hx2_x, 8, ew2, HEADER_H - 16, 18);
		rw += (rw > 0 ? 12 : 0) + ew2;
	}
	for (int i = 0; i < n; i++) {
		if (!b[i].label) continue;
		double w = header_btn_w(b[i].label);
		if (rw > 0) rw += 12;
		rw += w;
		header_btn(&b[i], DW - MARGIN - rw, w);
	}
	hr_x = DW - MARGIN - rw;
	if (title && title[0]) text_box(SEMI, 15, tx, 0, DW - tx - MARGIN - rw - 16, HEADER_H, LEFT, BLACK, title);
	hline(0, DW, HEADER_H - 2, 2, BLACK);
}

double header_switch(const char *title, const char *right_label, int right_hot, int pill_hot) {
	header("", right_label, right_hot);
	double x = 84, y = 14, h = HEADER_H - 28, cw = 40;
	double tw = fmin(text_w(SEMI, 14, title), hr_x - 16 - x - 24 - cw);
	double w = 24 + tw + cw;
	round_rect(x, y, w, h, h / 2, WHITE);
	round_frame(x, y, w, h, h / 2, 3, BLACK);
	text_box(SEMI, 14, x + 22, y, tw + 4, h, LEFT, BLACK, title);
	double cx = x + 24 + tw + cw / 2 - 4, cy = y + h / 2 + 1;
	line(cx - 9, cy - 5, cx, cy + 5, 4, BLACK), line(cx, cy + 5, cx + 9, cy - 5, 4, BLACK);
	hot(pill_hot, x, y, w, h, h / 2);
	return x + w;
}

static void button_(int id, double x, double y, double w, double h, const char *label, int primary, double pt) {
	double r = h < 70 ? h / 2 : 18;
	if (primary) round_rect(x, y, w, h, r, BLACK);
	else {
		round_rect(x, y, w, h, r, WHITE);
		round_frame(x, y, w, h, r, 3, BLACK);
	}
	text_box(SEMI, pt, x + 8, y, w - 16, h, CENTRE, primary ? WHITE : BLACK, label);
	if (id >= 0) hot(id, x, y, w, h, r);
}
void button(int id, double x, double y, double w, double h, const char *label, int primary) {
	button_(id, x, y, w, h, label, primary, 13);
}
void small_button(int id, double x, double y, double w, double h, const char *label, int primary) {
	button_(id, x, y, w, h, label, primary, 10);
}
void footer_note(const char *s) { text_wrap(SANS, 8, MARGIN, DH - 58, DW - 2 * MARGIN, 2, 0, CENTRE, DARK, s); }
void panel(double x, double y, double w, double h) { round_frame(x, y, w, h, 18, 2, BLACK); }
void kv_row(double x, double y, double w, const char *k, const char *v) {
	double kw = text_w(SANS, 10, k) + 24;
	text_box(SANS, 10, x, y, w, 44, LEFT, DARK, k);
	text_box(SEMI, 10, x + kw, y, w - kw, 44, RIGHT, BLACK, v);
}
void progress_bar(double x, double y, double w, double h, double frac) {
	if (frac < 0) frac = 0;
	if (frac > 1) frac = 1;
	round_frame(x, y, w, h, h / 2, 2.5, BLACK);
	double iw = (w - 10) * frac;
	if (iw > 0) round_rect(x + 5, y + 5, iw < h - 10 ? h - 10 : iw, h - 10, (h - 10) / 2, BLACK);
}

int (*ui_dock_pages)(int page, int pages);
void pager(double y, int page, int npages) {
	Screen *t = top();
	if (y >= DH - 90 && ui_dock_pages && !(t && t->player)) {
		int back = ui_dock_pages(page, npages < 1 ? 1 : npages);
		if (npages > 1) {
			hot(back ? HOT_PREV : HOT_NEXT, 0, DH - 44, DW / 2, 44, 0);
			hot(back ? HOT_NEXT : HOT_PREV, DW / 2, DH - 44, DW / 2, 44, 0);
		}
		return;
	}
	if (npages < 2) return;
	double cy = y + 32, bw = 150, bh = 52;
	for (int side = 0; side < 2; side++) {
		int on = side ? page < npages - 1 : page > 0;
		double x = side ? DW - MARGIN - bw : MARGIN, cx = x + bw / 2, d = side ? 1 : -1;
		round_frame(x, cy - bh / 2, bw, bh, bh / 2, 2.5, on ? BLACK : LIGHT);
		line(cx - 6 * d, cy - 12, cx + 6 * d, cy, 4.5, on ? BLACK : LIGHT);
		line(cx + 6 * d, cy, cx - 6 * d, cy + 12, 4.5, on ? BLACK : LIGHT);
	}
	if (npages <= 12) {
		double gap = 22, x0 = DW / 2 - gap * (npages - 1) / 2;
		for (int i = 0; i < npages; i++)
			if (i == page) disc(x0 + i * gap, cy, 6, BLACK);
			else ring(x0 + i * gap, cy, 5, 1.8, GRAY);
	} else {
		char s[32];
		snprintf(s, sizeof(s), "%d / %d", page + 1, npages);
		text_box(SANS, 8.5, MARGIN + bw, y, DW - 2 * MARGIN - 2 * bw, 64, CENTRE, GRAY, s);
	}
	hot(HOT_PREV, 0, y, DW / 2, 64, 0);
	hot(HOT_NEXT, DW / 2, y, DW / 2, 64, 0);
}

int pager_event(const Ev *e, int *page, int npages, int flags) {
	int d;
	if (npages < 1) npages = 1;
	if (e->type == EV_TAP && (e->hot == HOT_PREV || e->hot == HOT_NEXT)) d = e->hot == HOT_NEXT ? 1 : -1;
	else if (flags & PG_TAPS) return 0;
	else if (e->type == EV_SWIPE) {
		if ((flags & (PG_POP | PG_POP1)) && e->dir == 'r' && (((flags & PG_POP) && *page == 0) || npages < 2)) return 1;
		d = e->dir == 'l' || e->dir == 'u' ? 1 : -1;
	} else if (e->type == EV_KEY) d = !strcmp(e->key, "pageup") ? -1 : 1;
	else return 0;
	int p = *page + d;
	if (flags & PG_WRAP) p = (p + npages) % npages;
	else p = p < 0 ? 0 : p >= npages ? npages - 1 : p;
	if (p != *page) *page = p, redraw(flags & PG_FULL ? RD_FULL : RD_FAST);
	return 1;
}

#define SCROLL_POP_MS 250
void scroller_tick(Scroller *s) {
	if (!s->scrolling || fabs(s->want - *s->off) < 0.5 || now_ms() - s->pop < SCROLL_POP_MS) return;
	*s->off = s->want, s->pop = now_ms();
	s->draw(0);
	update(drect(0, s->y, DW, s->h), WF_GL16, 0);
}
int scroller_event(Scroller *s, const Ev *e, int on) {
	switch (e->type) {
	case EV_DOWN:
		s->scrolled = 0;
		if (e->y >= s->y && on) s->scrolling = 1, s->off0 = s->want = *s->off, s->pop = 0, s->screen->tick_ms = 100;
		return 1;
	case EV_MOVE: {
		if (!s->scrolling) return 1;
		double dy = e->y - e->y0;
		if (!s->scrolled && fabs(dy) < 16) return 1;
		s->scrolled = 1;
		s->want = s->stop(s->off0 - dy, 0);
		return 1;
	}
	case EV_UP:
		if (!s->scrolling) return 1;
		s->scrolling = 0, s->screen->tick_ms = 0;
		if (s->scrolled) *s->off = s->want, redraw(RD_FAST);
		return 1;
	case EV_HOLD:
	case EV_SWIPE:
		return 1;
	case EV_KEY:
		*s->off = !strcmp(e->key, "pageup") ? s->stop(*s->off - s->h + 1, 1) : s->stop(*s->off + s->h - 1, -1);
		redraw(RD_FAST);
		return 1;
	case EV_TAP: return s->scrolled;
	default: return 0;
	}
}
void scroller_bar(const Scroller *s, double content_h, double max_off) {
	if (content_h <= s->h) return;
	double t = s->y + 8, th = s->h - 16, h = th * s->h / content_h, w = 6;
	if (h < 44) h = 44;
	round_rect(DW - w - 6, t + (th - h) * *s->off / max_off, w, h, w / 2, DARK);
}

void card_frame(double x, double y, double w, double h) {
	round_rect(x + 4, y + 6, w, h, 22, 0x44);
	round_rect(x, y, w, h, 22, WHITE);
	round_frame(x, y, w, h, 22, 3, BLACK);
}

/* ---- toast notification overlay ------------------------------------------------------------ */
#define TOAST_MS 1600.0
#define TOAST_NOTE_MS 2600.0
#define TN_PT 14.0
#define TN_SUB_PT 11.0
#define TN_SUB_LH 36.0
static char toast_msg[120], toast_sub[160];
static double toast_at;
extern Screen toast_screen;
static void toast_box(double *x, double *y, double *w, double *h) {
	if (toast_sub[0]) {
		*x = MARGIN + 40, *w = DW - 2 * MARGIN - 80;
		int n = text_lines(SANS_I, TN_SUB_PT, *w - 60, toast_sub);
		*h = 30 + 50 + 6 + (n > 3 ? 3 : n) * TN_SUB_LH + 26;
	} else {
		*x = MARGIN + 70, *w = DW - 2 * MARGIN - 140;
		*h = text_w(SEMI, 12, toast_msg) > *w - 130 ? 150 : 112;
	}
	*y = DH / 2 - 4 - *h / 2;
}
static Rect toast_area(void) {
	double x, y, w, h;
	toast_box(&x, &y, &w, &h);
	return drect(x - 10, y - 10, w + 24, h + 26);
}
static void toast_draw(void) {
	double x, y, w, h;
	toast_box(&x, &y, &w, &h);
	card_frame(x, y, w, h);
	if (toast_sub[0]) {
		text_box(BOLD, TN_PT, x + 30, y + 30, w - 60, 50, CENTRE, BLACK, toast_msg);
		text_wrap(SANS_I, TN_SUB_PT, x + 30, y + 30 + 50 + 6, w - 60, 3, TN_SUB_LH, CENTRE, DARK, toast_sub);
	} else {
		disc(x + 62, y + h / 2, 30, BLACK);
		line(x + 48, y + h / 2, x + 58, y + h / 2 + 10, 6, WHITE), line(x + 58, y + h / 2 + 10, x + 77, y + h / 2 - 11, 6, WHITE);
		const char *m = toast_msg[0] ? toast_msg : "Saved";
		if (h > 112) text_wrap(SEMI, 12, x + 110, y + h / 2 - 41, w - 130, 2, 42, LEFT, BLACK, m);
		else text_box(SEMI, 12, x + 110, y, w - 130, h, LEFT, BLACK, m);
	}
	hot(1, x, y, w, h, 18);
}
static void toast_event(const Ev *e) {
	if (e->type == EV_KEY) { Ev k = *e; pop(); ui_deliver_ev(&k); return; }
	if (e->type == EV_TAP || e->type == EV_SWIPE) pop();
}
static void toast_tick(void) {
	if (now_ms() - toast_at >= (toast_sub[0] ? TOAST_NOTE_MS : TOAST_MS) && top() == &toast_screen) pop();
}
Screen toast_screen = {.name = "toast", .draw = toast_draw, .event = toast_event, .tick = toast_tick, .overlay = 1,
		       .area = toast_area, .tick_ms = 250};
void toast_note(const char *msg, const char *sub) {
	snprintf(toast_msg, sizeof(toast_msg), "%s", msg);
	snprintf(toast_sub, sizeof(toast_sub), "%s", sub ? sub : "");
	toast_at = now_ms();
	if (top() != &toast_screen) push(&toast_screen);
	ui_overlay_fresh = 0, redraw(RD_FAST);
}
void toast(const char *msg) { toast_note(msg, NULL); }

/* ---- confirm popup (opposite vertical half from trigger tap) -------------------------------- */
#define CONFIRM_W 600.0
#define CONFIRM_H (DH < 900 ? 290.0 : 330.0)
enum { HOT_CONFIRM_NO = 9301, HOT_CONFIRM_YES = 9300 };
static struct {
	double y;
	char title[120], note[220], yes[48];
	void (*on_yes)(void *);
	void *ctx;
} cf;
static Rect confirm_area(void) {
	double x = (DW - CONFIRM_W) / 2;
	return drect(x - 10, cf.y - 10, CONFIRM_W + 24, CONFIRM_H + 26);
}
static void confirm_draw(void) {
	double x = (DW - CONFIRM_W) / 2, h = CONFIRM_H, y = cf.y > 0 ? cf.y : (DH < 900 ? 84.0 : 250.0), w = CONFIRM_W;
	if (y + h > DH - 20) y = DH - h - 20;
	const char *title = cf.title[0] ? cf.title : "Delete this bookmark?";
	const char *note = cf.title[0] ? cf.note : "Its note is removed with it.";
	const char *yes = cf.yes[0] ? cf.yes : "Delete";
	round_rect(x, y, w, h, 34, WHITE);
	round_frame(x, y, w, h, 34, 3, BLACK);
	text_box(BOLD, 14, x + 30, y + 22, w - 60, 56, CENTRE, BLACK, title);
	if (note[0]) text_wrap(SANS, 10, x + 40, y + 84, w - 80, 2, 0, CENTRE, DARK, note);
	double bw = (w - 60 - 20) / 2, bh = DH < 900 ? 78 : 88;
	button(HOT_CONFIRM_NO, x + 30, y + h - 28 - bh, bw, bh, "Cancel", 0);
	int danger = !strncasecmp(yes, "Delete", 6) || !strncasecmp(yes, "Remove", 6) || !strncasecmp(yes, "Wipe", 4) ||
		     !strncasecmp(yes, "Reset", 5) || !strncasecmp(yes, "Forget", 6) || !strncasecmp(yes, "Discard", 7) ||
		     !strncasecmp(yes, "Unsubscribe", 11);
	if (danger) draw_tint_begin(DANGER_R, DANGER_G, DANGER_B);
	button(HOT_CONFIRM_YES, x + 30 + bw + 20, y + h - 28 - bh, bw, bh, yes, 1);
	if (danger) draw_tint_end();
}
static void confirm_event(const Ev *e) {
	if (e->type != EV_TAP) return;
	double x = (DW - CONFIRM_W) / 2;
	if (e->hot != HOT_CONFIRM_YES && e->hot != HOT_CONFIRM_NO &&
	    e->x >= x && e->x <= x + CONFIRM_W && e->y >= cf.y && e->y <= cf.y + CONFIRM_H) return;
	void (*fn)(void *) = e->hot == HOT_CONFIRM_YES ? cf.on_yes : NULL;
	void *ctx = cf.ctx;
	pop();
	if (fn) fn(ctx);
}
Screen confirm_screen = {.name = "confirm", .draw = confirm_draw, .event = confirm_event,
			 .overlay = 1, .blur = 1, .area = confirm_area};
void ui_confirm(double at_y, const char *title, const char *note, const char *yes_label,
		void (*on_yes)(void *), void *ctx) {
	cf.y = at_y >= DH / 2 ? (DH < 900 ? 84.0 : 250.0) : (DH - CONFIRM_H - (DH < 900 ? 36.0 : 134.0));
	snprintf(cf.title, sizeof(cf.title), "%s", title ? title : "Delete?");
	snprintf(cf.note, sizeof(cf.note), "%s", note ? note : "");
	snprintf(cf.yes, sizeof(cf.yes), "%s", (yes_label && *yes_label) ? yes_label : "Delete");
	cf.on_yes = on_yes;
	cf.ctx = ctx;
	if (top() != &confirm_screen) push(&confirm_screen);
	else redraw_overlay();
}

void switch_pill(double x, double y, int on, int g) {
	double w = SWITCH_W, h = SWITCH_H, r = h / 2;
	if (on) round_rect(x, y, w, h, r, g);
	else round_frame(x, y, w, h, r, 3, g);
	disc(on ? x + w - r : x + r, y + r, r - 9, on ? WHITE : g);
}

double text_tabs(int hot0, const char *const *labels, int n, int sel) {
	double tx = MARGIN;
	for (int k = 0; k < n; k++) {
		double w = text_w(SEMI, 11, labels[k]);
		text_box(k == sel ? SEMI : SANS, 11, tx, HEADER_H + 6, w + 4, 44, LEFT, k == sel ? BLACK : GRAY, labels[k]);
		if (k == sel) fill_rect(tx, HEADER_H + 48, w, 4, BLACK);
		hot_plain(hot0 + k, tx - 10, HEADER_H, w + 26, 56);
		tx += w + 34;
	}
	return tx;
}

void segmented_pill(int hot0, double x, double y, double w, double h, const char **labels, const int *fonts, int n, int sel) {
	round_frame(x, y, w, h, h / 2, 2.5, BLACK);
	double sw = w / n;
	for (int i = 0; i < n; i++) {
		double sx = x + i * sw;
		if (i == sel) round_rect(sx + 4, y + 4, sw - 8, h - 8, (h - 8) / 2, BLACK);
		text_box(fonts ? fonts[i] : SANS, 10, sx, y, sw, h, CENTRE, i == sel ? WHITE : BLACK, labels[i]);
		hot_shape(hot0 + i, sx, y, sw, h, sx + 4, y + 4, sw - 8, h - 8, (h - 8) / 2);
	}
}
