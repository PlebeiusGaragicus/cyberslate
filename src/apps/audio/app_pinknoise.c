/*
 * app_pinknoise.c — Pink Noise (2026-11-14, the user: "a Pink Noise app that includes ambient background noise like
 * rain, fireplace, pink/brown/white/green … birds… ocean… coffee shop, etc. We can even mix and match and set levels
 * for each and have multiple … Sleep timer … Same power button to pseudo sleep it trick"): `rossini pinknoise`, a tile
 * in Apps.
 *
 * The sounds are noise_synth.c's, made as they play by rossini-noise (pinknoise_cmd, rossini_noise.c), a child with
 * pipes: `mix ID:LEVEL …`, `gain`, `play`, `pause`, `click`; it says `out 0|1` (the headphones) and `button N` (theirs).
 * Only while the app is open, as Audiobooks: leaving it stops the sound.
 *
 * The screen: the sixteen sounds in a 4 × 4 grid (a tap adds one to the mix, playing, or takes it out; black: in the
 * mix), the mix under it (up to NS_MAX_ON, each its level as ten steps, a tap sets it, ✕ takes it out; Mixes › beside
 * its name: the built-in ones, NS_PRESETS, and up to MAXSAVED of one's own: Save this mix; a saved one deleted with two
 * taps), and along the bottom the volume, ⏯ and the sleep timer. The header: Playback Dimming (the players' light control).
 * The mix, its name, the volume and Dimming are kept in config/pinknoise.conf; saved mixes in config/pinknoise-mixes.txt
 * (NAME\tid:level,…).
 *
 * The sleep timer: Off · 15 · 30 · 45 min · 1 · 2 · 4 · 8 hours; the last 30 s fade out, then it pauses and the Kindle
 * sleeps (the sleep screen closed first, so the wake shows the mix). It counts in the program's tick (pinknoise_tick,
 * Apps' row): the control center over it doesn't stop it.
 *
 * The sleep screen, as the players' (the user: "same power button to pseudo sleep it trick"): while it plays the power
 * button is ours (pinknoise_powerkey; the LOCK tab over the button) and a tap of it opens pn_doze_screen: three small
 * buttons along the top (volume −, ⏯, volume +), the mix's sounds drawn large, its name, the WAKE tab; the light off.
 * Power there: back to the mix, playing or paused. Paused outside it, the button is powerd's: the Kindle really sleeps.
 */
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "cfg.h"
#include "helper.h"
#include "noise_synth.h"
#include "player_ui.h"
#include "rossini.h"

const char *pinknoise_cmd;            /* rossini-noise (set by rossini); NULL: the screens draw, nothing plays */
void (*pinknoise_powerkey)(int on);   /* the power button taken from powerd (1) or given back (0); NULL: never */
Screen pinknoise_screen, pn_mixes_screen, pn_timer_screen, pn_doze_screen, pn_out_screen;

/* ---- the 0–100 grid the icons are drawn on -------------------------------------------------------------------- */
static double gs_, gx_, gy_;
static void g0(double cx, double cy, double s) { gs_ = s / 100, gx_ = cx - s / 2, gy_ = cy - s / 2; }
#define GX(v) (gx_ + (v) * gs_)
#define GY(v) (gy_ + (v) * gs_)
#define GS(v) ((v) * gs_)
static void gL(double x0, double y0, double x1, double y1, double t, int g) { line(GX(x0), GY(y0), GX(x1), GY(y1), GS(t), g); }
static void gD(double x, double y, double r, int g) { disc(GX(x), GY(y), GS(r), g); }
static void gRR(double x, double y, double w, double h, double r, int g) { round_rect(GX(x), GY(y), GS(w), GS(h), GS(r), g); }
static void gP(const double *p, int n, int g) {
	double q[2 * 24];
	for (int i = 0; i < n && i < 24; i++) q[2 * i] = GX(p[2 * i]), q[2 * i + 1] = GY(p[2 * i + 1]);
	polygon(q, n < 24 ? n : 24, g);
}
static void gwave(double x0, double x1, double y, double amp, double cycles, double ph, double t, int g) {   /* a sine line */
	double px0 = 0, py0 = 0;
	for (int i = 0; i <= 24; i++) {
		double x = x0 + (x1 - x0) * i / 24, yy = y + amp * sin(2 * M_PI * (cycles * i / 24 + ph));
		if (i) gL(px0, py0, x, yy, t, g);
		px0 = x, py0 = yy;
	}
}
static void gzig(const double *ys, int n, double amp, double t, int g) {   /* a jagged line across, YS in -1…1 */
	for (int i = 1; i < n; i++)
		gL(12 + 76.0 * (i - 1) / (n - 1), 50 + amp * ys[i - 1], 12 + 76.0 * i / (n - 1), 50 + amp * ys[i], t, g);
}
static void cloud(double dy, int g) {
	gD(36, 40 + dy, 13, g), gD(54, 33 + dy, 17, g), gD(70, 43 + dy, 11, g);
	gRR(22, 38 + dy, 58, 17, 8.5, g);
}
/* each sound's picture, in G (INK: what's under it, for the cut-outs) */
static void sound_icon(int k, double cx, double cy, double s, int g) {
	int ink = g == WHITE ? BLACK : WHITE;
	g0(cx, cy, s);
	switch (k) {
	case NS_WHITE: {
		static const double Y[] = {0.2, -0.9, 0.7, -0.4, 1.0, -0.8, 0.3, -1.0, 0.8, -0.3, 0.9, -0.6, 0.5, -0.9, 0.6, -0.2, 1.0, -0.7, 0.4, -0.95, 0.75, -0.5, 0.85, -0.1};
		gzig(Y, 24, 26, 3.2, g);
		break;
	}
	case NS_PINK: {
		static const double Y[] = {0, 0.7, -0.5, 0.95, -0.3, 0.4, -0.9, 0.6, -0.6, 1.0, -0.4, 0.2, -0.8, 0.1};
		gzig(Y, 14, 28, 4.5, g);
		break;
	}
	case NS_BROWN: gwave(12, 88, 50, 22, 1.25, 0, 6, g); break;
	case NS_GREEN:   /* a wave inside a bell: the middle band */
		for (int i = 0; i < 24; i++) {
			double x0 = 12 + 76.0 * i / 24, x1 = 12 + 76.0 * (i + 1) / 24;
			double e0 = exp(-pow((x0 - 50) / 20, 2)), e1 = exp(-pow((x1 - 50) / 20, 2));
			gL(x0, 50 + 30 * e0 * sin(i * 0.9), x1, 50 + 30 * e1 * sin((i + 1) * 0.9), 4.5, g);
		}
		break;
	case NS_RAIN:
		cloud(-4, g);
		for (int i = 0; i < 3; i++) gL(34 + 16 * i, 66, 29 + 16 * i, 80, 5, g);
		gL(42, 84, 39, 92, 5, g), gL(58, 84, 55, 92, 5, g);
		break;
	case NS_THUNDER: {
		cloud(-10, g);
		double bolt[] = {52, 46, 38, 70, 50, 70, 42, 94, 66, 62, 54, 62, 62, 46};
		gP(bolt, 7, g);
		break;
	}
	case NS_OCEAN:   /* a breaking wave over the sea */
		arc(GX(46), GY(58), GS(24), GS(9), 170, 400, g);
		arc(GX(52), GY(54), GS(10), GS(5), 200, 390, g);
		gwave(8, 92, 84, 4, 2, 0.25, 5, g);
		break;
	case NS_STREAM:
		for (int i = 0; i < 3; i++) gwave(12 + i * 4, 88 - (2 - i) * 4, 34 + i * 16, 5, 1.6, i * 0.3, 4.5, g);
		gD(30, 80, 6, g), gD(46, 82, 4.5, g), gD(70, 80, 7, g);   /* (stones) */
		break;
	case NS_FIRE: {
		double fl[] = {50, 10, 63, 30, 72, 48, 71, 63, 63, 74, 50, 79, 37, 74, 29, 63, 28, 49, 35, 36, 42, 44, 43, 27};
		gP(fl, 12, g);
		double in[] = {50, 46, 58, 58, 58, 68, 50, 74, 42, 68, 42, 58};
		gP(in, 6, ink);
		gL(24, 92, 76, 82, 7, g), gL(24, 82, 76, 92, 7, g);
		break;
	}
	case NS_WIND:
		gL(12, 40, 64, 40, 5, g), arc(GX(64), GY(31), GS(9), GS(5), 180, 450, g);
		gL(22, 58, 80, 58, 5, g), arc(GX(80), GY(49), GS(9), GS(5), 180, 450, g);
		gL(12, 76, 58, 76, 5, g), arc(GX(58), GY(85), GS(9), GS(5), -90, 180, g);
		break;
	case NS_FAN:
		ring(GX(50), GY(42), GS(34), GS(3.5), g);
		for (int i = 0; i < 3; i++) {
			double a = (i * 120 - 90) * M_PI / 180;
			line(GX(50 + 9 * cos(a)), GY(42 + 9 * sin(a)), GX(50 + 22 * cos(a + 0.35)), GY(42 + 22 * sin(a + 0.35)), GS(15), g);
		}
		gD(50, 42, 6, ink), gD(50, 42, 3.5, g);
		gL(50, 76, 50, 88, 5, g), gRR(32, 87, 36, 7, 3.5, g);
		break;
	case NS_TRAIN:
		gRR(26, 10, 48, 62, 10, g);
		gRR(32, 18, 36, 22, 4, ink);
		gD(37, 56, 4.5, ink), gD(63, 56, 4.5, ink);
		gRR(36, 46, 28, 3, 1.5, ink);
		gL(36, 74, 24, 94, 4.5, g), gL(64, 74, 76, 94, 4.5, g);
		gL(31, 82, 69, 82, 3.5, g), gL(27, 89, 73, 89, 3.5, g);
		break;
	case NS_CRICKETS: {
		double body[] = {16, 60, 26, 50, 58, 45, 74, 50, 70, 60, 34, 64};
		gP(body, 6, g);
		gD(78, 50, 7.5, g);
		gL(82, 45, 94, 18, 2.5, g), gL(79, 44, 70, 14, 2.5, g);
		gL(46, 50, 34, 28, 4.5, g), gL(34, 28, 24, 74, 4, g);   /* (the hind leg, its knee high) */
		gL(66, 58, 74, 72, 3.5, g), gL(58, 60, 58, 74, 3.5, g);
		break;
	}
	case NS_BIRDS: {
		gD(46, 54, 17, g), gD(63, 39, 11, g);
		double beak[] = {72, 35, 85, 39, 72, 43};
		gP(beak, 3, g);
		double tail[] = {32, 56, 10, 44, 16, 64};
		gP(tail, 3, g);
		gD(65, 37, 2.4, ink);
		gL(46, 70, 44, 78, 3, g), gL(53, 69, 53, 77, 3, g);
		gL(16, 79, 86, 75, 4, g);
		break;
	}
	case NS_CAFE:
		gRR(22, 42, 44, 36, 9, g);
		ring(GX(69), GY(57), GS(9), GS(5), g);
		gRR(14, 80, 66, 7, 3.5, g);
		for (int i = 0; i < 3; i++) {
			double x = 32 + 12 * i;
			for (int j = 0; j < 6; j++)
				gL(x + 3 * sin(j * 1.1 + i), 14 + j * 4, x + 3 * sin((j + 1) * 1.1 + i), 18 + j * 4, 3.5, g);
		}
		break;
	case NS_PURR: {
		double e1[] = {24, 44, 28, 12, 47, 32}, e2[] = {76, 44, 72, 12, 53, 32};
		gP(e1, 3, g), gP(e2, 3, g);
		gD(50, 56, 27, g);
		arc(GX(39), GY(56), GS(6), GS(3), 180, 360, ink), arc(GX(61), GY(56), GS(6), GS(3), 180, 360, ink);
		double nose[] = {45, 64, 55, 64, 50, 70};
		gP(nose, 3, ink);
		gL(23, 62, 4, 57, 2.5, g), gL(24, 69, 5, 72, 2.5, g), gL(77, 62, 96, 57, 2.5, g), gL(76, 69, 95, 72, 2.5, g);
		break;
	}
	}
}
/* Apps' tile: a crescent moon and three waves going out from it */
void icon_pinknoise(double cx, double cy, double s, int g) {
	int ink = g == WHITE ? BLACK : WHITE;
	g0(cx, cy, s);
	gD(38, 50, 27, g), gD(50, 40, 23, ink);
	for (int i = 0; i < 3; i++) arc(GX(44), GY(52), GS(30 + i * 11), GS(5), -38 + i * 4, 38 - i * 4, g);
	gD(62, 22, 2.6, g), gD(24, 80, 2, g);   /* (two stars) */
}

/* ---- the mix and the settings ----------------------------------------------------------------------------------- */
typedef struct { int n, k[NS_MAX_ON], lv[NS_MAX_ON]; } Mix;
static Mix mx;
static char mix_name[64];   /* the built-in or saved mix it came from ("" changed by hand) */
static int vol = 70, dim;
#define MAXSAVED 4
static struct { char name[64]; Mix m; } saved[MAXSAVED];
static int nsaved;

static void conf_path(char *p, size_t n) { cfg_path(p, n, "pinknoise.conf"); }
static void mixes_path(char *p, size_t n) { cfg_path(p, n, "pinknoise-mixes.txt"); }
static void mix_parse(Mix *m, const char *s) {   /* "id:level,id:level" */
	memset(m, 0, sizeof(*m));
	char b[256];
	snprintf(b, sizeof(b), "%s", s);
	for (char *save = NULL, *t = strtok_r(b, ", ", &save); t && m->n < NS_MAX_ON; t = strtok_r(NULL, ", ", &save)) {
		char *c = strchr(t, ':');
		int lv = c ? atoi(c + 1) : 50;
		if (c) *c = 0;
		int k = ns_find(t), dup = 0;
		for (int i = 0; i < m->n; i++) dup |= m->k[i] == k;
		if (k < 0 || dup) continue;
		m->k[m->n] = k, m->lv[m->n++] = lv < 10 ? 10 : lv > 100 ? 100 : lv;
	}
}
static void mix_str(const Mix *m, char *o, size_t n) {
	size_t at = 0;
	o[0] = 0;
	for (int i = 0; i < m->n && at + 24 < n; i++) at += (size_t)snprintf(o + at, n - at, "%s%s:%d", i ? "," : "", ns_sounds[m->k[i]].id, m->lv[i]);
}
static int mix_same(const Mix *a, const Mix *b) {   /* the same sounds at the same levels (in any order) */
	if (a->n != b->n) return 0;
	for (int i = 0; i < a->n; i++) {
		int ok = 0;
		for (int j = 0; j < b->n; j++) ok |= a->k[i] == b->k[j] && a->lv[i] == b->lv[j];
		if (!ok) return 0;
	}
	return 1;
}
static int mix_has(const Mix *m, int k) {
	for (int i = 0; i < m->n; i++)
		if (m->k[i] == k) return i;
	return -1;
}
static void mix_title(const Mix *m, const char *name, char *o, size_t n) {   /* its name, or its sounds: "Rain + Fireplace" */
	if (name && name[0]) { snprintf(o, n, "%s", name); return; }
	size_t at = 0;
	o[0] = 0;
	for (int i = 0; i < m->n && at + 20 < n; i++) at += (size_t)snprintf(o + at, n - at, "%s%s", i ? " + " : "", ns_sounds[m->k[i]].name);
	if (!m->n) snprintf(o, n, "Nothing in the mix");
}
static void save_conf(void) {
	char p[600], s[256];
	conf_path(p, sizeof(p));
	mix_str(&mx, s, sizeof(s));
	cfg_set(p, "mix", s);
	cfg_set(p, "name", mix_name);
	cfg_seti(p, "vol", vol);
	cfg_seti(p, "dim", dim);
}
static void load_conf(void) {
	char p[600], s[256];
	conf_path(p, sizeof(p));
	memset(&mx, 0, sizeof(mx));
	if (cfg_get(p, "mix", s, sizeof(s))) mix_parse(&mx, s);
	if (!cfg_get(p, "name", mix_name, sizeof(mix_name))) mix_name[0] = 0;
	vol = (int)cfg_int(p, "vol", 70), dim = (int)cfg_int(p, "dim", 0) != 0;
	vol = vol < 0 ? 0 : vol > 100 ? 100 : vol;
	if (getenv("KAPPS_PREVIEW") && getenv("KAPPS_PN_MIX")) mix_parse(&mx, getenv("KAPPS_PN_MIX")), mix_name[0] = 0;   /* (the shots) */
}
static void mixes_load(void) {
	char p[600], b[4096];
	mixes_path(p, sizeof(p));
	nsaved = 0;
	if (read_file(p, b, sizeof(b)) <= 0) return;
	for (char *save = NULL, *l = strtok_r(b, "\n", &save); l && nsaved < MAXSAVED; l = strtok_r(NULL, "\n", &save)) {
		char *tab = strchr(l, '\t');
		if (!tab) continue;
		*tab = 0;
		snprintf(saved[nsaved].name, sizeof(saved[0].name), "%s", l);
		mix_parse(&saved[nsaved].m, tab + 1);
		if (saved[nsaved].m.n) nsaved++;
	}
}
static void mixes_save(void) {
	char p[600], b[4096], s[256];
	size_t at = 0;
	b[0] = 0;
	for (int i = 0; i < nsaved; i++) {
		mix_str(&saved[i].m, s, sizeof(s));
		at += (size_t)snprintf(b + at, sizeof(b) - at, "%s\t%s\n", saved[i].name, s);
	}
	mixes_path(p, sizeof(p));
	if (nsaved) write_file(p, b);
	else remove(p);
}

/* ---- the sound (rossini-noise) ----------------------------------------------------------------------------------- */
static Helper hp = HELPER_INIT;
static int pn_open;          /* the app's screen is up (entered, not left) */
static int playing;          /* 1 playing, 0 not */
static int out_state = -1, out_want, out_lost;   /* the headphones: -1 not known, 0 none, 1 connected */
static double out_asked;
static char note[120];
static double note_until;
static int dozing, pk_held, kindle_sleeping;
static double pk_tap_at;
static double sleep_at;      /* the sleep timer: when (now_ms), 0 off */
static int sleep_min;        /* … the choice shown (0 off) */
static int fading;           /* its last 30 s: the gain going down */
static int light_saved = -1;
#define FADE_MS 30000.0
static float vol_gain(void) { return player_vol_gain(vol); }   /* (squared, as the players'; full when the pill sets the headset's own) */
static void say(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
static void say(const char *fmt, ...) {
	if (!helper_running(&hp)) return;
	char b[600];
	va_list ap;
	va_start(ap, fmt);
	vsnprintf(b, sizeof(b), fmt, ap);
	va_end(ap);
	helper_sendf(&hp, "%s", b);
}
static void set_note(const char *s) { snprintf(note, sizeof(note), "%s", s), note_until = now_ms() + 4000; }
static void pn_redraw(void);
static void out_card(int lost);
static void powerkey_sync_(int force) {   /* the button: ours while it plays (or its sleep screen is up), else powerd's */
	int want = pn_open && (playing || dozing) && !kindle_sleeping;
	if (!pinknoise_powerkey || want == pk_held) return;
	if (!want && !force && now_ms() - pk_tap_at < 2000) return;   /* (a tick gives it back) */
	pk_held = want;
	pinknoise_powerkey(want);
}
static void light_sync(void) {   /* Playback Dimming: slowly down to 1 while it plays with the mix in front */
	if (dozing) return;
	player_light_hold(dim && playing && pn_open && top_base() == &pinknoise_screen, &light_saved, "pinknoise");
}
static void send_mix(void) {
	char b[300];
	size_t at = 0;
	b[0] = 0;
	for (int i = 0; i < mx.n; i++) at += (size_t)snprintf(b + at, sizeof(b) - at, " %s:%d", ns_sounds[mx.k[i]].id, mx.lv[i]);
	say("mix%s", b);
}
static void hp_poll(void);
static int hp_spawn(void) {
	if (helper_running(&hp)) return 1;
	if (!pinknoise_cmd) return 0;
	char *const av[] = {(char *)pinknoise_cmd, NULL};
	if (!helper_start(&hp, av, NULL)) return 0;
	helper_watch(&hp, hp_poll);
	out_state = -1;
	logm("pinknoise: %s started (pid %d)", pinknoise_cmd, (int)hp.pid);
	say("gain %.4f", vol_gain());
	send_mix();
	return 1;
}
static void hp_kill(void) {
	if (helper_running(&hp)) say("quit");
	helper_stop(&hp);
	out_state = -1;
}
static void pn_play(int on) {   /* (the mix must have something in it to play) */
	if (on && !mx.n) { set_note("Tap a sound to start"); return; }
	if (on && out_state == 0) { out_want = 1, out_card(0); return; }   /* (nothing to hear it with) */
	if (on) {
		audio_claim("pinknoise", AUDIO_PINKNOISE);
		if (!hp_spawn()) { set_note(pinknoise_cmd ? "The sound didn't start" : "No sound on this Kindle"); playing = 0; return; }
		if (fading) fading = 0;
		say("gain %.4f", vol_gain());
		say("play");
		if (!playing) logm("pinknoise: playing %d sound%s", mx.n, mx.n == 1 ? "" : "s");
		playing = 1, kindle_sleeping = 0;
	} else if (playing) {
		say("pause");
		playing = 0;
		if (fading) fading = 0, say("gain %.4f", vol_gain());
		logm("pinknoise: paused");
	}
	light_sync();
	powerkey_sync_(0);
}
static void pn_toggle(void) { pn_play(!playing); }
/* (rossini.h, 2026-11-28) a call or a recording: the sound stops and its program ends (its audio stream with it) */
void pinknoise_release(void) {
	if (!helper_running(&hp)) return;
	logm("pinknoise: let go of the audio (a call or a recording)");
	pn_play(0);
	hp_kill();
	light_sync();
	powerkey_sync_(1);
}
static void pn_toggle_tap(void) {   /* (a tap on the screen's ⏯: its click, as the players') */
	int was = playing;
	pn_toggle();
	if (helper_running(&hp)) say("click %s", was ? "pause" : "play");
}
static void mix_changed(void) {   /* (by hand) */
	mix_name[0] = 0;
	save_conf();
	send_mix();
	if (!mx.n && playing) pn_play(0);
}
static void vol_step(int d) {
	if (!player_vol_step(&vol, d)) return;   /* (the headset's own was stepped: player_ui.h) */
	save_conf();
	if (!fading) say("gain %.4f", vol_gain());
	logm("pinknoise: volume %d", vol);
}
static void mix_apply(const Mix *m, const char *name) {   /* a built-in or saved mix: in place of this one, playing */
	mx = *m;
	snprintf(mix_name, sizeof(mix_name), "%s", name ? name : "");
	save_conf();
	send_mix();
	logm("pinknoise: the mix %s", name ? name : "");
	pn_play(1);
}
/* (rossini.h) the Kindle is about to sleep, whoever asked (awake.c's awake_sleep): the sleep screen closed, the button
 * given back first (the press that follows is powerd's) */
void pinknoise_sleep_prep(void) {
	if (!pn_open && !dozing && !pk_held) return;
	kindle_sleeping = 1;
	while (top() && top() != &pn_doze_screen && top() != &pinknoise_screen && top()->overlay) pop();
	if (top() == &pn_doze_screen) pop();
	powerkey_sync_(1);
}
static void sleep_kindle(const char *why) { awake_sleep("pinknoise", why); }   /* (the timer's end, a press paused) */
static void hp_line(char *l) {
	if (!strncmp(l, "out ", 4)) {
		int on = l[4] == '1', was = out_state;
		out_state = on;
		logm("pinknoise: headphones %s%s", on ? "connected: " : "not connected", on ? l + 6 : "");
		if (!on) {
			if (!playing) return;
			pn_play(0);
			out_want = was != 1;
			pn_redraw();
			out_card(was == 1);
			return;
		}
		int want = out_want;
		out_want = 0, out_asked = 0;
		if (top() == &pn_out_screen) pop();
		if (want && !playing) pn_play(1);
		pn_redraw();
		return;
	}
	if (!strncmp(l, "button ", 7)) {   /* the headphones' Play toggles, Pause and Stop pause */
		int c = atoi(l + 7);
		if (!rossini_awake()) { logm("pinknoise: headphone button %d: the Kindle sleeps: nothing", c); return; }
		logm("pinknoise: headphone button %d", c);
		if (c == 0) pn_toggle();
		else if (c == 1 || c == 2) pn_play(0);
		pn_redraw();
		return;
	}
	if (!strncmp(l, "err ", 4)) {
		logm("pinknoise: rossini-noise: %s", l + 4);
		const char *m = strchr(l + 4, ' ');
		set_note(m ? m + 1 : l + 4);
		pn_redraw();
		return;
	}
	if (!strcmp(l, "ready")) logm("pinknoise: rossini-noise is ready");
}
static void hp_poll(void) {
	if (helper_poll(&hp, hp_line) < 0) {
		logm("pinknoise: rossini-noise ended");
		helper_stop(&hp);
		out_state = -1;
		if (playing) playing = 0, set_note("The sound stopped"), pn_redraw();
		powerkey_sync_(0);
	}
}
/* (Apps' row tick: each second, whatever is in front) the sleep timer, the button, the light */
void pinknoise_tick(void) {
	if (!pn_open) return;
	if (sleep_at > 0 && playing) {
		double left = sleep_at - now_ms();
		if (left <= 0) {
			logm("pinknoise: sleep timer: over");
			sleep_at = 0, sleep_min = 0, fading = 0;
			pn_play(0);
			say("gain %.4f", vol_gain());   /* (the fade undone, for the next Play) */
			sleep_kindle("the sleep timer");
			return;
		}
		if (left < FADE_MS) fading = 1, say("gain %.4f", vol_gain() * left / FADE_MS);
	}
	powerkey_sync_(0);   /* (playing holds the Kindle awake: awake.c reads pinknoise_playing) */
	light_sync();
}
int pinknoise_hears_buttons(void) { return helper_running(&hp); }
int pinknoise_dozing(void) { return dozing; }    /* (rossini.h: awake.c's Auto Sleep) */
int pinknoise_playing(void) { return playing; }   /* (rossini.h: awake.c's "playing") */
/* rossini's `powerkey` line while the button is ours */
void pinknoise_power_key(void) {
	if (!pk_held) { logm("pinknoise: power button: not ours now"); return; }
	pk_tap_at = now_ms();
	if (dozing) {   /* the sleep screen: always back to the mix */
		if (top() != &pn_doze_screen) return;
		logm("pinknoise: power button: back to the mix%s", playing ? "" : " (paused)");
		pop();
		redraw(RD_FLASH);
		return;
	}
	if (!playing) { sleep_kindle("the power button, paused"); return; }
	logm("pinknoise: power button: the sleep screen");
	while (top() && top()->overlay) pop();
	if (top() != &pinknoise_screen) return;
	push(&pn_doze_screen);
	redraw(RD_FLASH);
}

/* ---- the screen ------------------------------------------------------------------------------------------------- */
#define G_Y (HEADER_H + 10)       /* the grid */
#define G_CW ((DW - 2 * MARGIN) / 4)
#define G_TW (G_CW - 14)
#define G_TH 100.0
#define G_RP 110.0
#define MIX_Y (G_Y + 4 * G_RP + 6)   /* "Your mix" */
#define MIX_ROW0 (MIX_Y + 44)
#define MIX_RH 54.0
#define CTRL_Y (MIX_ROW0 + NS_MAX_ON * MIX_RH + 52)   /* the bottom row's middle */
#define SEG_X0 (MARGIN + 196)
#define SEG_X1 (DW - MARGIN - 64)
enum { HOT_TILE0 = 1, HOT_SEG0 = 100, HOT_RM0 = 200, HOT_PLAY = 300, HOT_VDOWN, HOT_VUP, HOT_TIMER, HOT_MIXES, HOT_DIM, HOT_AUTO };
static void tile(int k, double x, double y, int on, int full) {
	if (on) round_rect(x, y, G_TW, G_TH, 18, BLACK);
	else round_frame(x, y, G_TW, G_TH, 18, 2.5, full ? LIGHT : BLACK);
	int g = on ? WHITE : full ? GRAY : BLACK;
	sound_icon(k, x + G_TW / 2, y + 38, 62, g);
	text_box(SEMI, 9.5, x + 4, y + 70, G_TW - 8, 26, CENTRE, g, ns_sounds[k].name);
	hot(HOT_TILE0 + k, x, y, G_TW, G_TH, 18);
}
static void level_bar(int row, double y, int lv) {   /* ten steps; a tap on one sets the level there */
	double w = (SEG_X1 - SEG_X0) / 10, h = 30;
	for (int i = 0; i < 10; i++) {
		double x = SEG_X0 + i * w, bh = 12 + h * 0.6 * i / 9;
		int lit = i < lv / 10;
		round_rect(x + 3, y + MIX_RH / 2 + 15 - bh, w - 6, bh, 3, lit ? BLACK : LIGHT);
		hot_plain(HOT_SEG0 + row * 10 + i, x, y, w, MIX_RH);
	}
}
static void timer_label(char *o, size_t n) {
	if (sleep_at > 0) {
		int m = (int)ceil((sleep_at - now_ms()) / 60000.0);
		if (m < 1) m = 1;
		if (m >= 60) snprintf(o, n, "%d:%02d left", m / 60, m % 60);
		else snprintf(o, n, "%d min left", m);
	} else snprintf(o, n, "Sleep timer");
}
static void moon(double cx, double cy, double r, int g, int bg) { icon_moon(cx, cy, r, g, bg); }
static void pn_draw(void) {
	clear_screen(WHITE);
	header_n("", NULL, 0);
	double dim_x = player_dim_button(dim, HOT_DIM);
	double auto_x = player_auto_button(HOT_AUTO, dim_x);   /* (Auto Sleep beside it: player_ui.h) */
	player_header_title("Pink Noise", auto_x);
	/* the grid */
	int full = mx.n >= NS_MAX_ON;
	for (int k = 0; k < NS_N; k++) {
		double x = MARGIN + (k % 4) * G_CW + 7, y = G_Y + (k / 4) * G_RP;
		int on = mix_has(&mx, k) >= 0;
		tile(k, x, y, on, full && !on);
	}
	/* the mix */
	char t[120];
	if (note_until > now_ms()) text_box(SEMI, 11, MARGIN, MIX_Y, DW - 2 * MARGIN, 40, LEFT, BLACK, note);
	else {
		mix_title(&mx, mix_name[0] ? mix_name : "Your mix", t, sizeof(t));
		text_box(SEMI, 11, MARGIN, MIX_Y, DW - 2 * MARGIN - 170, 40, LEFT, BLACK, mx.n ? t : "Your mix");
	}
	double mw = 140, mxx = DW - MARGIN - mw;   /* Mixes: the built-in ones and one's own */
	round_frame(mxx, MIX_Y - 2, mw, 40, 20, 2.5, BLACK);
	text_box(SEMI, 10, mxx, MIX_Y - 2, mw - 18, 40, CENTRE, BLACK, "Mixes");
	line(mxx + mw - 30, MIX_Y + 12, mxx + mw - 23, MIX_Y + 18, 2.5, BLACK), line(mxx + mw - 23, MIX_Y + 18, mxx + mw - 30, MIX_Y + 24, 2.5, BLACK);
	hot(HOT_MIXES, mxx, MIX_Y - 8, mw, 52, 20);
	hline(MARGIN, DW - MARGIN, MIX_Y + 40, 1.5, LIGHT);
	if (!mx.n) {
		text_box(SANS, 10.5, MARGIN, MIX_ROW0 + 60, DW - 2 * MARGIN, 40, CENTRE, DARK, "Tap sounds above to mix them, up to five at once.");
		text_box(SANS, 10.5, MARGIN, MIX_ROW0 + 104, DW - 2 * MARGIN, 40, CENTRE, DARK, "Or pick one from Mixes, just above.");
	}
	for (int i = 0; i < mx.n; i++) {
		double y = MIX_ROW0 + i * MIX_RH;
		sound_icon(mx.k[i], MARGIN + 22, y + MIX_RH / 2, 40, BLACK);
		text_box(SEMI, 10.5, MARGIN + 52, y, SEG_X0 - MARGIN - 60, MIX_RH, LEFT, BLACK, ns_sounds[mx.k[i]].name);
		level_bar(i, y, mx.lv[i]);
		double cx = DW - MARGIN - 24, cy = y + MIX_RH / 2;   /* ✕: out of the mix */
		ring(cx, cy, 18, 2.5, BLACK);
		line(cx - 7, cy - 7, cx + 7, cy + 7, 3, BLACK), line(cx - 7, cy + 7, cx + 7, cy - 7, 3, BLACK);
		hot(HOT_RM0 + i, cx - 26, y + 2, 52, MIX_RH - 4, 26);
	}
	/* the volume, ⏯, the sleep timer */
	double pw = 230, ry = CTRL_Y;
	player_volume(ry, pw, player_vol_now(vol), HOT_VDOWN, HOT_VUP);
	disc(DW / 2, ry, 44, mx.n ? BLACK : LIGHT);
	if (playing) round_rect(DW / 2 - 15, ry - 17, 11, 34, 2, WHITE), round_rect(DW / 2 + 4, ry - 17, 11, 34, 2, WHITE);
	else player_tri(DW / 2 - 12, ry, 36, 1, WHITE);
	hot(HOT_PLAY, DW / 2 - 52, ry - 52, 104, 104, 52);
	double tw = 252, tx = DW - MARGIN - tw, hh = PLAYER_ROW_H;
	if (sleep_at > 0) round_rect(tx, ry - hh / 2, tw, hh, hh / 2, BLACK);
	else round_frame(tx, ry - hh / 2, tw, hh, hh / 2, 2.5, BLACK);
	int tg = sleep_at > 0 ? WHITE : BLACK;
	moon(tx + 36, ry, 15, tg, sleep_at > 0 ? BLACK : WHITE);
	timer_label(t, sizeof(t));
	text_box(SEMI, 10, tx + 58, ry - hh / 2, tw - 70, hh, LEFT, tg, t);
	hot(HOT_TIMER, tx, ry - hh / 2, tw, hh, hh / 2);
	if (playing && pinknoise_powerkey) player_power_tab("LOCK");   /* (the power button: the sleep screen now) */
}
static void pn_redraw(void) {
	Screen *t = top();
	if (t == &pn_doze_screen) { if (!redraw_pending()) pn_doze_screen.draw(), present(RD_FAST); return; }
	if (t == &pinknoise_screen || (t && t->overlay && top_base() == &pinknoise_screen)) redraw(RD_FAST);
}
static void tile_tap(int k) {
	int i = mix_has(&mx, k);
	if (i >= 0) {   /* in the mix: out of it */
		memmove(&mx.k[i], &mx.k[i + 1], sizeof(int) * (size_t)(mx.n - i - 1));
		memmove(&mx.lv[i], &mx.lv[i + 1], sizeof(int) * (size_t)(mx.n - i - 1));
		mx.n--;
		logm("pinknoise: %s out", ns_sounds[k].id);
		mix_changed();
		return;
	}
	if (mx.n >= NS_MAX_ON) { set_note("Five at once: take one out first"); return; }
	mx.k[mx.n] = k, mx.lv[mx.n++] = 60;
	logm("pinknoise: %s in", ns_sounds[k].id);
	mix_changed();
	if (!playing) pn_play(1);
}
static void pn_event(const Ev *e) {
	if (e->type != EV_TAP) return;
	int h = e->hot;
	if (h == HOT_BACK) { pop(); return; }
	if (h >= HOT_TILE0 && h < HOT_TILE0 + NS_N) tile_tap(h - HOT_TILE0);
	else if (h >= HOT_SEG0 && h < HOT_SEG0 + 10 * NS_MAX_ON) {
		int row = (h - HOT_SEG0) / 10, s = (h - HOT_SEG0) % 10;
		if (row >= mx.n) return;
		mx.lv[row] = (s + 1) * 10;
		mix_changed();
	} else if (h >= HOT_RM0 && h < HOT_RM0 + NS_MAX_ON) {
		if (h - HOT_RM0 < mx.n) tile_tap(mx.k[h - HOT_RM0]);
	} else if (h == HOT_PLAY) pn_toggle_tap();
	else if (h == HOT_VDOWN || h == HOT_VUP) vol_step(h == HOT_VUP ? 1 : -1);
	else if (h == HOT_TIMER) { push(&pn_timer_screen); return; }
	else if (h == HOT_MIXES) { push(&pn_mixes_screen); return; }
	else if (h == HOT_DIM) { dim = !dim, save_conf(), light_sync(); }
	else if (h == HOT_AUTO) player_auto_tap();
	else return;
	redraw(RD_FAST);
}
static void pn_enter(void) {
	load_conf();
	mixes_load();
	pn_open = 1, playing = 0, kindle_sleeping = 0, sleep_at = 0, sleep_min = 0, fading = 0, light_saved = -1;
	note_until = 0;
	logm("pinknoise: open (%d sound%s in the mix)", mx.n, mx.n == 1 ? "" : "s");
	if (getenv("KAPPS_PREVIEW")) {   /* (the shots: as it plays, a timer set) */
		if (getenv("KAPPS_PN_PLAYING")) playing = 1;
		if (getenv("KAPPS_PN_TIMER")) sleep_min = atoi(getenv("KAPPS_PN_TIMER")), sleep_at = now_ms() + sleep_min * 60000.0 - 1000;
	}
}
static void pn_leave(void) {
	if (playing) logm("pinknoise: closed: the sound stops");
	hp_kill();
	playing = 0, pn_open = 0, sleep_at = 0, fading = 0;
	light_sync();
	if (light_saved >= 0) light_saved = -1, light_mode(LIGHT_NORMAL, "pinknoise");
	powerkey_sync_(1);
	save_conf();
}
static void pn_tick(void) {
	static int shown_m = -1;
	int m = sleep_at > 0 ? (int)ceil((sleep_at - now_ms()) / 60000.0) : -1;   /* (the timer's minutes, as they change) */
	if (note_until > 0 && now_ms() >= note_until) note_until = 0, redraw(RD_FAST);
	else if (m != shown_m && !redraw_pending()) redraw(RD_FAST);
	shown_m = m;
}
Screen pinknoise_screen = {.name = "pinknoise", .enter = pn_enter, .leave = pn_leave, .draw = pn_draw, .event = pn_event,
			   .tick = pn_tick};

/* ---- Mixes: the built-in ones, one's own (Save this mix; deleted with two taps) -------------------------------------- */
#define MC_X MARGIN
#define MC_W (DW - 2 * MARGIN)
#define MC_Y (HEADER_H + 10)
#define MC_BH 64.0
enum { HOT_PRE0 = 1, HOT_SAV0 = 40, HOT_DEL0 = 60, HOT_SAVE = 80, HOT_MCARD = 90 };
static double mc_h(void) { return 96 + (NS_NPRESETS / 2) * (MC_BH + 12) + 58 + (nsaved ? nsaved * (MC_BH + 10) : 40) + MC_BH + 40; }
static Rect mc_area(void) { return drect(MC_X - 8, MC_Y - 8, MC_W + 16, mc_h() + 16); }
static void mini_icons(const Mix *m, double x, double cy, int g) {   /* its sounds, small, from X */
	for (int i = 0; i < m->n; i++) sound_icon(m->k[i], x + 15 + i * 32, cy, 28, g);
}
static void mc_draw(void) {
	double h = mc_h(), y = MC_Y;
	card_frame(MC_X, y, MC_W, h);
	hot_plain(HOT_MCARD, MC_X, y, MC_W, h);
	text_box(SEMI, 14, MC_X + 30, y + 16, MC_W - 60, 56, LEFT, BLACK, "Mixes");
	y += 84;
	double bw = (MC_W - 60 - 16) / 2;
	for (int i = 0; i < NS_NPRESETS; i++) {
		Mix m;
		mix_parse(&m, ns_presets[i].mix);
		double bx = MC_X + 30 + (i % 2) * (bw + 16), by = y + (i / 2) * (MC_BH + 12);
		int sel = mix_same(&m, &mx);
		if (sel) round_rect(bx, by, bw, MC_BH, 16, BLACK);
		else round_frame(bx, by, bw, MC_BH, 16, 2.5, BLACK);
		int g = sel ? WHITE : BLACK;
		text_box(SEMI, 10, bx + 16, by + 2, bw - 32, 34, LEFT, g, ns_presets[i].name);
		mini_icons(&m, bx + 12, by + 46, g);
		hot(HOT_PRE0 + i, bx, by, bw, MC_BH, 16);
	}
	y += (NS_NPRESETS / 2) * (MC_BH + 12) + 6;
	text_box(SEMI, 11, MC_X + 30, y, MC_W - 60, 44, LEFT, BLACK, "Your mixes");
	y += 52;
	if (!nsaved) text_box(SANS, 10, MC_X + 30, y, MC_W - 60, 34, LEFT, DARK, "None saved yet.");
	for (int i = 0; i < nsaved; i++) {
		double by = y + i * (MC_BH + 10), dw = 64;
		int sel = mix_same(&saved[i].m, &mx);
		double nw = MC_W - 60 - dw - 12;
		if (sel) round_rect(MC_X + 30, by, nw, MC_BH, 16, BLACK);
		else round_frame(MC_X + 30, by, nw, MC_BH, 16, 2.5, BLACK);
		int g = sel ? WHITE : BLACK;
		char t[80];
		snprintf(t, sizeof(t), "%s", saved[i].name);
		text_box(SEMI, 10, MC_X + 46, by + 2, nw - 32, 34, LEFT, g, t);
		mini_icons(&saved[i].m, MC_X + 42, by + 46, g);
		hot(HOT_SAV0 + i, MC_X + 30, by, nw, MC_BH, 16);
		double dx = MC_X + MC_W - 30 - dw;
		round_frame(dx, by, dw, MC_BH, 16, 2.5, BLACK);
		double cx = dx + dw / 2, cy = by + MC_BH / 2;   /* a bin */
		round_rect(cx - 10, cy - 8, 20, 22, 3, BLACK), fill_rect(cx - 7, cy - 5, 14, 15, WHITE);
		line(cx - 3, cy - 3, cx - 3, cy + 9, 2, BLACK), line(cx + 3, cy - 3, cx + 3, cy + 9, 2, BLACK);
		hline(cx - 14, cx + 14, cy - 12, 3, BLACK), round_rect(cx - 5, cy - 17, 10, 5, 2, BLACK);
		hot(HOT_DEL0 + i, dx, by, dw, MC_BH, 16);
	}
	y += nsaved ? nsaved * (MC_BH + 10) + 8 : 48;
	int dup = 0;
	for (int i = 0; i < nsaved; i++) dup |= mix_same(&saved[i].m, &mx);
	int can = mx.n > 0 && !dup && nsaved < MAXSAVED;
	const char *lab = !mx.n ? "Save this mix" : dup ? "This mix is saved" : nsaved >= MAXSAVED ? "Four saved: delete one first" : "Save this mix";
	if (can) button(HOT_SAVE, MC_X + 30, y, MC_W - 60, MC_BH, lab, 1);
	else {
		round_frame(MC_X + 30, y, MC_W - 60, MC_BH, 16, 2.5, LIGHT);
		text_box(SEMI, 10.5, MC_X + 30, y, MC_W - 60, MC_BH, CENTRE, GRAY, lab);
	}
}
static int pn_del_idx = -1;
static void pn_del_yes(void *ctx) {
	(void)ctx;
	int i = pn_del_idx;
	if (i < 0 || i >= nsaved) return;
	logm("pinknoise: saved mix deleted: %s", saved[i].name);
	memmove(&saved[i], &saved[i + 1], sizeof(saved[0]) * (size_t)(nsaved - i - 1));
	nsaved--;
	mixes_save();
	redraw(RD_FAST);
}
static void mc_event(const Ev *e) {
	if (e->type != EV_TAP) return;
	int h = e->hot;
	if (h >= HOT_DEL0 && h < HOT_DEL0 + nsaved) {
		pn_del_idx = h - HOT_DEL0;
		ui_confirm(e->y, "Delete this mix?", saved[pn_del_idx].name, "Delete", pn_del_yes, NULL);
		return;
	}
	if (h >= HOT_PRE0 && h < HOT_PRE0 + NS_NPRESETS) {
		Mix m;
		mix_parse(&m, ns_presets[h - HOT_PRE0].mix);
		pop();
		mix_apply(&m, ns_presets[h - HOT_PRE0].name);
		redraw(RD_FAST);
	} else if (h >= HOT_SAV0 && h < HOT_SAV0 + nsaved) {
		Mix m = saved[h - HOT_SAV0].m;
		char nm[64];
		snprintf(nm, sizeof(nm), "%s", saved[h - HOT_SAV0].name);
		pop();
		mix_apply(&m, nm);
		redraw(RD_FAST);
	} else if (h == HOT_SAVE) {
		if (nsaved >= MAXSAVED || !mx.n) return;
		saved[nsaved].m = mx;
		mix_title(&mx, NULL, saved[nsaved].name, sizeof(saved[0].name));
		fit_text(saved[nsaved].name, sizeof(saved[0].name), SEMI, 10, MC_W - 60 - 64 - 12 - 32);
		snprintf(mix_name, sizeof(mix_name), "%s", saved[nsaved].name);
		nsaved++;
		mixes_save(), save_conf();
		logm("pinknoise: mix saved: %s", mix_name);
		redraw(RD_FAST);
	} else if (h == HOT_MCARD) {
		return;
	} else pop();   /* (outside the card) */
}
static void mc_enter(void) { mixes_load(); }
Screen pn_mixes_screen = {.name = "pn_mixes", .enter = mc_enter, .draw = mc_draw, .event = mc_event, .overlay = 1, .area = mc_area,
			  .blur = 1};

/* ---- the sleep timer ---------------------------------------------------------------------------------------------- */
#define TC_W (DW - 2 * MARGIN)
#define TC_H 540.0
#define TC_X MARGIN
#define TC_Y (CTRL_Y - 60 - TC_H)
enum { HOT_TC0 = 1, HOT_TCCARD = 20 };
static const int TC_MIN[] = {0, 15, 30, 45, 60, 120, 240, 480};
static const char *TC_LABEL[] = {"Off", "15 min", "30 min", "45 min", "1 hour", "2 hours", "4 hours", "8 hours"};
static Rect tc_area(void) { return drect(TC_X - 8, TC_Y - 8, TC_W + 16, TC_H + 16); }
static void tc_draw(void) {
	card_frame(TC_X, TC_Y, TC_W, TC_H);
	hot_plain(HOT_TCCARD, TC_X, TC_Y, TC_W, TC_H);
	moon(TC_X + 50, TC_Y + 50, 20, BLACK, WHITE);
	text_box(SEMI, 14, TC_X + 90, TC_Y + 20, TC_W - 120, 60, LEFT, BLACK, "Sleep timer");
	char s[96];
	if (sleep_at > 0) {
		char l[40];
		timer_label(l, sizeof(l));
		snprintf(s, sizeof(s), "%s. The last 30 s fade out, then the Kindle sleeps.", l);
	} else snprintf(s, sizeof(s), "The last 30 s fade out, then the Kindle sleeps.");
	text_wrap(SANS, 10, TC_X + 30, TC_Y + 84, TC_W - 60, 2, 0, LEFT, DARK, s);
	double bw = (TC_W - 60 - 16) / 2, bh = 76;
	for (int i = 0; i < 8; i++) {
		double x = TC_X + 30 + (i % 2) * (bw + 16), y = TC_Y + 160 + (i / 2) * (bh + 16);
		button(HOT_TC0 + i, x, y, bw, bh, TC_LABEL[i], TC_MIN[i] == sleep_min);
	}
}
static void tc_event(const Ev *e) {
	if (e->type != EV_TAP) return;
	if (e->hot >= HOT_TC0 && e->hot < HOT_TC0 + 8) {
		int m = TC_MIN[e->hot - HOT_TC0];
		sleep_min = m;
		sleep_at = m > 0 ? now_ms() + m * 60000.0 : 0;
		if (fading) fading = 0, say("gain %.4f", vol_gain());
		logm("pinknoise: sleep timer %s", TC_LABEL[e->hot - HOT_TC0]);
		pop();
		if (m > 0 && !playing && mx.n) pn_play(1);   /* (a timer: for something playing) */
		redraw(RD_FAST);
		return;
	}
	if (e->hot == HOT_TCCARD) return;
	pop();
}
Screen pn_timer_screen = {.name = "pn_timer", .draw = tc_draw, .event = tc_event, .overlay = 1, .area = tc_area, .blur = 1};

/* ---- No headphones (Read Along's card) ------------------------------------------------------------------------------ */
static const OutCard OC = {.who = "pinknoise", .paused = "Paused. This Kindle plays only through Bluetooth headphones.",
			  .waiting = "This Kindle plays only through Bluetooth headphones. The mix plays when they connect.",
			  .lost = &out_lost, .want = &out_want, .asked = &out_asked};
static void out_card(int lost) {
	out_lost = lost;
	out_card_auto(&OC);
	if (top() == &pn_out_screen) { redraw(RD_FAST); return; }
	if (top() == &pinknoise_screen) {
		if (redraw_pending()) redraw_now(RD_FAST);
		push(&pn_out_screen);
	}
}
static Rect oc_area(void) { return out_card_area(); }
static void oc_draw(void) { out_card_draw(&OC); }
static void oc_event(const Ev *e) { out_card_event(&OC, e); }
static void oc_tick(void) {
	static int look = -1;
	int l = out_card_look(&OC);
	if (l != look && look >= 0 && !redraw_pending()) redraw(RD_FAST);
	look = l;
}
Screen pn_out_screen = {.name = "pn_headphones", .draw = oc_draw, .event = oc_event, .overlay = 1, .area = oc_area, .blur = 1,
			.tick = oc_tick};

/* ---- the sleep screen (as the players': power while it plays) ---------------------------------------------------- */
enum { HOT_DZ_DOWN = 1, HOT_DZ_PLAY, HOT_DZ_UP };
static void dz_buttons(void) {   /* volume − · ⏯ · volume +, small, along the top (the players' skips' places) */
	double y = PLAYER_DZ_BY, cy = y + PLAYER_DZ_BH / 2;
	fill_rect(0, 0, DW, PLAYER_DZ_TOP, WHITE);
	double g = ((DW - PLAYER_DZ_PLAY_W) / 2 - PLAYER_DZ_SKIP_W) / 2;
	for (int k = 0; k < 3; k++) {
		double w = k == 1 ? PLAYER_DZ_PLAY_W : PLAYER_DZ_SKIP_W, x = k == 0 ? g : k == 1 ? (DW - w) / 2 : DW - g - w, cx = x + w / 2;
		if (k == 1) {
			round_rect(x, y, w, PLAYER_DZ_BH, 18, BLACK);
			if (playing) round_rect(cx - 14, cy - 15, 10, 30, 2, WHITE), round_rect(cx + 4, cy - 15, 10, 30, 2, WHITE);
			else player_tri(cx - 10, cy, 30, 1, WHITE);
		} else {
			int ok = !player_vol_top(vol, k != 0);
			round_frame(x, y, w, PLAYER_DZ_BH, 18, 3, ok ? BLACK : LIGHT);
			int gg = ok ? BLACK : LIGHT;
			hline(cx - 40, cx - 20, cy, 4, gg);   /* − or + and a speaker */
			if (k == 2) line(cx - 30, cy - 10, cx - 30, cy + 10, 4, gg);
			double sp[] = {cx + 4, cy - 5, cx + 12, cy - 5, cx + 22, cy - 13, cx + 22, cy + 13, cx + 12, cy + 5, cx + 4, cy + 5};
			polygon(sp, 6, gg);
			for (int w = 0; w < (k == 2 ? 2 : 1); w++) arc(cx + 24, cy, 9 + w * 8, 3, -45, 45, gg);   /* (+: a wave more) */
		}
		hot(HOT_DZ_DOWN + k, x - 4, y - 4, w + 8, PLAYER_DZ_BH + 8, 18);
	}
}
static void dz_lines(void) {
	char t[120];
	mix_title(&mx, mix_name, t, sizeof(t));
	player_doze_lines(NULL, t);
}
static void dz_picture(void) {   /* the mix's sounds, large: one a row of up to three */
	double side = player_doze_side(), top0 = PLAYER_DZ_TOP;
	int n = mx.n;
	if (!n) return;
	int rows = n <= 3 ? 1 : 2, per[2] = {n <= 3 ? n : (n + 1) / 2, n <= 3 ? 0 : n / 2};
	double s = n == 1 ? side * 0.5 : n == 2 ? side * 0.36 : side * 0.27, rh = side / rows;
	for (int r = 0, i = 0; r < rows; r++)
		for (int c = 0; c < per[r]; c++, i++) {
			double cx = DW / 2 + (c - (per[r] - 1) / 2.0) * (DW - 2 * MARGIN) / (per[r] > 1 ? per[r] : 1) * (per[r] == 2 ? 0.7 : 1);
			double cy = top0 + rh * r + rh / 2 - 20;
			sound_icon(mx.k[i], cx, cy, s, BLACK);
			text_box(SEMI, 11, cx - 150, cy + s / 2 + 6, 300, 36, CENTRE, DARK, ns_sounds[mx.k[i]].name);
		}
}
static void dz_draw(void) {
	clear_screen(WHITE);
	dz_buttons();
	dz_picture();
	dz_lines();
}
static void dz_strip(void) {   /* (a tap there: only the buttons change) */
	dz_buttons();
	update(drect(0, 0, DW, PLAYER_DZ_TOP), WF_GL16, 0);
}
static void dz_event(const Ev *e) {
	if (e->type != EV_TAP) return;
	switch (e->hot) {
	case HOT_DZ_PLAY: pn_toggle_tap(); break;
	case HOT_DZ_DOWN: case HOT_DZ_UP: vol_step(e->hot == HOT_DZ_UP ? 1 : -1); break;
	default: return;
	}
	if (!redraw_pending()) dz_strip();
}
static void dz_enter(void) {
	dozing = 1;
	light_mode(LIGHT_OFF, "the sleep screen");
	if (getenv("KAPPS_PREVIEW") && getenv("KAPPS_PN_PLAYING")) playing = 1;
	logm("pinknoise: the sleep screen");
}
static void dz_leave(void) {
	dozing = 0;
	light_saved = -1;
	if (dim && playing) light_saved = 1, light_mode(LIGHT_DIM, "the sleep screen over");
	else light_mode(LIGHT_NORMAL, "the sleep screen over");
	powerkey_sync_(0);
	logm("pinknoise: the sleep screen: over");
}
Screen pn_doze_screen = {.name = "pn_doze", .enter = dz_enter, .leave = dz_leave, .draw = dz_draw, .event = dz_event};
