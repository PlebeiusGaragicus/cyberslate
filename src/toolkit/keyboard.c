/*
 * keyboard.c — the on-screen keyboard: see keyboard.h.
 *
 * Layout (design units, 10 key pitches across): letters (QWERTY), 123
 * (digits and common punctuation) and #+= (the rest). Row 3 is shift / the
 * page key, letters or . , ? ! ', backspace; row 4 is the page key, comma,
 * space, full stop, return. A touch belongs to the nearest key of its row, so
 * the gaps between keys never swallow a keystroke.
 *
 * Fast typing on single-contact touch controllers: when the next finger lands
 * before the last one lifts, the reported contact "glides" from the first key
 * to the second in ~100 ms (3–14 px/ms). A step of more than GLIDE units
 * between two touch reports (~16 ms apart) therefore marks a new finger: the
 * key under the old one types at once, the glide's in-between points are
 * skipped, and the key where it settles (small steps for 30 ms, since X and Y
 * can arrive 0.1 ms apart) or lifts is the next keystroke. Overlapping fingers
 * also produce two artefacts: a touch's first report can be off by a key or
 * two and self-correct within ~16 ms (fast steps that early only move the key,
 * while real glides arrive ≥ 79 ms after down), and a 0–31 ms "ghost" touch
 * can appear between two fingers (real taps last ≥ 64 ms), so touches shorter
 * than GHOST_CS type nothing. Slow slides only move the highlight, as on a phone.
 *
 * Refreshes: a key press is DU (fast); a page switch GC16 (clean: DU can't
 * replace one set of labels with another without ghosts); a shift change GL16,
 * or with kb_caps_keys (the letters' keys always capital) only the shift key, DU.
 */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#include "cfg.h"
#include "keyboard.h"

#define PAD 6.0
#define PITCH ((DW - 2 * PAD) / 10)
#define GAP 7.0
#define ROW (DH < 900 ? 68.0 : 96.0)
#define KEY_H (DH < 900 ? 58.0 : 84.0)
#define TOP (DH < 900 ? 8.0 : 10.0)   /* above the first row */

enum { K_CHAR, K_SHIFT, K_BACK, K_ENTER, K_SPACE, K_P_ABC, K_P_NUM, K_P_SYM, K_MODE, K_MIC };
typedef struct { double x, y, w, h; int row, code; char text[8]; } Key;

static Key keys[40];
static int nkeys, page, shift;   /* page: 0 letters, 1 123, 2 #+=, 3 the ten-key pad; shift: 0 off, 1 once, 2 lock */
static int numpad, strip = 1;    /* (kb_layout: the pad first, its 123 back to it; the suggestion strip shown) */
#define PAD_PAGE 3
void kb_layout(int pad, int st) { numpad = !!pad, strip = !!st; }
#define GLIDE 25.0   /* design units between two touch reports: a second finger */
static int down = -1, repeating, built_for = -1, built_dh = -1, from_back;
static double last_x, last_y;
static long fast_cs, down_cs;   /* touch report times (centiseconds): last fast step, the down */
#define EARLY_CS 4   /* a fast step this soon after the down corrects the first position */
#define GHOST_CS 4   /* a touch shorter than this is a ghost between two fingers */
static double shift_tapped;
static Rect dirty;

/* ---- the user's settings (keyboard.h) ---- */
int kb_style = KB_STYLE_OUTLINED, kb_swipe_on = 1;
int kb_mode_key;   /* (keyboard.h) */
int (*kb_mic)(void);   /* (keyboard.h) */
static int built_mic = -1, kb_shown;
static int mic_key(void) { int m = kb_mic ? kb_mic() : -1; return m >= 0 || m == -2; }
static int mic_disabled(int i) { return i >= 0 && keys[i].code == K_MIC && kb_mic && kb_mic() == -2; }
static void conf_path(char *o, size_t n) { snprintf(o, n, "%s/config/keyboard.conf", cs_home ? cs_home : "."); }
void kb_settings_load(void) {
	char p[600], v[32];
	conf_path(p, sizeof(p));
	kb_style = KB_STYLE_OUTLINED, kb_swipe_on = !kb_mode_key;   /* (one choice: outlined is tap typing) */
	built_for = -1;
	if (!exists(p)) return;
	if (cfg_get(p, "style", v, sizeof(v)) && !strcmp(v, "large")) kb_style = KB_STYLE_LARGE;
	if (cfg_get(p, "swipe", v, sizeof(v)) && !strcmp(v, "off")) kb_swipe_on = 0;
	if (kb_mode_key) kb_swipe_on = kb_style == KB_STYLE_LARGE;   /* (one choice: the bare letters are the swipe keyboard) */
	built_for = -1;
}
int kb_settings_save(void) {
	char p[600], b[80];
	snprintf(p, sizeof(p), "%s/config", cs_home ? cs_home : ".");
	mkdir(p, 0755);
	conf_path(p, sizeof(p));
	snprintf(b, sizeof(b), "style=%s\nswipe=%s\n", kb_style == KB_STYLE_LARGE ? "large" : "outlined", kb_swipe_on ? "on" : "off");
	return write_file(p, b) ? -1 : 0;
}

void kb_set_swipe_mode(int on) {   /* (keyboard.h) */
	kb_style = on ? KB_STYLE_LARGE : KB_STYLE_OUTLINED, kb_swipe_on = !!on;
	if (kb_settings_save()) logm("keyboard: can't save config/keyboard.conf");
	built_for = -1;
	logm("keyboard: %s", on ? "swipe typing (bare letters)" : "tap typing (outlined keys)");
}
static void add(int row, double at, double units, int code, const char *t) {
	Key *k = &keys[nkeys++];
	k->x = PAD + at * PITCH + GAP / 2, k->w = units * PITCH - GAP;
	k->y = KB_Y + TOP + row * ROW, k->h = KEY_H;
	k->row = row, k->code = code;
	snprintf(k->text, sizeof(k->text), "%s", t ? t : "");
}
static void add_row(int row, double at, double units, const char *const *t, int n) {
	for (int i = 0; i < n; i++) add(row, at + i * units, units, K_CHAR, t[i]);
}
static void build(void) {
	if (built_for == page && built_mic == mic_key() && built_dh == (int)DH) return;
	built_for = page, built_mic = mic_key(), built_dh = (int)DH, nkeys = 0;
	static const char *const r0[] = {"q", "w", "e", "r", "t", "y", "u", "i", "o", "p"};
	static const char *const r1[] = {"a", "s", "d", "f", "g", "h", "j", "k", "l"};
	static const char *const r2[] = {"z", "x", "c", "v", "b", "n", "m"};
	static const char *const n0[] = {"1", "2", "3", "4", "5", "6", "7", "8", "9", "0"};
	static const char *const n1[] = {"-", "/", ":", ";", "(", ")", "$", "&", "@", "\""};
	static const char *const s0[] = {"[", "]", "{", "}", "#", "%", "^", "*", "+", "="};
	static const char *const s1[] = {"_", "\\", "|", "~", "<", ">", "€", "£", "¥", "•"};
	static const char *const p2[] = {".", ",", "?", "!", "'"};
	if (page == PAD_PAGE) {   /* a ten-key pad: digits three across (two pitches each), a column of signs, one of actions */
		static const char *const d[3][3] = {{"7", "8", "9"}, {"4", "5", "6"}, {"1", "2", "3"}};
		for (int r = 0; r < 3; r++)
			for (int c = 0; c < 3; c++) add(r, 2 * c, 2, K_CHAR, d[r][c]);
		add(0, 6, 2, K_CHAR, "-"), add(0, 8, 2, K_BACK, NULL);
		add(1, 6, 2, K_CHAR, "/"), add(1, 8, 2, K_CHAR, ",");
		add(2, 6, 2, built_mic ? K_MIC : K_SPACE, NULL), add(2, 8, 2, K_P_ABC, NULL);
		add(3, 0, 4, K_CHAR, "0"), add(3, 4, 2, K_CHAR, "."), add(3, 6, 4, K_ENTER, NULL);
		return;
	}
	if (page == 0) {
		add_row(0, 0, 1, r0, 10);
		add_row(1, 0.5, 1, r1, 9);
		add(2, 0, 1.5, K_SHIFT, NULL);
		add_row(2, 1.5, 1, r2, 7);
	} else {
		add_row(0, 0, 1, page == 1 ? n0 : s0, 10);
		add_row(1, 0, 1, page == 1 ? n1 : s1, 10);
		add(2, 0, 1.5, page == 1 ? K_P_SYM : K_P_NUM, NULL);
		add_row(2, 1.5, 1.4, p2, 5);
	}
	add(2, 8.5, 1.5, K_BACK, NULL);
	add(3, 0, 1.5, page == 0 ? K_P_NUM : K_P_ABC, NULL);
	if (kb_mode_key && built_mic) {   /* (… and the microphone, from the space bar too) */
		add(3, 1.5, 1, K_MODE, NULL);
		add(3, 2.5, 1, K_MIC, NULL);
		add(3, 3.5, 1, K_CHAR, ",");
		add(3, 4.5, 3, K_SPACE, NULL);
	} else if (kb_mode_key) {   /* (the tap | swipe key, from the space bar's left end) */
		add(3, 1.5, 1, K_MODE, NULL);
		add(3, 2.5, 1, K_CHAR, ",");
		add(3, 3.5, 4, K_SPACE, NULL);
	} else {
		add(3, 1.5, 1, K_CHAR, ",");
		add(3, 2.5, 5, K_SPACE, NULL);
	}
	add(3, 7.5, 1, K_CHAR, ".");
	add(3, 8.5, 1.5, K_ENTER, NULL);
}

int kb_caps_keys;   /* (keyboard.h) */
static void label_of(const Key *k, char *o, size_t n) {   /* what the key types now */
	snprintf(o, n, "%s", k->text);
	if (k->code == K_CHAR && page == 0 && shift && o[0] >= 'a' && o[0] <= 'z' && !o[1]) o[0] -= 32;
}
static void face_of(const Key *k, char *o, size_t n) {   /* what is drawn on it */
	label_of(k, o, n);
	if (page == PAD_PAGE && !strcmp(o, "-")) snprintf(o, n, "\xe2\x88\x92");   /* (types -, shows a true minus) */
	if (kb_caps_keys && k->code == K_CHAR && page == 0 && o[0] >= 'a' && o[0] <= 'z' && !o[1]) o[0] -= 32;
}

static const char *kname(int i) {   /* (the touch recorder) */
	static const char *const N[] = {"", "shift", "back", "enter", "space", "ABC", "123", "#+=", "mode", "mic"};
	if (i < 0 || i >= nkeys) return "-";
	return keys[i].code == K_CHAR ? keys[i].text : N[keys[i].code];
}

/* ---- drawing ---------------------------------------------------------------------------------- */
static void icon_shift(double cx, double cy, int filled, int g) {
	double p[] = {cx, cy - 20, cx - 20, cy + 2, cx - 9, cy + 2, cx - 9, cy + 16, cx + 9, cy + 16, cx + 9, cy + 2, cx + 20, cy + 2};
	if (filled) { polygon(p, 7, g); return; }
	for (int i = 0; i < 7; i++) line(p[2 * i], p[2 * i + 1], p[(2 * i + 2) % 14], p[(2 * i + 3) % 14], 3, g);
}
static void icon_back(double cx, double cy, int g) {
	double p[] = {cx - 24, cy, cx - 11, cy - 15, cx + 22, cy - 15, cx + 22, cy + 15, cx - 11, cy + 15};
	for (int i = 0; i < 5; i++) line(p[2 * i], p[2 * i + 1], p[(2 * i + 2) % 10], p[(2 * i + 3) % 10], 3, g);
	line(cx - 2, cy - 7, cx + 12, cy + 7, 3, g);
	line(cx + 12, cy - 7, cx - 2, cy + 7, 3, g);
}
static void icon_kb_hide(double cx, double cy, int g) {   /* a small keyboard, a ▾ under it: put the keyboard away */
	round_frame(cx - 22, cy - 19, 44, 26, 5, 2.5, g);
	for (int r = 0; r < 2; r++)
		for (int c = 0; c < 4; c++) fill_rect(cx - 16 + c * 9, cy - 14 + r * 8, 5, 4, g);
	line(cx - 8, cy + 11, cx, cy + 18, 3, g), line(cx, cy + 18, cx + 8, cy + 11, 3, g);
}
static int back_hides, hide_down;   /* (kb_set_back_hides; the finger went down on it so) */
static void icon_enter(double cx, double cy, int g) {
	line(cx + 18, cy - 14, cx + 18, cy + 6, 3.5, g);
	line(cx + 18, cy + 6, cx - 16, cy + 6, 3.5, g);
	line(cx - 16, cy + 6, cx - 6, cy - 4, 3.5, g);
	line(cx - 16, cy + 6, cx - 6, cy + 16, 3.5, g);
}
/* the tap | swipe key: a finger's path across the keys and where it stops */
static void icon_swipe(double cx, double cy, int g) {
	double px = cx - 20, py = cy + 4;
	for (int i = 1; i <= 16; i++) {
		double x = cx - 20 + 2.25 * i, y = cy + 4 - 11 * sin(i * M_PI / 6.4) * (1 - i / 40.0);
		line(px, py, x, y, 3.5, g);
		px = x, py = y;
	}
	disc(px + 2, py, 6, g);
}
static void icon_mic(double cx, double cy, int g, int bg) {
	round_rect(cx - 9, cy - 24, 18, 32, 9, g);               /* the capsule */
	Rect old = current_clip();
	set_clip(drect(cx - 20, cy - 2, 40, 22));
	disc(cx, cy - 2, 17, g), disc(cx, cy - 2, 13.5, bg);       /* its cradle: the lower half of a ring */
	set_clip(old);
	round_rect(cx - 9, cy - 24, 18, 32, 9, g);
	line(cx, cy + 15, cx, cy + 24, 3.5, g);
	hline(cx - 10, cx + 10, cy + 24, 3.5, g);
}
static void draw_key(int i, int pressed) {
	const Key *k = &keys[i];
	if (k->code == K_MODE && kb_swipe_on) pressed = !pressed;   /* (swipe typing on: the key black, as shift's arrow fills) */
	int mic = k->code == K_MIC && kb_mic ? kb_mic() : 0;
	if (mic == -2) pressed = 0;   /* (offline: disabled, never inverts) */
	if (mic == 1) pressed = !pressed;   /* (listening: the key black) */
	int bg = pressed ? BLACK : WHITE, fg = pressed ? WHITE : mic == -2 ? GRAY : BLACK;
	fill_rect(k->x - GAP / 2, k->y - GAP / 2, k->w + GAP, k->h + GAP, WHITE);
	int large = kb_style == KB_STYLE_LARGE;   /* (the letters bare and bigger; the other keys keep their outline) */
	round_rect(k->x, k->y, k->w, k->h, 12, bg);
	if (!pressed && !(large && k->code == K_CHAR))
		round_frame(k->x, k->y, k->w, k->h, 12, 2, mic == -2 ? LIGHT : k->code == K_CHAR ? GRAY : BLACK);
	double cx = k->x + k->w / 2, cy = k->y + k->h / 2;
	char l[16];
	switch (k->code) {
	case K_CHAR:
		face_of(k, l, sizeof(l));
		if (page == PAD_PAGE) text_box(SEMI, 18, k->x, k->y - 3, k->w, k->h, CENTRE, fg, l);
		else text_box(large ? SEMI : SANS, large ? 20 : 14, k->x, k->y - (large ? 4 : 2), k->w, k->h, CENTRE, fg, l);
		break;
	case K_SHIFT:
		icon_shift(cx, cy, shift != 0, fg);
		if (shift == 2) line(cx - 12, cy + 25, cx + 12, cy + 25, 3.5, fg);
		break;
	case K_BACK: if (back_hides) icon_kb_hide(cx, cy, fg); else icon_back(cx, cy, fg); break;
	case K_ENTER: icon_enter(cx, cy, fg); break;
	case K_SPACE: text_box(SEMI, 10, k->x, k->y, k->w, k->h, CENTRE, fg, "space"); break;
	case K_P_ABC: text_box(SEMI, 11, k->x, k->y, k->w, k->h, CENTRE, fg, "ABC"); break;
	case K_P_NUM: text_box(SEMI, 11, k->x, k->y, k->w, k->h, CENTRE, fg, "123"); break;
	case K_P_SYM: text_box(SEMI, 11, k->x, k->y, k->w, k->h, CENTRE, fg, "#+="); break;
	case K_MODE: icon_swipe(cx, cy, fg); break;
	case K_MIC:
		if (mic == 2) text_box(SEMI, 14, k->x, k->y - 8, k->w, k->h, CENTRE, GRAY, "\xe2\x80\xa6");   /* (the words on their way) */
		else {
			icon_mic(cx, cy - 2, fg, bg);
			if (mic == -2) line(cx - 15, cy - 18, cx + 15, cy + 18, 2.8, GRAY);
		}
		break;
	}
}
static void show_all(int wf);
void kb_mic_show(void) {   /* (keyboard.h) the microphone key as it is now, if a keyboard with one is up */
	if (!kb_shown || !ui_kb_up) return;
	if (built_mic != mic_key()) {   /* mic key appeared or vanished (e.g. headset plugged/unplugged): redraw the
		keyboard immediately unless a card covers it (closing the card redraws everything) */
		if (top() == top_base()) show_all(WF_GL16);
		return;
	}
	for (int i = 0; i < nkeys; i++)
		if (keys[i].code == K_MIC) {
			draw_key(i, 0);
			update(drect(keys[i].x - GAP / 2, keys[i].y - GAP / 2, keys[i].w + GAP, keys[i].h + GAP), WF_GL16, 0);
		}
}
/* ---- the suggestion strip ---- */
static char sug[3][48];
static int sug_bold = -1, sug_down = -1;
#define SLOT_W (DW / 3)
static void draw_slot(int i, int pressed) {
	double x = i * SLOT_W;
	fill_rect(x, KB_TOP, SLOT_W, KB_STRIP_H, pressed ? BLACK : WHITE);
	if (i && !pressed) fill_rect(x - 0.75, KB_TOP + 14, 1.5, KB_STRIP_H - 28, LIGHT);
	if (sug[i][0])
		text_box(i == sug_bold ? SEMI : SANS, 11, x + 8, KB_TOP, SLOT_W - 16, KB_STRIP_H, CENTRE, pressed ? WHITE : BLACK, sug[i]);
}
static void draw_strip(void) {
	fill_rect(0, KB_TOP, DW, KB_STRIP_H, WHITE);
	hline(0, DW, KB_TOP, 1.5, LIGHT);
	for (int i = 0; i < 3; i++) draw_slot(i, i == sug_down);
}
void kb_suggest(const char *const s[3], int bold, int refresh) {
	int same = bold == sug_bold;
	for (int i = 0; i < 3; i++) {
		const char *t = s && s[i] ? s[i] : "";
		if (strcmp(sug[i], t)) same = 0;
		snprintf(sug[i], sizeof(sug[i]), "%s", t);
	}
	sug_bold = bold;
	if (same || !refresh || !strip) return;
	draw_strip();
	Rect r = drect(0, KB_TOP, DW, KB_STRIP_H);
	update(r, WF_DU, 0);
	dirty = rect_union(dirty, r);
}

void kb_draw(void) {
	kb_shown = 1, ui_kb_up = 1;   /* (ui_kb_up: no swipe up to Home while it's up, ui.c) */
	build();
	if (strip) draw_strip();
	fill_rect(0, KB_Y, DW, KB_H, WHITE);
	hline(0, DW, KB_Y, 2, BLACK);
	for (int i = 0; i < nkeys; i++) draw_key(i, i == down);
}
void kb_seen(FILE *f) {
	if (!f || !kb_shown || !ui_kb_up) return;
	for (int i = 0; i < nkeys; i++) {
		const Key *k = &keys[i];
		int id = 9700 + i;
		switch (k->code) {
		case K_SHIFT: id = 9701; break;
		case K_BACK:  id = 9702; break;
		case K_ENTER: id = 9703; break;
		case K_SPACE: id = 9704; break;
		case K_P_ABC: id = 9705; break;
		case K_P_NUM: id = 9706; break;
		case K_P_SYM: id = 9707; break;
		case K_MODE:  id = 9708; break;
		case K_MIC:   id = 9709; break;
		default:      id = 9710 + i; break;
		}
		fprintf(f, "hot\t%d\t%.1f\t%.1f\t%.1f\t%.1f\tkeyboard\n", id, k->x, k->y, k->w, k->h);
	}
}
int kb_letter_xy(char c, double *x, double *y) {
	static const char *const rows[] = {"qwertyuiop", "asdfghjkl", "zxcvbnm"};
	static const double off[] = {0, 0.5, 1.5};
	for (int r = 0; r < 3; r++) {
		const char *p = strchr(rows[r], c);
		if (!p || !c) continue;
		*x = PAD + (off[r] + (p - rows[r]) + 0.5) * PITCH;
		*y = KB_Y + TOP + r * ROW + KEY_H / 2;
		return 1;
	}
	return 0;
}
static void show_key(int i, int pressed) {
	if (i < 0 || mic_disabled(i)) return;
	draw_key(i, pressed);
	Rect r = drect(keys[i].x - GAP / 2, keys[i].y - GAP / 2, keys[i].w + GAP, keys[i].h + GAP);
	update(r, WF_DU, 0);
	dirty = rect_union(dirty, r);
}
void kb_set_back_hides(int on) {   /* (keyboard.h) */
	if (!!on == back_hides) return;
	back_hides = !!on;
	if (!kb_shown || !ui_kb_up) return;   /* (drawn now only while it is on the screen) */
	for (int i = 0; i < nkeys; i++)
		if (keys[i].code == K_BACK) show_key(i, 0);
}
/* update shift indicator: returns 1 if the whole keyboard was redrawn (letter faces changed), 0 if only the shift
 * key (with kb_caps_keys the letter faces stay uppercase, avoiding two ~360 ms full-keyboard GL16s per sentence) */
static int show_shift(void) {
	if (!kb_caps_keys || page != 0) { show_all(WF_GL16); return 1; }
	for (int i = 0; i < nkeys; i++)
		if (keys[i].code == K_SHIFT) show_key(i, 0);
	return 0;
}
static void show_all(int wf) {   /* a new page (GC16) or shift state (GL16) */
	kb_draw();
	Rect r = drect(0, KB_Y, DW, KB_H);
	update(r, wf, 0);
	if (wf == WF_DU) dirty = rect_union(dirty, r);
}

/* ---- touch -------------------------------------------------------------------------------------- */
static int key_at(double x, double y) {
	if (y < KB_Y) return -1;
	int row = (int)((y - KB_Y - TOP + GAP / 2) / ROW);
	if (row < 0) row = 0;
	if (row > 3) row = 3;
	int best = -1;
	double bd = 1e9;
	for (int i = 0; i < nkeys; i++) {
		if (keys[i].row != row) continue;
		double d = fabs(x - (keys[i].x + keys[i].w / 2)) - keys[i].w / 2;   /* <= 0 inside */
		if (d < bd) bd = d, best = i;
	}
	return best;
}

/* Taps: the key under the finger, corrected by the learned tap offset (kb_offset). Swipe paths stay as touched. */
static double kofx, kofy;
void kb_offset(double dx, double dy) { kofx = dx, kofy = dy; }
static int tap_key(double x, double y) {   /* (letters only: space, backspace, shift and the other pages as touched) */
	int raw = key_at(x, y), k = key_at(x - kofx, y - kofy);
	int letter = page == 0 && raw >= 0 && k >= 0 && keys[raw].code == K_CHAR && keys[k].code == K_CHAR && keys[raw].row < 3 && keys[k].row < 3;
	return letter ? k : raw;
}
/* Hysteresis past a key's edge before a resting finger moves the highlight to a neighbour: fingers roll slightly
 * on lift-off, whereas an intentional slide goes much further. Ignored during the first EARLY_CS so an inaccurate
 * initial contact report can settle onto the right key. */
#define STICK 12.0
static double outside(int i, double x, double y) {   /* how far (x, y) is outside key i (<= 0: inside) */
	double dx = fabs(x - (keys[i].x + keys[i].w / 2)) - keys[i].w / 2, dy = fabs(y - (keys[i].y + keys[i].h / 2)) - keys[i].h / 2;
	return dx > dy ? dx : dy;
}

/* the key's action; 1 if the whole keyboard was redrawn */
static int type(int i, KbOut *o) {
	const Key *k = &keys[i];
	switch (k->code) {
	case K_CHAR:
		o->action = KB_TEXT;
		label_of(k, o->text, sizeof(o->text));
		if (shift == 1 && page == 0) { shift = 0; return show_shift(); }
		break;
	case K_SPACE: o->action = KB_TEXT, snprintf(o->text, sizeof(o->text), " "); break;
	case K_ENTER: o->action = KB_ENTER; break;
	case K_SHIFT:
		if (shift == 2) shift = 0;
		else if (shift == 1 && now_ms() - shift_tapped < 450) shift = 2;
		else shift = !shift;
		shift_tapped = now_ms();
		show_shift();
		return 1;
	case K_P_ABC: page = 0; show_all(WF_GC16); return 1;
	case K_P_NUM: page = numpad ? PAD_PAGE : 1; show_all(WF_GC16); return 1;
	case K_P_SYM: page = 2; show_all(WF_GC16); return 1;
	case K_MODE:   /* toggle outlined hunt-and-peck keys vs bare-letter swipe typing */
		kb_set_swipe_mode(!kb_swipe_on);
		show_all(WF_GC16);
		return 1;
	case K_MIC: if (!mic_disabled(i)) o->action = KB_MIC; break;
	case K_BACK: o->action = KB_BACKSPACE; break;   /* (only when a glide lands on it) */
	}
	return 0;
}
/* ---- output: a touch can make more than one keystroke (a glide still moving when it lifts) ---- */
static KbOut queue[4];
static int qn, qi;
static void emit(const KbOut *o) {
	if (tlog_on && o->action != KB_NONE)
		tlog("kb out %s %s", o->action == KB_TEXT ? "text" : o->action == KB_SWIPE ? "swipe" : o->action == KB_BACKSPACE ? "back"
		     : o->action == KB_ENTER ? "enter" : o->action == KB_CURSOR ? "cursor" : "other", o->action == KB_TEXT ? o->text : "");
	if (o->action != KB_NONE && qn < 4) queue[qn++] = *o;
}
/* the key under the finger (at x, y) is done: un-press it and type it */
static void finish(int k, double x, double y) {
	if (k == down) down = -1;
	if (k < 0) return;
	KbOut o = {.action = KB_NONE, .pick = -1, .x = x, .y = y};
	if (!type(k, &o)) show_key(k, 0);
	emit(&o);
}
static void unpress(void) {
	show_key(down, 0);
	down = -1;
}
/* A glide that settles holds its old letter rather than typing it immediately: the same touch can still become
 * a swipe (whose path already starts on that key) if it accelerated past GLIDE or hit a brief gap in X touch
 * reports and then turned a corner before SWIPE_CS_JUMP. The held letter types when the touch lifts (before the
 * lift key) or the next touch lands, and is dropped if the touch turns into a swipe. Only letters wait; shift
 * and page keys type immediately because they change the layout for the next key. */
static int pend = -1;
static double pend_x, pend_y;
static void pend_flush(void) {
	if (pend < 0) return;
	int k = pend;
	pend = -1;
	KbOut o = {.action = KB_NONE, .pick = -1, .x = pend_x, .y = pend_y};
	type(k, &o);
	emit(&o);
}
static void glide_done(int k, double x, double y) {   /* the old key of a glide that settled */
	pend_flush();
	if (k < 0 || keys[k].code != K_CHAR || !kb_swipe_on) { finish(k, x, y); return; }   /* (no swipes: no need to wait) */
	if (k == down) down = -1;
	show_key(k, 0);
	pend = k, pend_x = x, pend_y = y;
}

/* ---- swipes: the path, drawn as a trail (A2, the fastest), decoded by the screen ---- */
#define FAST 12.0         /* design units between two touch reports: moving */
#define SWIPE_CS 12       /* a gentle start still moving this long (centiseconds): a swipe */
#define SWIPE_LEN (0.8 * PITCH)   /* or a gentle start that covers this much ("see": s→e) */
#define SWIPE_SLOW (2.5 * PITCH)  /* or a path this long without any jump */
#define SWIPE_CS_JUMP 16  /* a two-finger jump settles within ~111 ms; sustained fast motion past this is a swipe */
#define TRAIL 7.0
static double path_x[1024], path_y[1024], path_t[1024];
static int npath, swiping, moving, jumped, nfast;
int kb_jump_steps;
int kb_trail_pace;
double kb_swipe_dist;
static double land_x, land_y;   /* where the touch landed (an early fix moves it): kb_swipe_dist is from here */
static int trail_sent, trail_held;   /* (this swipe's, for the recorder) */
#define CURSOR_STEP 16.0   /* design units of slide along the space bar per character */
#define SLIDE_START 30.0   /* a slide starts moving the cursor after this much (fast-typing wobble is less) */
static int from_space, space_moved;
static double space_x;
static long mot_cs;
static double first_step, seg_len, path_len, gx, gy;
static int glide_key;
static Rect trail;
static int path_key(void) { return npath ? key_at(path_x[0], path_y[0]) : -1; }
static void trail_seg(int i) {   /* from point i-1 to i */
	if (i < 1) return;
	set_clip(drect(0, KB_Y + 2, DW, KB_H - 2));
	line(path_x[i - 1], path_y[i - 1], path_x[i], path_y[i], TRAIL, BLACK);
	clear_clip();
	double x0 = fmin(path_x[i - 1], path_x[i]), y0 = fmin(path_y[i - 1], path_y[i]);
	trail = rect_union(trail, drect(x0 - TRAIL, y0 - TRAIL, fabs(path_x[i] - path_x[i - 1]) + 2 * TRAIL,
					fabs(path_y[i] - path_y[i - 1]) + 2 * TRAIL));
}
static void start_swipe(const char *why) {
	if (tlog_on) tlog("kb swipe start (%s) from %s, %d points, %.0f units, first step %.0f", why, kname(path_key()), npath, path_len, first_step);
	if (pend >= 0 && tlog_on) tlog("kb the held %s goes: the swipe's path starts on it", kname(pend));
	pend = -1;
	swiping = 1, moving = 0;
	unpress();
	trail_sent = trail_held = 0;
	for (int i = 1; i < npath; i++) trail_seg(i);
}
/* The trail goes out as the touches come, never waiting. With kb_trail_pace (Kindle Basic 2024) the part of it
 * that lands on an update still inking (the last segment's joint, the start key's press) waits for that update
 * and goes when it finishes (ui.c update_free): its panel flashes keys black when updates land on inking ones. */
void kb_flush(void) {
	if (rect_empty(trail)) return;
	if (kb_trail_pace) trail_held += update_free(trail, WF_A2);
	else update(trail, WF_A2, 0);
	trail_sent++;
	trail = (Rect){0, 0, 0, 0};
}
static void end_swipe(void) {
	swiping = 0;
	if (tlog_on) tlog("kb trail: %d flushes, %d with a part that waited for an inking update%s", trail_sent, trail_held, kb_trail_pace ? "" : " (not paced)");
	KbOut o = {.action = KB_SWIPE, .pick = -1, .px = path_x, .py = path_y, .pt = path_t, .npath = npath, .shift = shift};
	if (shift == 1) shift = 0;
	kb_draw();   /* the trail goes */
	/* refresh the keys only: the trail never reaches the strip, and the strip's DU update for the swiped word's
	 * alternatives follows immediately and would otherwise collide with this GC16 */
	update(drect(0, KB_Y, DW, KB_H), WF_GC16, 0);
	trail = (Rect){0, 0, 0, 0};
	emit(&o);
}

static int touch(const Ev *e) {
	switch (e->type) {
	case EV_DOWN:
		pend_flush();   /* (a down without an up: the held letter isn't lost, even if this down is elsewhere) */
		if (e->y < KB_Y) return qn > 0;
		if (down >= 0) show_key(down, 0);   /* (a down without an up: never leave a key looking pressed) */
		down = tap_key(e->x, e->y);
		repeating = swiping = moving = jumped = 0;
		last_x = e->x, last_y = e->y, down_cs = e->cs, land_x = e->x, land_y = e->y;
		npath = 0, path_len = 0;
		path_x[npath] = e->x, path_y[npath] = e->y, path_t[npath++] = (double)e->cs;
		show_key(down, 1);
		from_back = down >= 0 && keys[down].code == K_BACK && !back_hides;
		hide_down = down >= 0 && keys[down].code == K_BACK && back_hides;   /* (nothing to delete: the keyboard goes at the
			lift, so the rest of the touch lands on nothing under it) */
		from_space = down >= 0 && keys[down].code == K_SPACE, space_moved = 0, space_x = e->x;
		if (from_back) {   /* at once, like a phone */
			KbOut o = {.action = KB_BACKSPACE, .pick = -1};
			emit(&o);
		}
		return 1;
	case EV_MOVE: {
		if (hide_down) return 1;   /* (the hide key: nothing to glide or swipe from) */
		if (down < 0 && !moving && !swiping) return 0;
		double y = e->y < KB_Y ? KB_Y : e->y, px = last_x, py = last_y;
		double step = fabs(e->x - last_x) + fabs(y - last_y);
		last_x = e->x, last_y = y, path_len += step;
		if (npath < 1024) path_x[npath] = e->x, path_y[npath] = y, path_t[npath] = (double)e->cs, npath++;
		if (swiping) { trail_seg(npath - 1); return 1; }
		if (repeating) return 1;
		if (from_space && !space_moved && (fabs(e->x - px) + fabs(y - py) > GLIDE || fabs(y - path_y[0]) > ROW / 2))
			from_space = 0;   /* a jump (the next finger landing) or off the bar: not a slide; the glide rules decide */
		if (from_space && !space_moved) {
			if (fabs(e->x - space_x) < SLIDE_START) return 1;   /* not sliding yet */
			space_x += (e->x > space_x ? 1 : -1) * (SLIDE_START - CURSOR_STEP);   /* the first step comes at SLIDE_START */
		}
		if (from_space) {   /* sliding along the space bar: the cursor moves */
			int steps = 0;   /* (one output for them all: the queue holds 4, and a fast slide's steps past that were lost) */
			while (fabs(e->x - space_x) >= CURSOR_STEP) {
				int d = e->x > space_x ? 1 : -1;
				steps += d, space_x += d * CURSOR_STEP, space_moved = 1;
			}
			if (steps) {
				KbOut o = {.action = KB_CURSOR, .pick = steps};
				emit(&o);
			}
			return 1;
		}
		int k = tap_key(e->x, y);
		if (step > GLIDE && !moving && e->cs - down_cs <= EARLY_CS) {   /* the first report was off: just move */
			if (tlog_on) tlog("kb early fix %s → %s (step %.0f, %ld cs after the down)", kname(down), kname(k), step, e->cs - down_cs);
			if (k != down) show_key(down, 0), down = k, show_key(down, 1);
			land_x = e->x, land_y = y;
			return 1;
		}
		int letters = page == 0 && !from_back && kb_swipe_on;   /* (swipes start only here: off, a glide is two keys) */
		if (letters && !jumped && kb_swipe_dist > 0 && npath > 1 && k >= 0 && keys[k].code == K_CHAR &&
		    k != tap_key(land_x, land_y) && hypot(e->x - land_x, y - land_y) > kb_swipe_dist) {
			start_swipe("left its key");   /* (at any speed: a slow, deliberate "as") */
			return 1;
		}
		if (step > FAST) {
			if (!moving) {
				moving = 1, mot_cs = e->cs, first_step = step, seg_len = 0, glide_key = down, gx = px, gy = py, nfast = 0;
				if (tlog_on) tlog("kb motion from %s, first step %.0f (%s), %ld cs after the down", kname(down), step, step > GLIDE ? "jump" : "gentle", e->cs - down_cs);
			}
			if (first_step > GLIDE) jumped = 1;
			seg_len += step, fast_cs = e->cs, nfast++;
			int gentle = first_step <= GLIDE, kept_on = kb_jump_steps > 0 && nfast >= kb_jump_steps;
			if (letters && (gentle ? e->cs - mot_cs >= SWIPE_CS || seg_len > SWIPE_LEN : e->cs - mot_cs >= SWIPE_CS_JUMP || kept_on))
				start_swipe(!gentle ? (kept_on ? "jump, kept moving" : "jump, 16 cs") : seg_len > SWIPE_LEN ? "gentle, length" : "gentle, 12 cs");
			return 1;   /* (while moving the highlight stays put) */
		}
		if (letters && !jumped && path_len > SWIPE_SLOW) { start_swipe("slow, length"); return 1; }
		if (moving && e->cs - fast_cs < 3) return 1;   /* not settled yet */
		if (moving) {   /* settled */
			moving = 0;
			if (tlog_on) tlog("kb settled on %s after %ld cs (%.0f units; first step %.0f)%s", kname(k), e->cs - mot_cs, seg_len, first_step,
					  first_step > GLIDE ? ": a glide, the old key waits" : "");
			if (first_step > GLIDE) {   /* another finger landed: the old key is a keystroke of its own */
				if (from_back) show_key(glide_key, 0), down = -1;   /* (deleted on the down) */
				else glide_done(glide_key, gx, gy);
				from_back = 0;
				down = k;
				show_key(down, 1);
				return 1;
			}
		}
		if (k != down && !from_back && (down < 0 || e->cs - down_cs <= EARLY_CS || outside(down, e->x - kofx, y - kofy) > STICK))
			show_key(down, 0), down = k, show_key(down, 1);   /* a slow slide */
		return 1;
	}
	case EV_HOLD:
		if (down < 0 || swiping || moving) return down >= 0 || swiping;
		if (from_back) repeating = 1;
		return 1;
	case EV_UP: {
		double y = e->y < KB_Y ? KB_Y : e->y;
		if (hide_down) {
			hide_down = 0;
			show_key(down, 0);
			if (tap_key(e->x, y) == down) { KbOut o = {.action = KB_HIDE, .pick = -1}; emit(&o); }
			down = -1, moving = swiping = 0;
			return 1;
		}
		if (swiping) { end_swipe(); return 1; }
		pend_flush();   /* a glide's old letter, held in case of a swipe, types first */
		if (moving && first_step > GLIDE) {   /* lifted mid-glide: the old key, and the one it was heading for */
			if (tlog_on) tlog("kb lifted mid-glide %s → %s", kname(glide_key), kname(tap_key(e->x, y)));
			moving = 0;
			if (from_back) show_key(glide_key, 0), down = -1;
			else finish(glide_key, gx, gy);
			from_back = 0;
			down = tap_key(e->x, y);
			finish(down, e->x, y);
			return 1;
		}
		moving = 0;
		if (down < 0) return 0;
		if (from_space && space_moved) { unpress(), from_space = 0; return 1; }   /* a slide: no space */
		from_space = 0;
		if (e->cs - down_cs < GHOST_CS) {   /* a ghost */
			if (tlog_on) tlog("kb ghost %s (%ld cs)", kname(down), e->cs - down_cs);
			unpress(), from_back = 0;
			return 1;
		}
		if (from_back) unpress();   /* (deleted on the down) */
		else finish(down, e->x, y);
		repeating = from_back = 0;
		return 1;
	}
	case EV_TAP:
	case EV_SWIPE: return e->y0 >= (strip ? KB_TOP : KB_Y);   /* (already handled as down/up) */
	}
	return 0;
}

int kb_event(const Ev *e, KbOut *o) {
	o->action = KB_NONE, o->text[0] = 0, o->pick = -1;
	qn = qi = 0;
	build();
	/* the strip: a slot inverts while pressed, picks on lift */
	if (strip && e->type == EV_DOWN && e->y >= KB_TOP && e->y < KB_Y) {
		sug_down = (int)(e->x / SLOT_W);
		if (sug_down > 2) sug_down = 2;
		if (!sug[sug_down][0]) { sug_down = -1; return 1; }
		draw_slot(sug_down, 1);
		update(drect(sug_down * SLOT_W, KB_TOP, SLOT_W, KB_STRIP_H), WF_DU, 0);
		return 1;
	}
	if (sug_down >= 0 && (e->type == EV_MOVE || e->type == EV_HOLD)) return 1;
	if (sug_down >= 0 && e->type == EV_UP) {
		int s = sug_down;
		sug_down = -1;
		draw_slot(s, 0);
		Rect r = drect(s * SLOT_W, KB_TOP, SLOT_W, KB_STRIP_H);
		update(r, WF_DU, 0);
		dirty = rect_union(dirty, r);
		o->action = KB_PICK, o->pick = s;
		return 1;
	}
	int r = touch(e);
	kb_next(o);
	return r;
}
int kb_next(KbOut *o) {
	if (qi >= qn) return 0;
	*o = queue[qi++];
	return 1;
}
int kb_repeating(void) { return repeating; }
int kb_tick(KbOut *o) {
	o->action = KB_NONE, o->pick = -1;
	if (!repeating) return 0;
	o->action = KB_BACKSPACE;
	return 1;
}
void kb_autocap(int on) {
	if (shift == 2 || page != 0 || (shift == 1) == !!on) return;
	shift = on ? 1 : 0;
	show_shift();
}
void kb_reset(int cap) {
	const char *js = getenv("CYBERSLATE_KB_JUMP_STEPS");   /* (replays of another device's touches) */
	if (js && *js) kb_jump_steps = atoi(js);
	const char *tp = getenv("CYBERSLATE_KB_TRAIL_PACE");   /* (1/0: to compare on the device) */
	if (tp && *tp) kb_trail_pace = atoi(tp);
	const char *sd = getenv("CYBERSLATE_KB_SWIPE_DIST");   /* (design units; 0: off) */
	if (sd && *sd) kb_swipe_dist = atof(sd);
	if (kb_trail_pace) ui_track_ink();   /* (from the first press on: the trail must know what the keys sent) */
	kb_settings_load();
	page = numpad ? PAD_PAGE : 0, shift = cap && !numpad ? 1 : 0, down = -1, repeating = 0, pend = -1;
	built_for = -1;
	dirty = (Rect){0, 0, 0, 0};
}
Rect kb_dirty(void) {
	Rect r = dirty;
	dirty = (Rect){0, 0, 0, 0};
	return r;
}

/* ---- the clipboard ---- */
static char *clip;
void kb_clip_set(const char *t, int n) {
	free(clip);
	clip = malloc((size_t)n + 1);
	if (!clip) return;
	memcpy(clip, t, (size_t)n);
	clip[n] = 0;
}
const char *kb_clip(void) { return clip ? clip : ""; }
