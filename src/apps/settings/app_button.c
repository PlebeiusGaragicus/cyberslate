/*
 * app_button.c — Apps › Settings › Button: configures what presses of the power button and (on devices with
 * hardware page-turn buttons, detected at runtime by hwkbd_has_pagekeys) the rotation-aware top/lower page buttons do.
 *
 * Stored in config/button.conf:
 *   tap=kindle|menu                 power button press (defaults to menu without page keys, kindle with page keys)
 *   top_hold=shortcuts|voice|sleep|none        hold physical top page button (~450 ms); default shortcuts
 *   bot_hold=voice|shortcuts|sleep|none        hold physical lower page button (~450 ms); default voice
 *   top_double=none|shortcuts|voice|sleep      double press top outside audio; default none (0 ms page-turn latency)
 *   bot_double=none|shortcuts|voice|sleep      double press lower outside audio; default none
 *   audio_top=none|play|back|fwd|page          single press top while audio plays; default none
 *   audio_bot=play|back|fwd|page|none          single press lower while audio plays; default play
 *   audio_top_double=back|fwd|play|shortcuts|voice|none   double press top while audio plays; default back
 *   audio_bot_double=fwd|back|play|shortcuts|voice|none   double press lower while audio plays; default fwd
 */
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>

#include "abook.h"
#include "apps.h"
#include "cfg.h"
#include "cyberslate.h"
#include "pyapp.h"
#include "settings.h"
#include "speak.h"

/* ---- power button mode ------------------------------------------------------------------------------------------- */
static const struct { const char *id, *name, *what; } MODES[] = {
	{"kindle", "Power button sleeps", "As the Kindle does: a press sleeps it and wakes it."},
	{"menu", "Power button shortcuts", "A press opens the shortcuts at the foot of the screen: Home, Screenshot, Sleep "
					   "(its \xe2\x96\xbe: which sleep screen) and \xe2\x8f\xbb restart or turn off. Two presses sleep."},
};
#define NM 2

/* ---- page-turn button actions & config --------------------------------------------------------------------------- */
enum { ACT_NONE = 0, ACT_PAGE, ACT_SHORTCUTS, ACT_VOICE, ACT_SLEEP, ACT_PLAY, ACT_BACK, ACT_FWD, NACT };
static const struct { const char *id, *label, *off_label; } ACTS[NACT] = {
	[ACT_NONE]      = {"none",      "No effect",    "Off"},
	[ACT_PAGE]      = {"page",      "Page turn",    "Page turn"},
	[ACT_SHORTCUTS] = {"shortcuts", "Shortcuts",    "Shortcuts"},
	[ACT_VOICE]     = {"voice",     "Voice memo",   "Voice memo"},
	[ACT_SLEEP]     = {"sleep",     "Sleep",        "Sleep"},
	[ACT_PLAY]      = {"play",      "Play / Pause", "Play / Pause"},
	[ACT_BACK]      = {"back",      "Skip back",    "Skip back"},
	[ACT_FWD]       = {"fwd",       "Skip forward", "Skip forward"},
};

enum { G_TOP_HOLD = 0, G_BOT_HOLD, G_TOP_DBL, G_BOT_DBL, G_AUD_TOP, G_AUD_BOT, G_AUD_TOP_DBL, G_AUD_BOT_DBL, NGEST };
typedef struct {
	const char *key, *label, *pick_title;
	int def, audio, nopts;
	int opts[6];
} GestSpec;
static const GestSpec GESTS[NGEST] = {
	[G_TOP_HOLD]    = {"top_hold",         "Hold top",           "Hold top button",           ACT_SHORTCUTS, 0, 4, {ACT_SHORTCUTS, ACT_VOICE, ACT_SLEEP, ACT_NONE}},
	[G_BOT_HOLD]    = {"bot_hold",         "Hold lower",         "Hold lower button",         ACT_VOICE,     0, 4, {ACT_VOICE, ACT_SHORTCUTS, ACT_SLEEP, ACT_NONE}},
	[G_TOP_DBL]     = {"top_double",       "Double press top",   "Double press top",          ACT_NONE,      0, 4, {ACT_NONE, ACT_SHORTCUTS, ACT_VOICE, ACT_SLEEP}},
	[G_BOT_DBL]     = {"bot_double",       "Double press lower", "Double press lower",        ACT_NONE,      0, 4, {ACT_NONE, ACT_SHORTCUTS, ACT_VOICE, ACT_SLEEP}},
	[G_AUD_TOP]     = {"audio_top",        "Press top",          "Audio: Press top",          ACT_NONE,      1, 5, {ACT_NONE, ACT_PLAY, ACT_BACK, ACT_FWD, ACT_PAGE}},
	[G_AUD_BOT]     = {"audio_bot",        "Press lower",        "Audio: Press lower",        ACT_PLAY,      1, 5, {ACT_PLAY, ACT_BACK, ACT_FWD, ACT_PAGE, ACT_NONE}},
	[G_AUD_TOP_DBL] = {"audio_top_double", "Double press top",   "Audio: Double press top",   ACT_BACK,      1, 6, {ACT_BACK, ACT_FWD, ACT_PLAY, ACT_SHORTCUTS, ACT_VOICE, ACT_NONE}},
	[G_AUD_BOT_DBL] = {"audio_bot_double", "Double press lower", "Audio: Double press lower", ACT_FWD,       1, 6, {ACT_FWD, ACT_BACK, ACT_PLAY, ACT_SHORTCUTS, ACT_VOICE, ACT_NONE}},
};

static int mode = -1;
static int gest[NGEST];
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
static int gest_get(int g) { conf_load(); return gest[g]; }
static void gest_set(int g, int act) {
	conf_save_str(GESTS[g].key, ACTS[act].id);
	logm("button: %s = %s", GESTS[g].key, ACTS[act].id);
}
static const char *act_name(int g, int act) {
	if (act < 0 || act >= NACT) act = ACT_NONE;
	return GESTS[g].audio ? ACTS[act].label : ACTS[act].off_label;
}

/* ---- hardware page-turn button gesture state machine ------------------------------------------------------------- */
#define PB_HOLD_MS   450.0
#define PB_DOUBLE_MS 320.0
static struct {
	int down, held, consumed, pend, pend_audio;
	double down_at, pend_at;
} pb[2];   /* 0 = physical top, 1 = physical lower */

void pagebtn_reset(void) { memset(pb, 0, sizeof(pb)); }

static int audio_active(void) {
	Screen *t = top();
	if (ab_state() == 1 || reader_listen_state() == 1 || pinknoise_playing() || (pyapp_sound_busy() & 2) || speak_busy())
		return 1;
	/* Also keep audio controls active while paused on a player or its sleep screen so single-press lower resumes cleanly. */
	if (t == &audiobook_screen || t == &ab_doze_screen) return ab_now() != NULL;
	if (t == &pinknoise_screen || t == &pn_doze_screen) return pinknoise_hears_buttons();
	if (t && (!strcmp(t->name, "player") || !strcmp(t->name, "listen_sleep"))) return reader_hears_buttons();
	if (pyapp_play_hears_buttons()) return 1;
	return 0;
}
static void media_dispatch(int code) {   /* AVRCP-compatible: 0 Play/Pause, 3 Next/Skip fwd, 4 Prev/Skip back */
	if (ab_media_button(code)) return;
	if (code == 0 && top() == &audiobook_screen && ab_now()) { ab_toggle_play(); return; }
	if (reader_media_button(code)) return;
	if (pinknoise_media_button(code)) return;
	if (pyapp_play_media_button(code)) return;
	if (code == 0 && pyapp_speak_button(0)) return;
	logm("pagebtn: media %d: no active player", code);
}
static void exec_act(int btn, const char *how, int act) {
	logm("pagebtn: %s %s -> %s", btn == 0 ? "top" : "lower", how, ACTS[act].id);
	switch (act) {
	case ACT_NONE:      return;
	case ACT_PAGE:      ui_send_key(btn == 0 ? "pageup" : "pagedown"); return;
	case ACT_SHORTCUTS: power_menu_toggle(); return;
	case ACT_VOICE:     if (headset_voice) headset_voice(); else journal_voice_press(); return;
	case ACT_SLEEP:     power_sleep_now("the page button"); return;
	case ACT_PLAY:      media_dispatch(0); return;
	case ACT_FWD:       media_dispatch(3); return;
	case ACT_BACK:      media_dispatch(4); return;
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
		if (!down) pb[btn].down = pb[btn].held = pb[btn].consumed = 0;
		return;
	}
	double now = now_ms();
	if (down) {
		flush_pend(1 - btn);   /* switching buttons finishes any pending tap on the other */
		if (pb[btn].pend && now - pb[btn].pend_at <= PB_DOUBLE_MS) {
			int audio = pb[btn].pend_audio || audio_active();
			pb[btn].pend = 0;
			pb[btn].down = 1, pb[btn].held = 0, pb[btn].consumed = 1;
			int act = gest_get(audio ? (btn == 0 ? G_AUD_TOP_DBL : G_AUD_BOT_DBL)
						 : (btn == 0 ? G_TOP_DBL : G_BOT_DBL));
			exec_act(btn, "double", act);
			return;
		}
		pb[btn].pend = 0;
		pb[btn].down = 1, pb[btn].held = 0, pb[btn].consumed = 0, pb[btn].down_at = now;
		return;
	}
	if (!pb[btn].down) return;
	pb[btn].down = 0;
	if (pb[btn].held || pb[btn].consumed) { pb[btn].held = pb[btn].consumed = 0; return; }
	int audio = audio_active();
	int dbl = gest_get(audio ? (btn == 0 ? G_AUD_TOP_DBL : G_AUD_BOT_DBL)
				 : (btn == 0 ? G_TOP_DBL : G_BOT_DBL));
	if (dbl != ACT_NONE) {
		pb[btn].pend = 1, pb[btn].pend_at = now, pb[btn].pend_audio = audio;
		return;
	}
	int act = audio ? gest_get(btn == 0 ? G_AUD_TOP : G_AUD_BOT) : ACT_PAGE;
	exec_act(btn, "press", act);
}
int pagebtn_timeout(void) {
	double now = now_ms(), best = -1;
	for (int b = 0; b < 2; b++) {
		if (pb[b].down && !pb[b].held && !pb[b].consumed) {
			double rem = pb[b].down_at + PB_HOLD_MS - now;
			if (rem < 0) rem = 0;
			if (best < 0 || rem < best) best = rem;
		}
		if (pb[b].pend) {
			double rem = pb[b].pend_at + PB_DOUBLE_MS - now;
			if (rem < 0) rem = 0;
			if (best < 0 || rem < best) best = rem;
		}
	}
	return best < 0 ? -1 : (int)best + 1;
}
void pagebtn_tick(void) {
	if (!cyberslate_awake() || lock_showing()) { pagebtn_reset(); return; }
	double now = now_ms();
	for (int b = 0; b < 2; b++) {
		if (pb[b].down && !pb[b].held && !pb[b].consumed && now >= pb[b].down_at + PB_HOLD_MS) {
			pb[b].held = 1;
			int act = gest_get(b == 0 ? G_TOP_HOLD : G_BOT_HOLD);
			if (act != ACT_NONE) exec_act(b, "hold", act);
		}
		if (pb[b].pend && now >= pb[b].pend_at + PB_DOUBLE_MS) flush_pend(b);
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

/* Blurred popup picker for a page-button gesture */
static int pick_g = -1;
enum { HOT_PICK0 = 50 };
#define PK_X (MARGIN + 20)
#define PK_W (DW - 2 * PK_X)
static double pk_h(void) { return pick_g >= 0 ? 104 + GESTS[pick_g].nopts * 70 + 24 : 260; }
static double pk_y(void) { return (DH - pk_h()) / 2; }
static Rect pk_area(void) { return drect(PK_X - 4, pk_y() - 4, PK_W + 12, pk_h() + 14); }
static void pk_draw(void) {
	if (pick_g < 0 || pick_g >= NGEST) return;
	const GestSpec *gs = &GESTS[pick_g];
	double y0 = pk_y(), h = pk_h(), x = PK_X + 28, w = PK_W - 56;
	card_frame(PK_X, y0, PK_W, h);
	text_box(BOLD, 13.5, x, y0 + 24, w, 54, LEFT, BLACK, gs->pick_title);
	hline(x, x + w, y0 + 88, 1.5, LIGHT);
	int cur = gest_get(pick_g);
	double y = y0 + 96;
	for (int i = 0; i < gs->nopts; i++) {
		int a = gs->opts[i], on = a == cur;
		text_box(on ? BOLD : SEMI, 11, x, y, w - 56, 68, LEFT, BLACK, act_name(pick_g, a));
		if (on) text_box(BOLD, 13, x + w - 56, y, 56, 68, RIGHT, BLACK, "\xe2\x9c\x93");
		hot(HOT_PICK0 + i, x - 10, y + 3, w + 20, 62, 14);
		if (i + 1 < gs->nopts) hline(x, x + w, y + 68, 1.5, LIGHT);
		y += 70;
	}
}
static void pk_event(const Ev *e) {
	if (e->type != EV_TAP) return;
	if (pick_g >= 0 && pick_g < NGEST && e->hot >= HOT_PICK0 && e->hot < HOT_PICK0 + GESTS[pick_g].nopts) {
		gest_set(pick_g, GESTS[pick_g].opts[e->hot - HOT_PICK0]);
		pop();
		redraw(RD_FAST);
		return;
	}
	pop();
}
static Screen button_pick_screen = {.name = "button_pick", .draw = pk_draw, .event = pk_event,
				    .overlay = 1, .blur = 1, .area = pk_area};

/* Compact row helper for the page-button screen (64 px tall so all 9 rows + footer fit cleanly with zero scroll) */
static double compact_row(double y, int hot_id, const char *k, const char *v) {
	double rh = 62;
	text_box(SEMI, 10.5, MARGIN, y, 300, rh, LEFT, BLACK, k);
	char vv[120];
	snprintf(vv, sizeof(vv), "%s", v);
	fit_text(vv, sizeof(vv), SANS, 10, DW - 2 * MARGIN - 340);
	text_box(SANS, 10, MARGIN + 300, y, DW - 2 * MARGIN - 332, rh, RIGHT, DARK, vv);
	text_box(SEMI, 12, DW - MARGIN - 26, y, 26, rh, RIGHT, BLACK, "\xe2\x80\xba");
	hot(hot_id, MARGIN - 12, y + 2, DW - 2 * MARGIN + 24, rh - 4, 14);
	hline(MARGIN, DW - MARGIN, y + rh, 1.5, LIGHT);
	return y + rh + 2;
}
static double compact_section(double y, const char *t) {
	text_box(SEMI, 9, MARGIN, y + 14, DW - 2 * MARGIN, 34, LEFT, DARK, t);
	hline(MARGIN, DW - MARGIN, y + 50, 1.5, LIGHT);
	return y + 52;
}

enum { HOT_MODE0 = 10, HOT_PWR_SW = 20, HOT_GEST0 = 30 };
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
	text_box(SANS, 9.5, MARGIN, y, DW - 2 * MARGIN, 36, LEFT, DARK,
		 "Top and lower follow rotation. Tap any row to change.");
	y += 32;
	y = compact_section(y, "POWER BUTTON");
	y = setting_switch(y, HOT_PWR_SW, "Power button shortcuts",
			   button_mode() == BUTTON_MENU ? "On: opens Shortcuts; two presses sleep" : "Off: a press sleeps directly",
			   button_mode() == BUTTON_MENU);
	y = compact_section(y, "PAGE BUTTONS");
	for (int g = G_TOP_HOLD; g <= G_BOT_DBL; g++)
		y = compact_row(y, HOT_GEST0 + g, GESTS[g].label, act_name(g, gest_get(g)));
	y = compact_section(y, "AUDIO PLAYBACK");
	for (int g = G_AUD_TOP; g <= G_AUD_BOT_DBL; g++)
		y = compact_row(y, HOT_GEST0 + g, GESTS[g].label, act_name(g, gest_get(g)));
	text_wrap(SANS, 9, MARGIN, y + 12, DW - 2 * MARGIN, 2, 0, LEFT, GRAY,
		  "Hold (~0.5 s) works anywhere. Audio controls apply in Podcasts, Audiobooks, Music, and Read Along.");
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
	if (e->hot >= HOT_GEST0 && e->hot < HOT_GEST0 + NGEST) {
		pick_g = e->hot - HOT_GEST0;
		push(&button_pick_screen);
		return;
	}
}
Screen button_screen = {.name = "button", .draw = bt_draw, .event = bt_event};
