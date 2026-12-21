/*
 * app_button.c — Apps › Settings › Buttons: configures power button behavior and the stateless physical
 * Left / Right bottom-bezel buttons (on devices detected by hwkbd_has_pagekeys).
 *
 * Stateless button design:
 *   - System hold (consistent across every app): Left press-hold -> Shortcuts, Right press-hold -> Voice memo
 *     (configurable between 1-press hold and double-click hold via `hold_style=hold|dhold`).
 *   - Audio playback: Left press -> Pause (idempotent), Right press -> Play (idempotent),
 *     Left double-press -> Skip back (<<), Right double-press -> Skip forward (>>).
 *   - Reading & lists: Left press -> Previous page, Right press -> Next page.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#include "abook.h"
#include "apps.h"
#include "cfg.h"
#include "cyberslate.h"
#include "os.h"
#include "pyapp.h"
#include "settings.h"

/* ---- power button mode ------------------------------------------------------------------------------------------- */
static const struct { const char *id, *name, *what; } MODES[] = {
	{"kindle", "Power button sleeps", "A press puts the slate to sleep and wakes it."},
	{"menu", "Power button control center", "A press opens Control Center (Light, Radios, Screenshot, Ticket, Sleep, Power). Two presses sleep."},
};
#define NM 2

/* ---- double-click speed presets ---------------------------------------------------------------------------------- */
static const struct { int ms; const char *label; } SPEEDS[] = {
	{250, "Fast (250 ms)"},
	{350, "Normal (350 ms)"},
	{500, "Slow (500 ms)"},
	{700, "Very slow (700 ms)"},
};
#define NSPEED 4
#define DEF_DOUBLE_MS 350

/* ---- page/bottom button actions & config ------------------------------------------------------------------------- */
enum {
	ACT_NONE = 0, ACT_PAGE, ACT_SHORTCUTS, ACT_VOICE, ACT_HOME, ACT_SCREENSHOT, ACT_SLEEP,
	ACT_PLAY, ACT_PAUSE, ACT_PLAY_ONLY, ACT_BACK, ACT_FWD, NACT
};
static const struct { const char *id, *label, *off_label; } ACTS[NACT] = {
	[ACT_NONE]       = {"none",       "No effect",        "Off"},
	[ACT_PAGE]       = {"page",       "Page turn",        "Page turn"},
	[ACT_SHORTCUTS]  = {"shortcuts",  "Control center",   "Control center"},
	[ACT_VOICE]      = {"voice",      "Voice memo",       "Voice memo"},
	[ACT_HOME]       = {"home",       "Go Home",          "Go Home"},
	[ACT_SCREENSHOT] = {"screenshot", "Screenshot",       "Screenshot"},
	[ACT_SLEEP]      = {"sleep",      "Sleep",            "Sleep"},
	[ACT_PLAY]       = {"play",       "Toggle Play/Pause","Toggle Play/Pause"},
	[ACT_PAUSE]      = {"pause",      "Pause",            "Pause"},
	[ACT_PLAY_ONLY]  = {"play_only",  "Play",             "Play"},
	[ACT_BACK]       = {"back",       "Skip back (<<)",   "Skip back (<<)"},
	[ACT_FWD]        = {"fwd",        "Skip forward (>>)","Skip forward (>>)"},
};

enum { G_TOP_DHOLD = 0, G_BOT_DHOLD, G_TOP_DBL, G_BOT_DBL, G_AUD_TOP, G_AUD_BOT, G_AUD_TOP_DBL, G_AUD_BOT_DBL, NGEST };
typedef struct {
	const char *key, *label, *pick_title, *pick_sub;
	int def, audio, nopts;
	int opts[9];
} GestSpec;
static const GestSpec GESTS[NGEST] = {
	[G_TOP_DHOLD]   = {"top_dhold",        "Hold Left",          "System Hold: Left button",
			   "Consistent across all apps (~0.5 s hold)",
			   ACT_SHORTCUTS, 0, 6, {ACT_SHORTCUTS, ACT_VOICE, ACT_HOME, ACT_SCREENSHOT, ACT_SLEEP, ACT_NONE}},
	[G_BOT_DHOLD]   = {"bot_dhold",        "Hold Right",         "System Hold: Right button",
			   "Consistent across all apps (~0.5 s hold)",
			   ACT_VOICE,     0, 6, {ACT_VOICE, ACT_SHORTCUTS, ACT_HOME, ACT_SCREENSHOT, ACT_SLEEP, ACT_NONE}},
	[G_TOP_DBL]     = {"top_double",       "Double-press Left",  "Double-press Left (outside audio)",
			   "Two quick presses outside audio",
			   ACT_NONE,      0, 6, {ACT_NONE, ACT_SHORTCUTS, ACT_VOICE, ACT_HOME, ACT_SCREENSHOT, ACT_SLEEP}},
	[G_BOT_DBL]     = {"bot_double",       "Double-press Right", "Double-press Right (outside audio)",
			   "Two quick presses outside audio",
			   ACT_NONE,      0, 6, {ACT_NONE, ACT_SHORTCUTS, ACT_VOICE, ACT_HOME, ACT_SCREENSHOT, ACT_SLEEP}},
	[G_AUD_TOP]     = {"audio_top",        "Press Left",         "Audio: Press Left",
			   "Stateless: pressing Pause while paused stays paused",
			   ACT_PAUSE,     1, 7, {ACT_PAUSE, ACT_PLAY_ONLY, ACT_PLAY, ACT_BACK, ACT_FWD, ACT_PAGE, ACT_NONE}},
	[G_AUD_BOT]     = {"audio_bot",        "Press Right",        "Audio: Press Right",
			   "Stateless: pressing Play while playing stays playing",
			   ACT_PLAY_ONLY, 1, 7, {ACT_PLAY_ONLY, ACT_PAUSE, ACT_PLAY, ACT_FWD, ACT_BACK, ACT_PAGE, ACT_NONE}},
	[G_AUD_TOP_DBL] = {"audio_top_double", "Double-press Left",  "Audio: Double-press Left",
			   "Skips back (<<) without changing tracks",
			   ACT_BACK,      1, 8, {ACT_BACK, ACT_FWD, ACT_PAUSE, ACT_PLAY_ONLY, ACT_SHORTCUTS, ACT_VOICE, ACT_HOME, ACT_NONE}},
	[G_AUD_BOT_DBL] = {"audio_bot_double", "Double-press Right", "Audio: Double-press Right",
			   "Skips forward (>>) without changing tracks",
			   ACT_FWD,       1, 8, {ACT_FWD, ACT_BACK, ACT_PLAY_ONLY, ACT_PAUSE, ACT_SHORTCUTS, ACT_VOICE, ACT_HOME, ACT_NONE}},
};

static int mode = -1;
static int gest[NGEST];
static int rev_pages;
static int hold_dclick;   /* 0 = direct press & hold (~0.48 s), 1 = click-release, click-hold */
static int dbl_ms = DEF_DOUBLE_MS;
static long conf_mt = -1;

static void conf(char *p, size_t n) { snprintf(p, n, "%s/config/button.conf", cs_home); }
static int parse_act(const char *s, int def) {
	if (!s || !*s) return def;
	for (int i = 0; i < NACT; i++)
		if (!strcmp(s, ACTS[i].id)) return i;
	return def;
}
static void conf_load(void) {
	char p[600], v[32];
	struct stat st;
	conf(p, sizeof(p));
	long mt = stat(p, &st) == 0 ? (long)st.st_mtime : 0;
	if (mode >= 0 && mt == conf_mt) return;
	conf_mt = mt;
	v[0] = 0;
	cfg_get(p, "tap", v, sizeof(v));
	mode = hwkbd_has_pagekeys() ? BUTTON_KINDLE : BUTTON_MENU;
	for (int i = 0; i < NM; i++)
		if (!strcmp(v, MODES[i].id)) mode = i;
	rev_pages = cfg_int(p, "reverse", 0) != 0;
	v[0] = 0;
	cfg_get(p, "hold_style", v, sizeof(v));
	hold_dclick = !strcmp(v, "dhold");
	int dm = cfg_int(p, "double_ms", DEF_DOUBLE_MS);
	if (dm < 150) dm = 150;
	if (dm > 1200) dm = 1200;
	dbl_ms = dm;
	for (int g = 0; g < NGEST; g++) {
		v[0] = 0;
		cfg_get(p, GESTS[g].key, v, sizeof(v));
		gest[g] = parse_act(v, GESTS[g].def);
	}
}
static void conf_save_str(const char *k, const char *v) {
	char p[600];
	snprintf(p, sizeof(p), "%s/config", cs_home), mkdir(p, 0755);
	conf(p, sizeof(p));
	cfg_set(p, k, v);
	mode = -1, conf_load();
}
int button_mode(void) {
	conf_load();
	return mode;
}
static void button_set(int m) {
	conf_save_str("tap", MODES[m].id);
	logm("button: a press is %s", MODES[m].id);
	power_hold_sync();
}
static int rev_get(void) { conf_load(); return rev_pages; }
static void rev_set(int on) {
	conf_save_str("reverse", on ? "1" : "0");
	logm("button: reverse = %d", on ? 1 : 0);
}
static int hold_dclick_get(void) { conf_load(); return hold_dclick; }
static void hold_dclick_set(int dclick) {
	conf_save_str("hold_style", dclick ? "dhold" : "hold");
	logm("button: hold_style = %s", dclick ? "dhold" : "hold");
}
static int dbl_ms_get(void) { conf_load(); return dbl_ms; }
static void dbl_ms_set(int ms) {
	char b[16];
	snprintf(b, sizeof(b), "%d", ms);
	conf_save_str("double_ms", b);
	logm("button: double_ms = %d", ms);
}
static const char *speed_label(int ms, char *buf, size_t n) {
	for (int i = 0; i < NSPEED; i++)
		if (SPEEDS[i].ms == ms) return SPEEDS[i].label;
	snprintf(buf, n, "%d ms", ms);
	return buf;
}
static int gest_get(int g) { conf_load(); return gest[g]; }
static void gest_set(int g, int act) {
	conf_save_str(GESTS[g].key, ACTS[act].id);
	logm("button: %s = %s", GESTS[g].key, ACTS[act].id);
}
static const char *act_name(int g, int act) {
	if (act < 0 || act >= NACT) act = ACT_NONE;
	return GESTS[g].audio ? ACTS[act].label : ACTS[act].off_label;
}

/* ---- hardware button gesture state machine ----------------------------------------------------------------------- */
#define PB_HOLD_MS 480.0          /* hold threshold for press-hold (stage 1) or double-click hold (stage 2) */
#define PB_DELIBERATE_MS 240.0    /* press >= this fires single action on release without waiting double_ms */
#define PB_STALE_MS 1800.0        /* stage-1 hold >= this cancels when hold_style=dhold */
static struct {
	int down;
	int stage;
	int held;
	int consumed;
	int pend;
	int pend_audio;
	double down_at, pend_at;
} pb[2];   /* 0 = Left (or portrait Top), 1 = Right (or portrait Lower) */

void pagebtn_reset(void) { memset(pb, 0, sizeof(pb)); }

static int voice_dock_active(void) {
	Screen *t = top();
	if (!t || t->overlay || !pyapp_has(t) || pyapp_play_hears_buttons()) return 0;
	return pyapp_screen_is("assistant", "assistant_session") ||
	       pyapp_screen_is("blankslate", "blankslate_session") ||
	       pyapp_screen_is("journal", "journal_voice");
}
static int audio_active(void) {
	Screen *t = top();
	if (t && t->overlay) return 0;
	if (voice_dock_active()) return 0;
	if (os_media_is_playing()) return 1;
	if (t && (!strcmp(t->name, "audio") || t == &audiobook_screen || t == &ab_doze_screen)) return 1;
	if (t == &pinknoise_screen || t == &pn_doze_screen) return pinknoise_hears_buttons();
	if (t && (!strcmp(t->name, "player") || !strcmp(t->name, "listen_sleep"))) return 1;
	if (t && pyapp_has(t) && pyapp_play_hears_buttons()) return 1;
	return 0;
}
static void media_dispatch(int code) {
	if (os_media_route_button(code)) return;
	if ((code == OS_MEDIA_TOGGLE || code == OS_MEDIA_PLAY) && ab_now()) {
		if (code == OS_MEDIA_PLAY) { if (ab_state() != 1) ab_toggle_play(); }
		else ab_toggle_play();
		return;
	}
	if (code == OS_MEDIA_PAUSE && ab_now()) return;
	logm("pagebtn: media %d: no active player", code);
}
static void exec_act(int btn, const char *how, int act) {
	logm("pagebtn: %s %s -> %s", btn == 0 ? "left" : "right", how, ACTS[act].id);
	switch (act) {
	case ACT_NONE:       return;
	case ACT_PAGE:       ui_send_key(((btn == 0) ^ (voice_dock_active() ? 0 : rev_get())) ? "pageup" : "pagedown"); return;
	case ACT_SHORTCUTS:  power_menu_toggle(); return;
	case ACT_VOICE:      if (headset_voice) headset_voice(); else journal_voice_press(); return;
	case ACT_HOME:       power_go_home(); return;
	case ACT_SCREENSHOT: power_take_screenshot(); return;
	case ACT_SLEEP:      power_sleep_now("the page button"); return;
	case ACT_PLAY:       media_dispatch(OS_MEDIA_TOGGLE); return;
	case ACT_PAUSE:      media_dispatch(OS_MEDIA_PAUSE); return;
	case ACT_PLAY_ONLY:  media_dispatch(OS_MEDIA_PLAY); return;
	case ACT_FWD:        media_dispatch(OS_MEDIA_SKIP_FWD); return;
	case ACT_BACK:       media_dispatch(OS_MEDIA_SKIP_BACK); return;
	}
}
static void flush_pend(int b) {
	if (!pb[b].pend) return;
	int audio = pb[b].pend_audio;
	pb[b].pend = 0;
	int act = audio ? gest_get(b == 0 ? G_AUD_TOP : G_AUD_BOT) : ACT_PAGE;
	exec_act(b, "press", act);
}
void pagebtn_event(int btn, int down) {
	if (btn < 0 || btn > 1) return;
	if (!cyberslate_awake() || lock_showing()) {
		if (!down) pb[btn].down = pb[btn].stage = pb[btn].held = pb[btn].consumed = 0;
		return;
	}
	double now = now_ms();
	double dwin = (double)dbl_ms_get();
	int use_dhold = hold_dclick_get();
	if (down) {
		flush_pend(1 - btn);
		if (pb[btn].pend && now - pb[btn].pend_at <= dwin) {
			int audio = pb[btn].pend_audio || audio_active();
			int dhold = use_dhold ? gest_get(btn == 0 ? G_TOP_DHOLD : G_BOT_DHOLD) : ACT_NONE;
			int dbl = gest_get(audio ? (btn == 0 ? G_AUD_TOP_DBL : G_AUD_BOT_DBL)
						 : (btn == 0 ? G_TOP_DBL : G_BOT_DBL));
			pb[btn].pend = 0;
			pb[btn].down = 1, pb[btn].stage = 2, pb[btn].held = 0, pb[btn].consumed = 0;
			pb[btn].pend_audio = audio, pb[btn].down_at = now;
			if (dhold == ACT_NONE && dbl != ACT_NONE) {
				pb[btn].consumed = 1;
				exec_act(btn, "double", dbl);
			}
			return;
		}
		pb[btn].pend = 0;
		pb[btn].down = 1, pb[btn].stage = 1, pb[btn].held = 0, pb[btn].consumed = 0;
		pb[btn].pend_audio = audio_active(), pb[btn].down_at = now;
		return;
	}
	if (!pb[btn].down) return;
	int stage = pb[btn].stage;
	int audio = pb[btn].pend_audio;
	double held_ms = now - pb[btn].down_at;
	pb[btn].down = 0, pb[btn].stage = 0;
	if (pb[btn].held || pb[btn].consumed) { pb[btn].held = pb[btn].consumed = 0; return; }
	int dhold = use_dhold ? gest_get(btn == 0 ? G_TOP_DHOLD : G_BOT_DHOLD) : ACT_NONE;
	if (stage == 2) {
		int dbl = gest_get(audio ? (btn == 0 ? G_AUD_TOP_DBL : G_AUD_BOT_DBL)
					 : (btn == 0 ? G_TOP_DBL : G_BOT_DBL));
		if (dbl != ACT_NONE) {
			exec_act(btn, "double", dbl);
			return;
		}
		int single = audio ? gest_get(btn == 0 ? G_AUD_TOP : G_AUD_BOT) : ACT_PAGE;
		exec_act(btn, "press", single);
		if (single == ACT_PAGE) exec_act(btn, "press", single);
		return;
	}
	int dbl = gest_get(audio ? (btn == 0 ? G_AUD_TOP_DBL : G_AUD_BOT_DBL)
				 : (btn == 0 ? G_TOP_DBL : G_BOT_DBL));
	if (held_ms < PB_DELIBERATE_MS && (dhold != ACT_NONE || dbl != ACT_NONE)) {
		pb[btn].pend = 1, pb[btn].pend_at = now, pb[btn].pend_audio = audio;
		return;
	}
	int act = audio ? gest_get(btn == 0 ? G_AUD_TOP : G_AUD_BOT) : ACT_PAGE;
	exec_act(btn, "press", act);
}
int pagebtn_timeout(void) {
	double now = now_ms(), best = -1, dwin = (double)dbl_ms_get();
	int use_dhold = hold_dclick_get();
	for (int b = 0; b < 2; b++) {
		if (pb[b].down && !pb[b].held && !pb[b].consumed) {
			int s1_hold = !use_dhold && gest_get(b == 0 ? G_TOP_DHOLD : G_BOT_DHOLD) != ACT_NONE;
			double lim = (pb[b].stage == 2 || s1_hold) ? PB_HOLD_MS : PB_STALE_MS;
			double rem = pb[b].down_at + lim - now;
			if (rem < 0) rem = 0;
			if (best < 0 || rem < best) best = rem;
		}
		if (pb[b].pend) {
			double rem = pb[b].pend_at + dwin - now;
			if (rem < 0) rem = 0;
			if (best < 0 || rem < best) best = rem;
		}
	}
	return best < 0 ? -1 : (int)best + 1;
}
void pagebtn_tick(void) {
	if (!cyberslate_awake() || lock_showing()) { pagebtn_reset(); return; }
	double now = now_ms(), dwin = (double)dbl_ms_get();
	int use_dhold = hold_dclick_get();
	for (int b = 0; b < 2; b++) {
		int hact = gest_get(b == 0 ? G_TOP_DHOLD : G_BOT_DHOLD);
		int s1_hold = !use_dhold && hact != ACT_NONE;
		double lim = (pb[b].stage == 2 || s1_hold) ? PB_HOLD_MS : PB_STALE_MS;
		if (pb[b].down && !pb[b].held && !pb[b].consumed && now >= pb[b].down_at + lim) {
			pb[b].held = 1;
			if (pb[b].stage == 2 && use_dhold && hact != ACT_NONE) {
				exec_act(b, "double_hold", hact);
			} else if (pb[b].stage == 1 && s1_hold) {
				exec_act(b, "hold", hact);
			} else {
				logm("button: %s stage1 held -> ignored", b == 0 ? "left" : "right");
			}
		}
		if (pb[b].pend && now >= pb[b].pend_at + dwin) flush_pend(b);
	}
}

/* ---- Settings › Buttons icon & UI -------------------------------------------------------------------------------- */
void icon_button(double cx, double cy, double s, int g) {
	double w = s * 0.62, h = s * 0.5, x = cx - w / 2, y = cy - h / 2 - s * 0.06;
	round_frame(x, y, w, h, s * 0.06, s * 0.055, g);
	round_rect(cx - s * 0.22, y + h - s * 0.01, s * 0.16, s * 0.07, s * 0.03, g);
	round_rect(cx + s * 0.06, y + h - s * 0.01, s * 0.16, s * 0.07, s * 0.03, g);
	line(cx, y + h + s * 0.14, cx, y + h + s * 0.27, s * 0.05, g);
	line(cx - s * 0.07, y + h + s * 0.2, cx, y + h + s * 0.13, s * 0.05, g);
	line(cx + s * 0.07, y + h + s * 0.2, cx, y + h + s * 0.13, s * 0.05, g);
}

enum { PICK_SPEED = -2 };
static int pick_g = -1;
enum { HOT_PICK0 = 50 };
#define PK_W 560.0
#define PK_X ((DW - PK_W) / 2)
#define PK_ROW 54.0
static int pk_nopts(void) {
	if (pick_g == PICK_SPEED) return NSPEED;
	return (pick_g >= 0 && pick_g < NGEST) ? GESTS[pick_g].nopts : 0;
}
static const char *pk_sub(void) {
	if (pick_g == PICK_SPEED) return "Max gap between clicks for double-press";
	return (pick_g >= 0 && pick_g < NGEST) ? GESTS[pick_g].pick_sub : NULL;
}
static double pk_head(void) { return pk_sub() ? 104.0 : 80.0; }
static double pk_h(void) {
	int n = pk_nopts();
	return n > 0 ? pk_head() + n * PK_ROW + 18 : 240;
}
static double pk_y(void) {
	double y = (DH - pk_h()) / 2;
	return y < 16 ? 16 : y;
}
static Rect pk_area(void) { return drect(PK_X - 4, pk_y() - 4, PK_W + 12, pk_h() + 14); }
static void pk_draw(void) {
	int n = pk_nopts();
	if (n <= 0) return;
	double y0 = pk_y(), h = pk_h(), x = PK_X + 26, w = PK_W - 52;
	const char *title = pick_g == PICK_SPEED ? "Double-press speed" : GESTS[pick_g].pick_title;
	const char *sub = pk_sub();
	card_frame(PK_X, y0, PK_W, h);
	text_box(BOLD, 12.5, x, y0 + 16, w, 40, LEFT, BLACK, title);
	if (sub) text_box(SANS, 9, x, y0 + 56, w, 30, LEFT, DARK, sub);
	hline(x, x + w, y0 + pk_head() - 6, 1.5, LIGHT);
	double y = y0 + pk_head();
	if (pick_g == PICK_SPEED) {
		int cur = dbl_ms_get();
		for (int i = 0; i < NSPEED; i++) {
			int on = SPEEDS[i].ms == cur;
			text_box(on ? BOLD : SEMI, 10.5, x, y, w - 50, PK_ROW - 2, LEFT, BLACK, SPEEDS[i].label);
			if (on) text_box(BOLD, 12.5, x + w - 50, y, 50, PK_ROW - 2, RIGHT, BLACK, "\xe2\x9c\x93");
			hot(HOT_PICK0 + i, x - 10, y + 2, w + 20, PK_ROW - 4, 12);
			if (i + 1 < NSPEED) hline(x, x + w, y + PK_ROW - 2, 1.5, LIGHT);
			y += PK_ROW;
		}
		return;
	}
	const GestSpec *gs = &GESTS[pick_g];
	int cur = gest_get(pick_g);
	for (int i = 0; i < gs->nopts; i++) {
		int a = gs->opts[i], on = a == cur;
		text_box(on ? BOLD : SEMI, 10.5, x, y, w - 50, PK_ROW - 2, LEFT, BLACK, act_name(pick_g, a));
		if (on) text_box(BOLD, 12.5, x + w - 50, y, 50, PK_ROW - 2, RIGHT, BLACK, "\xe2\x9c\x93");
		hot(HOT_PICK0 + i, x - 10, y + 2, w + 20, PK_ROW - 4, 12);
		if (i + 1 < gs->nopts) hline(x, x + w, y + PK_ROW - 2, 1.5, LIGHT);
		y += PK_ROW;
	}
}
static void pk_event(const Ev *e) {
	if (e->type != EV_TAP) return;
	int n = pk_nopts();
	if (e->hot >= HOT_PICK0 && e->hot < HOT_PICK0 + n) {
		int idx = e->hot - HOT_PICK0;
		if (pick_g == PICK_SPEED) dbl_ms_set(SPEEDS[idx].ms);
		else if (pick_g >= 0 && pick_g < NGEST) gest_set(pick_g, GESTS[pick_g].opts[idx]);
		pop();
		redraw(RD_FAST);
		return;
	}
	pop();
}
static Screen button_pick_screen = {.name = "button_pick", .draw = pk_draw, .event = pk_event,
				    .overlay = 1, .blur = 1, .area = pk_area};

static double col_section(double x, double w, double y, const char *t) {
	text_box(SEMI, 8.8, x, y + 6, w, 28, LEFT, DARK, t);
	hline(x, x + w, y + 36, 1.5, LIGHT);
	return y + 38;
}
static double col_row(double x, double w, double y, int hot_id, const char *k, const char *v) {
	double rh = 54, kw = text_w(SEMI, 9.6, k) + 12.0;
	text_box(SEMI, 9.6, x, y, kw, rh, LEFT, BLACK, k);
	char vv[120];
	snprintf(vv, sizeof(vv), "%s", v);
	fit_text(vv, sizeof(vv), SANS, 9.2, w - kw - 28.0);
	text_box(SANS, 9.2, x + kw, y, w - kw - 24.0, rh, RIGHT, DARK, vv);
	text_box(SEMI, 12, x + w - 22, y, 22, rh, RIGHT, BLACK, "\xe2\x80\xba");
	hot(hot_id, x - 8, y + 2, w + 16, rh - 4, 12);
	hline(x, x + w, y + rh, 1.5, LIGHT);
	return y + rh + 2;
}
static double col_switch(double x, double w, double y, int hot_id, const char *name, const char *sub, int on) {
	double rh = 66, sx = x + w - SWITCH_W, sy = y + (rh - SWITCH_H) / 2;
	text_box(SEMI, 10, x, y + 4, sx - x - 14, 32, LEFT, BLACK, name);
	text_box(SANS, 8.5, x, y + 34, sx - x - 14, 26, LEFT, GRAY, sub);
	switch_pill(sx, sy, on, BLACK);
	hot_shape(hot_id, x - 8, y + 2, w + 16, rh - 4, sx, sy, SWITCH_W, SWITCH_H, SWITCH_H / 2);
	hline(x, x + w, y + rh, 1.5, LIGHT);
	return y + rh + 2;
}

enum { HOT_MODE0 = 10, HOT_PWR_SW = 20, HOT_REV_SW, HOT_HOLD_SW, HOT_SPEED, HOT_GEST0 = 30 };
#define CARD_Y (HEADER_H + 80)
static double card_h(int i) { return 84 + text_lines(SANS, 9.5, DW - 2 * MARGIN - 110, MODES[i].what) * line_h(SANS, 9.5) + 22; }
static void bt_draw(void) {
	clear_screen(WHITE);
	header("Buttons", NULL, 0);
	if (!hwkbd_has_pagekeys()) {
		text_box(SANS, 10.5, MARGIN, HEADER_H + 14, DW - 2 * MARGIN, 48, LEFT, DARK, "What a press of the power button does");
		int cur = button_mode();
		double y = CARD_Y;
		for (int i = 0; i < NM; i++) {
			double x = MARGIN, w = DW - 2 * MARGIN, h = card_h(i);
			int on = cur == i;
			round_frame(x, y, w, h, 20, on ? 4 : 2, on ? BLACK : LIGHT);
			ring(x + 46, y + 48, 16, 3, BLACK);
			if (on) disc(x + 46, y + 48, 9, BLACK);
			text_box(SEMI, 13, x + 84, y + 18, w - 110, 60, LEFT, BLACK, MODES[i].name);
			text_wrap(SANS, 9.5, x + 84, y + 76, w - 110, 0, 0, LEFT, DARK, MODES[i].what);
			hot(HOT_MODE0 + i, x, y, w, h, 20);
			y += h + 16;
		}
		return;
	}
	int two = DW > 900;
	double cw = two ? (DW - 2 * MARGIN - 36) / 2 : DW - 2 * MARGIN;
	double lx = MARGIN, rx = two ? MARGIN + cw + 36 : MARGIN;
	double ly = HEADER_H + 8;

	ly = col_section(lx, cw, ly, "GENERAL");
	ly = col_switch(lx, cw, ly, HOT_PWR_SW, "Power button control center",
			button_mode() == BUTTON_MENU ? "Opens Control Center; two presses sleep" : "A press sleeps directly",
			button_mode() == BUTTON_MENU);
	int dh = hold_dclick_get();
	ly = col_switch(lx, cw, ly, HOT_HOLD_SW, "Double-click hold",
			dh ? "Click, release, then hold (~0.5 s)" : "Off: plain press & hold (~0.5 s)",
			dh);
	int rev = rev_get();
	ly = col_switch(lx, cw, ly, HOT_REV_SW, "Swap Left / Right pages",
			rev ? "Left turns next page, Right goes back" : "Left goes back, Right turns next page",
			rev);
	char spbuf[32];
	ly = col_row(lx, cw, ly, HOT_SPEED, "Double-press speed", speed_label(dbl_ms_get(), spbuf, sizeof(spbuf)));

	double ry = two ? HEADER_H + 8 : ly + 8;
	if (two) fill_rect(DW / 2 - 0.75, HEADER_H + 14, 1.5, DH - HEADER_H - 64, LIGHT);
	ry = col_section(rx, cw, ry, "SYSTEM HOLD (ALL APPS)");
	ry = col_row(rx, cw, ry, HOT_GEST0 + G_TOP_DHOLD, GESTS[G_TOP_DHOLD].label, act_name(G_TOP_DHOLD, gest_get(G_TOP_DHOLD)));
	ry = col_row(rx, cw, ry, HOT_GEST0 + G_BOT_DHOLD, GESTS[G_BOT_DHOLD].label, act_name(G_BOT_DHOLD, gest_get(G_BOT_DHOLD)));
	ry = col_section(rx, cw, ry + 6, "AUDIO PLAYBACK (STATELESS)");
	for (int g = G_AUD_TOP; g <= G_AUD_BOT_DBL; g++)
		ry = col_row(rx, cw, ry, HOT_GEST0 + g, GESTS[g].label, act_name(g, gest_get(g)));
	ry = col_section(rx, cw, ry + 6, "READING & LISTS");
	ry = col_row(rx, cw, ry, HOT_GEST0 + G_TOP_DBL, GESTS[G_TOP_DBL].label, act_name(G_TOP_DBL, gest_get(G_TOP_DBL)));
	ry = col_row(rx, cw, ry, HOT_GEST0 + G_BOT_DBL, GESTS[G_BOT_DBL].label, act_name(G_BOT_DBL, gest_get(G_BOT_DBL)));

	text_box(SANS, 8.8, MARGIN, DH - 38, DW - 2 * MARGIN, 28, CENTRE, GRAY,
		 "Buttons never change meaning by state: Left pauses (or <<), Right plays (or >>); holds work everywhere.");
}
static void bt_event(const Ev *e) {
	if (e->type != EV_TAP) return;
	if (e->hot == HOT_BACK) { pop(); return; }
	if (!hwkbd_has_pagekeys()) {
		if (e->hot >= HOT_MODE0 && e->hot < HOT_MODE0 + NM) button_set(e->hot - HOT_MODE0), redraw(RD_FAST);
		return;
	}
	if (e->hot == HOT_PWR_SW) {
		button_set(button_mode() == BUTTON_MENU ? BUTTON_KINDLE : BUTTON_MENU);
		redraw(RD_FAST);
		return;
	}
	if (e->hot == HOT_HOLD_SW) {
		hold_dclick_set(!hold_dclick_get());
		redraw(RD_FAST);
		return;
	}
	if (e->hot == HOT_REV_SW) {
		rev_set(!rev_get());
		redraw(RD_FAST);
		return;
	}
	if (e->hot == HOT_SPEED) {
		pick_g = PICK_SPEED;
		push(&button_pick_screen);
		return;
	}
	if (e->hot >= HOT_GEST0 && e->hot < HOT_GEST0 + NGEST) {
		pick_g = e->hot - HOT_GEST0;
		push(&button_pick_screen);
		return;
	}
}
Screen button_screen = {.name = "button", .draw = bt_draw, .event = bt_event};
