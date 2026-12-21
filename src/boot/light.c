/*
 * light.c — Declarative layered frontlight brightness & warmth policy via cyberslate-powerd.
 *
 * Brightness layers (highest priority wins):
 *   sleep (asleep/coming_sleep: hardware owned by powerd at 0; updates defer to wake)
 *   > doze (LIGHT_OFF: player sleep screen -> 0 immediately)
 *   > dim  (LIGHT_DIM: Playback Dimming -> min(user, 1) with 1 s fade)
 *   > user (0..light_mx, synced from/to powerd light.conf)
 *
 * Warmth layers (highest priority wins):
 *   sleep (defer to wake) > color_ref (0 while viewing color images) > user (0..wm_mx)
 *
 * Single light_reconcile() / warmth_reconcile() computes the effective hardware target so layers never
 * race sleep, background polls never clobber the user's baseline, and crash recovery restores stale
 * overrides via config/light-base and config/warmth-base.
 */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>

#include "player_ui.h"
#include "cyberslate.h"

#define LIGHT_FADE_MS 1000.0
#define LIGHT_LAST run_path("light")
#define COMING_MS 3000.0

static int user_lv = -1;       /* baseline user brightness (0..light_mx), preserved across dim/doze */
static int light_lv = -1;      /* current effective brightness */
static int light_mx = 24;
static int layer_doze, layer_dim;
static int light_said = -1, light_said_mx;
static int fd_from = -1, fd_to;
static double fd_at;

static int asleep, wake_pending;
static double coming_at = -1e9;

static int wm_user = -1;       /* baseline user warmth (0..wm_mx), preserved across color_ref */
static int wm_lv = -2, wm_mx = 10;
static int wm_ref, wm_wake_pending;
static int mic_pulsing;        /* transient hot-mic frontlight pulse sent to cyberslate-powerd */

static void light_note(void) {
	if (light_lv < 0 || (light_lv == light_said && light_mx == light_said_mx)) return;
	char b[32];
	snprintf(b, sizeof(b), "%d %d\n", light_lv, light_mx);
	write_file(LIGHT_LAST, b);
	light_said = light_lv, light_said_mx = light_mx;
}

static int clamp_int(int v, int lo, int hi) { return v < lo ? lo : v > hi ? hi : v; }

static int effective_brightness(void) {
	int base = user_lv >= 0 ? user_lv : (light_lv >= 0 ? light_lv : 0);
	base = clamp_int(base, 0, light_mx);
	if (layer_doze) return 0;
	if (layer_dim) return base > 1 ? 1 : base;
	return base;
}

static int level_now(void) {
	if (fd_from < 0) return light_level();
	double f = (now_ms() - fd_at) / LIGHT_FADE_MS;
	if (f >= 1) { fd_from = -1; return light_level(); }
	return fd_from + (int)lround((fd_to - fd_from) * f);
}

static void base_path(char *p, size_t n) { snprintf(p, n, "%s/config/light-base", cs_home); }
static void base_save(int v) {
	char p[600], b[16];
	base_path(p, sizeof(p));
	if (v < 0) { unlink(p); return; }
	snprintf(b, sizeof(b), "%d\n", v);
	write_file(p, b);
}
static int base_load(void) {
	char p[600], b[16];
	base_path(p, sizeof(p));
	if (read_file(p, b, sizeof(b)) <= 0) return -1;
	int v = atoi(b);
	return v > 0 && v <= 64 ? v : -1;
}

static int light_is_deferred(void) { return asleep || now_ms() - coming_at < COMING_MS; }

static int light_reconcile(int fade, const char *what) {
	int want = effective_brightness();
	if (light_is_deferred()) {
		wake_pending = 1;
		fd_from = -1;
		light_lv = want;
		light_note();
		logm("light: asleep: %s %d waits for the wake", what ? what : "the level", want);
		return 1;
	}
	wake_pending = 0;
	if (fade) {
		int from = level_now();
		fd_from = -1;
		if (from == want) {
			light_lv = want;
			light_note();
			return 0;
		}
		if (powerd_active()) {
			char c[48];
			snprintf(c, sizeof(c), "light fade %d %d", want, (int)LIGHT_FADE_MS);
			powerd_cmd(c, NULL, 0);
		}
		light_lv = want;
		fd_from = from, fd_to = want, fd_at = now_ms();
		light_note();
		return 0;
	}
	fd_from = -1;
	if (powerd_active()) {
		char c[32];
		snprintf(c, sizeof(c), "light set %d", want);
		powerd_cmd(c, NULL, 0);
	}
	light_lv = want;
	light_note();
	return 0;
}

void light_read(void) {
	if (!powerd_active()) return;
	char b[64];
	int lv = -1, mx = 24;
	if (powerd_cmd("light get", b, sizeof(b)) == 0 && sscanf(b, "ok %d %d", &lv, &mx) >= 1 && lv >= 0) {
		light_lv = lv;
		light_mx = mx > 0 ? mx : 24;
		if (!layer_doze && !layer_dim) user_lv = lv;
		light_note();
	}
}

int light_recall(void) {
	char b[32];
	int lv, mx;
	if (light_lv >= 0) return 1;
	if (read_file(LIGHT_LAST, b, sizeof(b)) <= 0 || sscanf(b, "%d %d", &lv, &mx) != 2 || lv < 0 || mx <= 0) return 0;
	light_lv = light_said = lv, light_mx = light_said_mx = mx;
	if (user_lv < 0 && !layer_doze && !layer_dim) user_lv = lv;
	return 1;
}

void light_read_bg(void (*changed)(void)) {
	if (!powerd_active()) return;
	char b[64];
	int lv = -1, mx = 24;
	if (powerd_cmd("light get", b, sizeof(b)) == 0 && sscanf(b, "ok %d %d", &lv, &mx) >= 1 && lv >= 0) {
		if (mx <= 0) mx = light_mx;
		int diff = (lv != light_lv || mx != light_mx);
		light_lv = lv, light_mx = mx;
		if (!layer_doze && !layer_dim) user_lv = lv;
		light_note();
		if (diff && changed) changed();
	}
}

int light_level(void) { return light_lv < 0 ? 0 : light_lv; }
int light_max(void) { return light_mx; }

int light_is_dim(void) { return layer_dim && !layer_doze; }
void light_forget(void) { layer_dim = 0, layer_doze = 0, base_save(-1); }

void light_restore_stale(void) {
	if (layer_dim || layer_doze) return;
	int saved = base_load();
	if (saved < 0) return;
	user_lv = saved;
	light_mode(LIGHT_NORMAL, "a dim left from before");
}

void light_mode(int mode, const char *who) {
	if (light_lv < 0 && !light_recall()) light_read();
	int saved = base_load();
	if (user_lv < 0) user_lv = saved >= 0 ? saved : (fd_from >= 0 ? fd_to : level_now());
	if (mode == LIGHT_NORMAL) {
		if (!layer_dim && !layer_doze && saved < 0) return;
		if (!layer_dim && !layer_doze && saved >= 0) user_lv = saved;
		logm("light: %s: back up to %d (from %d)", who, user_lv, level_now());
		layer_dim = 0, layer_doze = 0;
		base_save(-1);
		light_reconcile(1, "a fade to");
		return;
	}
	if (!layer_doze && !layer_dim) {
		user_lv = fd_from >= 0 ? fd_to : level_now();
		base_save(user_lv);
	}
	if (mode == LIGHT_OFF) {
		if (layer_doze) return;
		layer_doze = 1, layer_dim = 0;
		light_reconcile(0, "off:");
		logm("light: %s: off (back to %d after)", who, user_lv);
		return;
	}
	if (layer_dim && !layer_doze) return;
	layer_doze = 0, layer_dim = 1;
	int to = effective_brightness();
	logm("light: %s: dimming to %d (from %d)", who, to, level_now());
	light_reconcile(1, "a fade to");
}

void light_set(int n) {
	n = clamp_int(n, 0, light_mx);
	user_lv = n;
	light_forget();
	fd_from = -1;
	if (!light_reconcile(0, "the level")) logm("light %d", n);
}

void light_mic_pulse(int hot) {
	int want = hot && !asleep && now_ms() - coming_at >= COMING_MS;
	if (want == mic_pulsing) return;
	mic_pulsing = want;
	if (powerd_active())
		powerd_cmd(want ? "light pulse 1" : "light pulse 0", NULL, 0);
	logm("light: mic %s", want ? "hot (frontlight pulsing)" : "idle (frontlight steady)");
}

void light_sleeping(void) {
	if (mic_pulsing) light_mic_pulse(0);
	asleep = 1, coming_at = -1e9;
	if (fd_from >= 0 && now_ms() - fd_at < LIGHT_FADE_MS + 1000) wake_pending = 1;
	fd_from = -1;
}

void light_sleep_coming(void) {
	if (mic_pulsing) light_mic_pulse(0);
	coming_at = now_ms();
	if (fd_from < 0 || now_ms() - fd_at >= LIGHT_FADE_MS + 1000) return;
	fd_from = -1;
	wake_pending = 1;
	logm("light: a sleep asked for: the fade stopped; %d at the wake", effective_brightness());
}

void light_closing(void) {
	if (mic_pulsing) light_mic_pulse(0);
	if (wm_ref && wm_user >= 0) warmth_ref(0, "closing");
	if (asleep || fd_from < 0 || now_ms() - fd_at >= LIGHT_FADE_MS + 1000) return;
	int to = effective_brightness();
	light_reconcile(0, "closing");
	logm("light: closing: the fade stopped; %d now", to);
}

/* ---- frontlight warmth & Color Reference Mode ------------------------------------------------------------------- */
static void wm_base_path(char *p, size_t n) { snprintf(p, n, "%s/config/warmth-base", cs_home); }
static void wm_base_save(int v) {
	char p[600], b[16];
	wm_base_path(p, sizeof(p));
	if (v < 0) { unlink(p); return; }
	snprintf(b, sizeof(b), "%d\n", v);
	write_file(p, b);
}
static int wm_base_load(void) {
	char p[600], b[16];
	wm_base_path(p, sizeof(p));
	if (read_file(p, b, sizeof(b)) <= 0) return -1;
	int v = atoi(b);
	return v >= 0 && v <= 64 ? v : -1;
}
static int effective_warmth(void) {
	int base = wm_user >= 0 ? wm_user : (wm_lv >= 0 ? wm_lv : 0);
	return wm_ref ? 0 : clamp_int(base, 0, wm_mx);
}
static void warmth_reconcile(const char *why) {
	int want = effective_warmth();
	wm_lv = want;
	if (light_is_deferred()) {
		wm_wake_pending = 1;
		logm("warmth: asleep: %s %d waits for the wake", why, want);
		return;
	}
	wm_wake_pending = 0;
	if (powerd_active()) {
		char cmd[32];
		snprintf(cmd, sizeof(cmd), "warmth set %d", want);
		powerd_cmd(cmd, NULL, 0);
	}
}

void light_woke(void) {
	asleep = 0, coming_at = -1e9;
	if (wm_wake_pending) {
		wm_wake_pending = 0;
		warmth_reconcile("the wake");
		logm("warmth: the wake: %d", wm_lv);
	}
	if (wake_pending) {
		wake_pending = 0;
		int want = effective_brightness();
		light_reconcile(0, "the wake");
		logm("light: the wake: %d", want);
	}
}

int warmth_read(void) {
	if (wm_lv == -1) return -1;
	if (powerd_active()) {
		char b[64] = "";
		int lv = -1, mx = 0;
		if (powerd_cmd("warmth get", b, sizeof(b)) == 0 && sscanf(b, "ok %d %d", &lv, &mx) == 2 && lv >= 0 && mx > 0) {
			wm_lv = lv, wm_mx = mx;
			if (!wm_ref) wm_user = lv;
			return wm_lv;
		}
	}
	wm_lv = -1;
	return -1;
}
int warmth_level(void) { return wm_lv; }
int warmth_max(void) { return wm_mx; }
int warmth_is_ref(void) { return wm_ref; }
void warmth_forget(void) { wm_ref = 0, wm_base_save(-1); }

void warmth_set(int n) {
	if (wm_lv == -2) warmth_read();
	if (wm_lv < 0) return;
	wm_user = clamp_int(n, 0, wm_mx);
	warmth_forget();
	warmth_reconcile("set");
	logm("warmth %d", wm_lv);
}

void warmth_ref(int on, const char *who) {
	if (on) {
		if (wm_ref) return;
		if (warmth_read() < 0) return;
		int saved = wm_base_load();
		wm_user = saved >= 0 ? saved : wm_lv;
		if (wm_user > 0) wm_base_save(wm_user);
		wm_ref = 1;
		if (wm_lv > 0) {
			logm("warmth: %s: reference mode (0; was %d)", who ? who : "ref", wm_user);
			warmth_reconcile("reference mode");
		}
		return;
	}
	int was_ref = wm_ref;
	wm_ref = 0;
	int saved = wm_base_load();
	if (saved >= 0) wm_user = saved;
	if (wm_user < 0) return;
	int to = wm_user;
	wm_base_save(-1);
	if (warmth_read() < 0) return;
	wm_user = to;
	if (to != wm_lv || was_ref) {
		logm("warmth: %s: back to %d", who ? who : "ref", to);
		warmth_reconcile("restore");
	}
}

void warmth_restore_stale(void) {
	if (wm_ref) return;
	int saved = wm_base_load();
	if (saved < 0) return;
	wm_user = saved;
	warmth_ref(0, "a reference mode left from before");
}

void icon_moon(double cx, double cy, double r, int g, int bg) {
	disc(cx, cy, r, g);
	disc(cx + r * 0.5, cy - r * 0.32, r * 0.86, bg);
}

void light_icon(double cx, double cy, double s) {
	if (light_lv <= 0) { icon_moon(cx, cy, s * 0.26, GRAY, WHITE); return; }
	int lit = (int)ceil(8.0 * light_lv / light_mx);
	disc(cx, cy, s * 0.17, BLACK);
	for (int i = 0; i < 8; i++) {
		double a = -M_PI / 2 + i * M_PI / 4;
		line(cx + s * 0.27 * cos(a), cy + s * 0.27 * sin(a), cx + s * 0.42 * cos(a), cy + s * 0.42 * sin(a), s * 0.075,
		     i < lit ? BLACK : LIGHT);
	}
}
