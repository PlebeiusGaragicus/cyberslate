/*
 * app_button.c — Apps › Settings › Button: configures what presses of the power button and (on devices with
 * hardware page-turn buttons, detected at runtime by hwkbd_has_pagekeys) the rotation-aware top/lower page buttons do.
 *
 * Page-turn button shortcut gestures use click-release, click-hold (double-click hold) rather than single-press hold
 * so resting a thumb on a button never activates Voice Memo or Shortcuts by accident.
 *
 * Stored in config/button.conf:
 *   tap=kindle|menu                  power button press (defaults to menu without page keys, kindle with page keys)
 *   reverse=0|1                      invert page-turn direction (top=next, lower=prev); default 0
 *   double_ms=250|350|500|700        max gap between clicks for double-click & double-click hold; default 350
 *   top_dhold=shortcuts|voice|home|screenshot|sleep|none   click-release, click-hold top (~450 ms); default shortcuts
 *   bot_dhold=voice|shortcuts|home|screenshot|sleep|none   click-release, click-hold lower (~450 ms); default voice
 *   top_double=none|shortcuts|voice|home|screenshot|sleep  double-click top outside audio; default none
 *   bot_double=none|shortcuts|voice|home|screenshot|sleep  double-click lower outside audio; default none
 *   audio_top=none|play|back|fwd|page                      single click top while audio plays; default none
 *   audio_bot=play|back|fwd|page|none                      single click lower while audio plays; default play
 *   audio_top_double=back|fwd|play|shortcuts|voice|home|screenshot|none   double-click top in audio; default back
 *   audio_bot_double=fwd|back|play|shortcuts|voice|home|screenshot|none   double-click lower in audio; default fwd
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
	{"kindle", "Power button sleeps", "As the Kindle does: a press sleeps it and wakes it."},
	{"menu", "Power button shortcuts", "A press opens the shortcuts at the foot of the screen: Home, Screenshot, Sleep "
					   "(its \xe2\x96\xbe: which sleep screen) and \xe2\x8f\xbb restart or turn off. Two presses sleep."},
};
#define NM 2

/* ---- double-click speed presets (accessibility) ------------------------------------------------------------------ */
static const struct { int ms; const char *label; } SPEEDS[] = {
	{250, "Fast (250 ms)"},
	{350, "Normal (350 ms)"},
	{500, "Slow (500 ms)"},
	{700, "Very slow (700 ms)"},
};
#define NSPEED 4
#define DEF_DOUBLE_MS 350

/* ---- page-turn button actions & config --------------------------------------------------------------------------- */
enum {
	ACT_NONE = 0, ACT_PAGE, ACT_SHORTCUTS, ACT_VOICE, ACT_HOME, ACT_SCREENSHOT, ACT_SLEEP,
	ACT_PLAY, ACT_BACK, ACT_FWD, NACT
};
static const struct { const char *id, *label, *off_label; } ACTS[NACT] = {
	[ACT_NONE]       = {"none",       "No effect",    "Off"},
	[ACT_PAGE]       = {"page",       "Page turn",    "Page turn"},
	[ACT_SHORTCUTS]  = {"shortcuts",  "Shortcuts",    "Shortcuts"},
	[ACT_VOICE]      = {"voice",      "Voice memo",   "Voice memo"},
	[ACT_HOME]       = {"home",       "Go Home",      "Go Home"},
	[ACT_SCREENSHOT] = {"screenshot", "Screenshot",   "Screenshot"},
	[ACT_SLEEP]      = {"sleep",      "Sleep",        "Sleep"},
	[ACT_PLAY]       = {"play",       "Play / Pause", "Play / Pause"},
	[ACT_BACK]       = {"back",       "Skip back",    "Skip back"},
	[ACT_FWD]        = {"fwd",        "Skip forward", "Skip forward"},
};

enum { G_TOP_DHOLD = 0, G_BOT_DHOLD, G_TOP_DBL, G_BOT_DBL, G_AUD_TOP, G_AUD_BOT, G_AUD_TOP_DBL, G_AUD_BOT_DBL, NGEST };
typedef struct {
	const char *key, *label, *pick_title, *pick_sub;
	int def, audio, nopts;
	int opts[8];
} GestSpec;
static const GestSpec GESTS[NGEST] = {
	[G_TOP_DHOLD]   = {"top_dhold",        "Double-click hold top",   "Double-click hold top",
			   "Click, release, then press & hold (~0.5 s)",
			   ACT_SHORTCUTS, 0, 6, {ACT_SHORTCUTS, ACT_VOICE, ACT_HOME, ACT_SCREENSHOT, ACT_SLEEP, ACT_NONE}},
	[G_BOT_DHOLD]   = {"bot_dhold",        "Double-click hold lower", "Double-click hold lower",
			   "Click, release, then press & hold (~0.5 s)",
			   ACT_VOICE,     0, 6, {ACT_VOICE, ACT_SHORTCUTS, ACT_HOME, ACT_SCREENSHOT, ACT_SLEEP, ACT_NONE}},
	[G_TOP_DBL]     = {"top_double",       "Double-click top",        "Double-click top",
			   "Two quick clicks outside audio",
			   ACT_NONE,      0, 6, {ACT_NONE, ACT_SHORTCUTS, ACT_VOICE, ACT_HOME, ACT_SCREENSHOT, ACT_SLEEP}},
	[G_BOT_DBL]     = {"bot_double",       "Double-click lower",      "Double-click lower",
			   "Two quick clicks outside audio",
			   ACT_NONE,      0, 6, {ACT_NONE, ACT_SHORTCUTS, ACT_VOICE, ACT_HOME, ACT_SCREENSHOT, ACT_SLEEP}},
	[G_AUD_TOP]     = {"audio_top",        "Press top",               "Audio: Press top",
			   NULL,
			   ACT_NONE,      1, 5, {ACT_NONE, ACT_PLAY, ACT_BACK, ACT_FWD, ACT_PAGE}},
	[G_AUD_BOT]     = {"audio_bot",        "Press lower",             "Audio: Press lower",
			   NULL,
			   ACT_PLAY,      1, 5, {ACT_PLAY, ACT_BACK, ACT_FWD, ACT_PAGE, ACT_NONE}},
	[G_AUD_TOP_DBL] = {"audio_top_double", "Double-click top",        "Audio: Double-click top",
			   NULL,
			   ACT_BACK,      1, 8, {ACT_BACK, ACT_FWD, ACT_PLAY, ACT_SHORTCUTS, ACT_VOICE, ACT_HOME, ACT_SCREENSHOT, ACT_NONE}},
	[G_AUD_BOT_DBL] = {"audio_bot_double", "Double-click lower",      "Audio: Double-click lower",
			   NULL,
			   ACT_FWD,       1, 8, {ACT_FWD, ACT_BACK, ACT_PLAY, ACT_SHORTCUTS, ACT_VOICE, ACT_HOME, ACT_SCREENSHOT, ACT_NONE}},
};

static int mode = -1;
static int gest[NGEST];
static int rev_pages;
static int dbl_ms = DEF_DOUBLE_MS;
static long conf_mt = -1;   /* the file's mtime when loaded (re-read when changed by SSH or tests) */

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
int button_mode(void) {   /* (cyberslate.h) BUTTON_KINDLE or BUTTON_MENU */
	conf_load();
	return mode;
}
static void button_set(int m) {
	conf_save_str("tap", MODES[m].id);
	logm("button: a press is %s", MODES[m].id);
	power_hold_sync();   /* (Kindle: the button back to powerd now) */
}
static int rev_get(void) { conf_load(); return rev_pages; }
static void rev_set(int on) {
	conf_save_str("reverse", on ? "1" : "0");
	logm("button: reverse = %d", on ? 1 : 0);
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

/* ---- hardware page-turn button gesture state machine -------------------------------------------------------------
 * Click-release, click-hold (stage 2 hold) activates shortcuts/voice/home/screenshot/sleep so resting a thumb on a
 * button (stage 1 hold) never triggers an action by accident. When neither double-click nor double-click hold is
 * bound on a button, single-press page turns fire immediately at 0 ms delay on release. */
#define PB_HOLD_MS 450.0          /* stage-2 hold threshold for double-click hold */
#define PB_DELIBERATE_MS 250.0    /* stage-1 press >= this fires immediately on release (not a quick double-click start) */
#define PB_STALE_MS 1800.0        /* stage-1 hold >= this cancels (thumb resting / pressed in a bag) */
static struct {
	int down;        /* currently pressed */
	int stage;       /* 1 = first press, 2 = second press within double_ms of first release */
	int held;        /* hold threshold elapsed on this press */
	int consumed;    /* gesture already fired on press-down */
	int pend;        /* waiting double_ms after first quick release */
	int pend_audio;  /* audio_active() when first press occurred */
	double down_at, pend_at;
} pb[2];   /* 0 = physical top, 1 = physical lower */

void pagebtn_reset(void) { memset(pb, 0, sizeof(pb)); }

static int audio_active(void) {
	Screen *t = top();
	if (t && t->overlay) return 0;   /* overlays (Control Center, Shortcuts, pickers) are never hijacked by audio */
	if (os_media_is_playing()) return 1;
	/* While paused, keep audio controls active ONLY when a player or its sleep screen is directly in front. */
	if (t == &audiobook_screen || t == &ab_doze_screen) return ab_now() != NULL;
	if (t == &pinknoise_screen || t == &pn_doze_screen) return pinknoise_hears_buttons();
	if (t && (!strcmp(t->name, "player") || !strcmp(t->name, "listen_sleep"))) return reader_hears_buttons();
	if (t && pyapp_has(t) && pyapp_play_hears_buttons()) return 1;
	return 0;
}
static void media_dispatch(int code) {   /* AVRCP-compatible: 0 Play/Pause, 3 Next/Skip fwd, 4 Prev/Skip back */
	if (os_media_route_button(code)) return;
	if (code == 0 && top() == &audiobook_screen && ab_now()) { ab_toggle_play(); return; }
	logm("pagebtn: media %d: no active player", code);
}
static void exec_act(int btn, const char *how, int act) {
	logm("pagebtn: %s %s -> %s", btn == 0 ? "top" : "lower", how, ACTS[act].id);
	switch (act) {
	case ACT_NONE:       return;
	case ACT_PAGE:       ui_send_key(((btn == 0) ^ rev_get()) ? "pageup" : "pagedown"); return;
	case ACT_SHORTCUTS:  power_menu_toggle(); return;
	case ACT_VOICE:      if (headset_voice) headset_voice(); else journal_voice_press(); return;
	case ACT_HOME:       power_go_home(); return;
	case ACT_SCREENSHOT: power_take_screenshot(); return;
	case ACT_SLEEP:      power_sleep_now("the page button"); return;
	case ACT_PLAY:       media_dispatch(0); return;
	case ACT_FWD:        media_dispatch(3); return;
	case ACT_BACK:       media_dispatch(4); return;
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
	if (down) {
		flush_pend(1 - btn);   /* switching buttons finishes any pending tap on the other */
		if (pb[btn].pend && now - pb[btn].pend_at <= dwin) {
			int audio = pb[btn].pend_audio || audio_active();
			int dhold = gest_get(btn == 0 ? G_TOP_DHOLD : G_BOT_DHOLD);
			int dbl = gest_get(audio ? (btn == 0 ? G_AUD_TOP_DBL : G_AUD_BOT_DBL)
						 : (btn == 0 ? G_TOP_DBL : G_BOT_DBL));
			pb[btn].pend = 0;
			pb[btn].down = 1, pb[btn].stage = 2, pb[btn].held = 0, pb[btn].consumed = 0;
			pb[btn].pend_audio = audio, pb[btn].down_at = now;
			/* If no double-click hold is assigned on this button, fire double-click immediately on press 2. */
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
	int dhold = gest_get(btn == 0 ? G_TOP_DHOLD : G_BOT_DHOLD);
	if (stage == 2) {
		int dbl = gest_get(audio ? (btn == 0 ? G_AUD_TOP_DBL : G_AUD_BOT_DBL)
					 : (btn == 0 ? G_TOP_DBL : G_BOT_DBL));
		if (dbl != ACT_NONE) {
			exec_act(btn, "double", dbl);
			return;
		}
		/* Double-click released early with no double-click action: honour both taps when turning pages. */
		int single = audio ? gest_get(btn == 0 ? G_AUD_TOP : G_AUD_BOT) : ACT_PAGE;
		exec_act(btn, "press", single);
		if (single == ACT_PAGE) exec_act(btn, "press", single);
		return;
	}
	int dbl = gest_get(audio ? (btn == 0 ? G_AUD_TOP_DBL : G_AUD_BOT_DBL)
				 : (btn == 0 ? G_TOP_DBL : G_BOT_DBL));
	/* Hold quick taps for double_ms only when a stage-2 gesture (double-click or double-hold) is bound on this
	 * button; otherwise fire immediately at 0 ms delay on release. */
	if (held_ms < PB_DELIBERATE_MS && (dhold != ACT_NONE || dbl != ACT_NONE)) {
		pb[btn].pend = 1, pb[btn].pend_at = now, pb[btn].pend_audio = audio;
		return;
	}
	int act = audio ? gest_get(btn == 0 ? G_AUD_TOP : G_AUD_BOT) : ACT_PAGE;
	exec_act(btn, "press", act);
}
int pagebtn_timeout(void) {
	double now = now_ms(), best = -1, dwin = (double)dbl_ms_get();
	for (int b = 0; b < 2; b++) {
		if (pb[b].down && !pb[b].held && !pb[b].consumed) {
			double lim = pb[b].stage == 2 ? PB_HOLD_MS : PB_STALE_MS;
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
	for (int b = 0; b < 2; b++) {
		double lim = pb[b].stage == 2 ? PB_HOLD_MS : PB_STALE_MS;
		if (pb[b].down && !pb[b].held && !pb[b].consumed && now >= pb[b].down_at + lim) {
			pb[b].held = 1;
			if (pb[b].stage == 2) {
				int act = gest_get(b == 0 ? G_TOP_DHOLD : G_BOT_DHOLD);
				if (act != ACT_NONE) exec_act(b, "double_hold", act);
			} else {
				logm("button: %s stage1 held -> ignored", b == 0 ? "top" : "lower");
			}
		}
		if (pb[b].pend && now >= pb[b].pend_at + dwin) flush_pend(b);
	}
}

/* ---- Settings › Button icon & UI --------------------------------------------------------------------------------- */
void icon_button(double cx, double cy, double s, int g) {   /* the slate's foot and its button, pressed */
	double w = s * 0.62, h = s * 0.5, x = cx - w / 2, y = cy - h / 2 - s * 0.06;
	round_frame(x, y, w, h, s * 0.06, s * 0.055, g);
	round_rect(cx - s * 0.1, y + h - s * 0.01, s * 0.2, s * 0.07, s * 0.03, g);   /* the button, at its foot */
	line(cx, y + h + s * 0.14, cx, y + h + s * 0.27, s * 0.05, g);                  /* pressed: an arrow up to it */
	line(cx - s * 0.07, y + h + s * 0.2, cx, y + h + s * 0.13, s * 0.05, g);
	line(cx + s * 0.07, y + h + s * 0.2, cx, y + h + s * 0.13, s * 0.05, g);
}

/* Blurred popup picker for a page-button gesture or double-click speed */
enum { PICK_SPEED = -2 };
static int pick_g = -1;
enum { HOT_PICK0 = 50 };
#define PK_X (MARGIN + 20)
#define PK_W (DW - 2 * PK_X)
#define PK_ROW 66.0
static int pk_nopts(void) {
	if (pick_g == PICK_SPEED) return NSPEED;
	return (pick_g >= 0 && pick_g < NGEST) ? GESTS[pick_g].nopts : 0;
}
static const char *pk_sub(void) {
	if (pick_g == PICK_SPEED) return "Max gap between clicks (and before click-hold)";
	return (pick_g >= 0 && pick_g < NGEST) ? GESTS[pick_g].pick_sub : NULL;
}
static double pk_head(void) { return pk_sub() ? 124.0 : 96.0; }
static double pk_h(void) {
	int n = pk_nopts();
	return n > 0 ? pk_head() + n * PK_ROW + 20 : 260;
}
static double pk_y(void) { return (DH - pk_h()) / 2; }
static Rect pk_area(void) { return drect(PK_X - 4, pk_y() - 4, PK_W + 12, pk_h() + 14); }
static void pk_draw(void) {
	int n = pk_nopts();
	if (n <= 0) return;
	double y0 = pk_y(), h = pk_h(), x = PK_X + 28, w = PK_W - 56;
	const char *title = pick_g == PICK_SPEED ? "Double-click speed" : GESTS[pick_g].pick_title;
	const char *sub = pk_sub();
	card_frame(PK_X, y0, PK_W, h);
	text_box(BOLD, 13, x, y0 + 20, w, 46, LEFT, BLACK, title);
	if (sub) text_box(SANS, 9, x, y0 + 68, w, 34, LEFT, DARK, sub);
	hline(x, x + w, y0 + pk_head() - 8, 1.5, LIGHT);
	double y = y0 + pk_head();
	if (pick_g == PICK_SPEED) {
		int cur = dbl_ms_get();
		for (int i = 0; i < NSPEED; i++) {
			int on = SPEEDS[i].ms == cur;
			text_box(on ? BOLD : SEMI, 11, x, y, w - 56, PK_ROW - 2, LEFT, BLACK, SPEEDS[i].label);
			if (on) text_box(BOLD, 13, x + w - 56, y, 56, PK_ROW - 2, RIGHT, BLACK, "\xe2\x9c\x93");
			hot(HOT_PICK0 + i, x - 10, y + 3, w + 20, PK_ROW - 6, 14);
			if (i + 1 < NSPEED) hline(x, x + w, y + PK_ROW - 2, 1.5, LIGHT);
			y += PK_ROW;
		}
		return;
	}
	const GestSpec *gs = &GESTS[pick_g];
	int cur = gest_get(pick_g);
	for (int i = 0; i < gs->nopts; i++) {
		int a = gs->opts[i], on = a == cur;
		text_box(on ? BOLD : SEMI, 11, x, y, w - 56, PK_ROW - 2, LEFT, BLACK, act_name(pick_g, a));
		if (on) text_box(BOLD, 13, x + w - 56, y, 56, PK_ROW - 2, RIGHT, BLACK, "\xe2\x9c\x93");
		hot(HOT_PICK0 + i, x - 10, y + 3, w + 20, PK_ROW - 6, 14);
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

/* Compact row/section helpers so all 11 settings + footer fit cleanly on 758x1024 without scrolling */
static double compact_row(double y, int hot_id, const char *k, const char *v) {
	double rh = 52;
	text_box(SEMI, 10, MARGIN, y, 360, rh, LEFT, BLACK, k);
	char vv[120];
	snprintf(vv, sizeof(vv), "%s", v);
	fit_text(vv, sizeof(vv), SANS, 9.8, DW - 2 * MARGIN - 400);
	text_box(SANS, 9.8, MARGIN + 360, y, DW - 2 * MARGIN - 390, rh, RIGHT, DARK, vv);
	text_box(SEMI, 12, DW - MARGIN - 26, y, 26, rh, RIGHT, BLACK, "\xe2\x80\xba");
	hot(hot_id, MARGIN - 12, y + 2, DW - 2 * MARGIN + 24, rh - 4, 14);
	hline(MARGIN, DW - MARGIN, y + rh, 1.5, LIGHT);
	return y + rh + 2;
}
static double compact_section(double y, const char *t) {
	text_box(SEMI, 8.8, MARGIN, y + 8, DW - 2 * MARGIN, 30, LEFT, DARK, t);
	hline(MARGIN, DW - MARGIN, y + 38, 1.5, LIGHT);
	return y + 40;
}

enum { HOT_MODE0 = 10, HOT_PWR_SW = 20, HOT_REV_SW, HOT_SPEED, HOT_GEST0 = 30 };
#define CARD_Y (HEADER_H + 90)
static double card_h(int i) { return 84 + text_lines(SANS, 9.5, DW - 2 * MARGIN - 110, MODES[i].what) * line_h(SANS, 9.5) + 22; }
static void bt_draw(void) {
	clear_screen(WHITE);
	header("Button", NULL, 0);
	if (!hwkbd_has_pagekeys()) {
		text_box(SANS, 10.5, MARGIN, HEADER_H + 18, DW - 2 * MARGIN, 56, LEFT, DARK, "What a press of the power button does");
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
		text_wrap(SANS, 9.5, MARGIN, y + 8, DW - 2 * MARGIN, 3, 0, LEFT, DARK,
			  "While something plays (Podcasts, Audiobooks, Read Along, Storytime, Pink Noise), a press is its LOCK "
			  "either way: its sleep screen, the sound going on. Holding the button is always Amazon's restart menu.");
		return;
	}
	double y = HEADER_H + 6;
	text_box(SANS, 9.2, MARGIN, y, DW - 2 * MARGIN, 30, LEFT, DARK,
		 "Top & lower follow rotation. Tap any row to change.");
	y += 30;
	y = compact_section(y, "GENERAL");
	y = setting_switch(y, HOT_PWR_SW, "Power button shortcuts",
			   button_mode() == BUTTON_MENU ? "On: opens Shortcuts; two presses sleep" : "Off: a press sleeps directly",
			   button_mode() == BUTTON_MENU);
	int rev = rev_get();
	y = setting_switch(y, HOT_REV_SW, "Reverse page buttons",
			   rev ? "On: top turns next page, lower goes back" : "Off: lower turns next page, top goes back",
			   rev);
	char spbuf[32];
	y = compact_row(y, HOT_SPEED, "Double-click speed", speed_label(dbl_ms_get(), spbuf, sizeof(spbuf)));
	y = compact_section(y, "PAGE BUTTONS");
	for (int g = G_TOP_DHOLD; g <= G_BOT_DBL; g++)
		y = compact_row(y, HOT_GEST0 + g, GESTS[g].label, act_name(g, gest_get(g)));
	y = compact_section(y, "AUDIO PLAYBACK");
	for (int g = G_AUD_TOP; g <= G_AUD_BOT_DBL; g++)
		y = compact_row(y, HOT_GEST0 + g, GESTS[g].label, act_name(g, gest_get(g)));
	text_wrap(SANS, 8.8, MARGIN, y + 10, DW - 2 * MARGIN, 3, 0, LEFT, GRAY,
		  "Double-click hold = click, release, then press & hold (~0.5\xc2\xa0s). Resting a finger on a button does nothing.");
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
