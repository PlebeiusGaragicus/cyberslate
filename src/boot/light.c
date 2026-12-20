/*
 * light.c — frontlight brightness & warmth control via cyberslate-powerd.
 *
 * Brightness (0..light_mx, default 24) and warmth (0..wm_mx, 0..10 on Kobo lm3630a_led) talk directly to
 * cyberslate-powerd over its UNIX socket. Playback dimming (`light_mode(LIGHT_DIM)`) fades smoothly to level 1;
 * Color Reference Mode (`warmth_ref(1)`) temporarily holds warmth at 0 while viewing color images.
 */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>

#include "player_ui.h"
#include "cyberslate.h"

static int light_lv = -1, light_mx = 24;
static int fd_from = -1, fd_to;
static double fd_at;
#define LIGHT_FADE_MS 1000.0
#define LIGHT_LAST run_path("light")
static int light_said = -1, light_said_mx;

static void light_note(void) {
	if (light_lv < 0 || (light_lv == light_said && light_mx == light_said_mx)) return;
	char b[32];
	snprintf(b, sizeof(b), "%d %d\n", light_lv, light_mx);
	write_file(LIGHT_LAST, b);
	light_said = light_lv, light_said_mx = light_mx;
}

void light_read(void) {
	if (!powerd_active()) return;
	char b[64];
	int lv = -1, mx = 24;
	if (powerd_cmd("light get", b, sizeof(b)) == 0 && sscanf(b, "ok %d %d", &lv, &mx) >= 1 && lv >= 0) {
		light_lv = lv;
		light_mx = mx > 0 ? mx : 24;
		light_note();
	}
}

int light_recall(void) {
	char b[32];
	int lv, mx;
	if (light_lv >= 0) return 1;
	if (read_file(LIGHT_LAST, b, sizeof(b)) <= 0 || sscanf(b, "%d %d", &lv, &mx) != 2 || lv < 0 || mx <= 0) return 0;
	light_lv = light_said = lv, light_mx = light_said_mx = mx;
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
		light_note();
		if (diff && changed) changed();
	}
}

int light_level(void) { return light_lv < 0 ? 0 : light_lv; }
int light_max(void) { return light_mx; }

static int lm_base = -1, lm_target = -1;
static int asleep, wake_to = -1;
static int wm_lv = -2, wm_mx = 10;
static int wm_base = -1, wm_ref, wm_wake_to = -1;
static double coming_at = -1e9;
#define COMING_MS 3000.0

static int deferred(int to, const char *what) {
	if (!asleep && now_ms() - coming_at >= COMING_MS) return 0;
	wake_to = to, light_lv = to;
	logm("light: asleep: %s %d waits for the wake", what, to);
	return 1;
}

static int level_now(void) {
	if (fd_from < 0) return light_level();
	double f = (now_ms() - fd_at) / LIGHT_FADE_MS;
	if (f >= 1) { fd_from = -1; return light_level(); }
	return fd_from + (int)lround((fd_to - fd_from) * f);
}

static void fade_to(int to) {
	if (deferred(to, "a fade to")) { fd_from = -1; return; }
	int from = level_now(), n = abs(to - from);
	fd_from = -1;
	if (!n) return;
	if (powerd_active()) {
		char c[48];
		snprintf(c, sizeof(c), "light fade %d %d", to, (int)LIGHT_FADE_MS);
		powerd_cmd(c, NULL, 0);
	}
	light_lv = to, fd_from = from, fd_to = to, fd_at = now_ms();
	light_note();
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

int light_is_dim(void) { return lm_base >= 0 && lm_target > 0; }
void light_forget(void) { lm_base = -1, lm_target = -1, base_save(-1); }
void light_restore_stale(void) {
	if (lm_base >= 0 || (lm_base = base_load()) < 0) return;
	light_mode(LIGHT_NORMAL, "a dim left from before");
}

void light_mode(int mode, const char *who) {
	if (light_lv < 0 && !light_recall()) light_read();
	if (lm_base < 0) lm_base = base_load();
	if (mode == LIGHT_NORMAL) {
		if (lm_base < 0) return;
		logm("light: %s: back up to %d (from %d)", who, lm_base, level_now());
		fade_to(lm_base);
		lm_base = -1, lm_target = -1;
		base_save(-1);
		return;
	}
	if (lm_base < 0) {
		int lv = level_now();
		lm_base = fd_from >= 0 ? fd_to : lv;
		base_save(lm_base);
	}
	if (mode == LIGHT_OFF) {
		if (lm_target == 0) return;
		fd_from = -1;
		if (!deferred(0, "off:") && powerd_active())
			powerd_cmd("light set 0", NULL, 0);
		light_lv = 0, lm_target = 0;
		light_note();
		logm("light: %s: off (back to %d after)", who, lm_base);
		return;
	}
	int to = lm_base > 1 ? 1 : lm_base;
	if (lm_target == to) return;
	logm("light: %s: dimming to %d (from %d)", who, to, level_now());
	fade_to(to);
	lm_target = to;
}

void light_sleeping(void) {
	asleep = 1, coming_at = -1e9;
	if (fd_from >= 0 && now_ms() - fd_at < LIGHT_FADE_MS + 1000) wake_to = fd_to;
	fd_from = -1;
}

void light_sleep_coming(void) {
	coming_at = now_ms();
	if (fd_from < 0 || now_ms() - fd_at >= LIGHT_FADE_MS + 1000) return;
	fd_from = -1;
	wake_to = fd_to;
	logm("light: a sleep asked for: the fade stopped; %d at the wake", fd_to);
}

void light_closing(void) {
	if (wm_ref && wm_base >= 0) warmth_ref(0, "closing");
	if (asleep || fd_from < 0 || now_ms() - fd_at >= LIGHT_FADE_MS + 1000) return;
	if (powerd_active()) {
		char c[32];
		snprintf(c, sizeof(c), "light set %d", fd_to);
		powerd_cmd(c, NULL, 0);
	}
	fd_from = -1;
	logm("light: closing: the fade stopped; %d now", fd_to);
}

void light_woke(void) {
	asleep = 0, coming_at = -1e9;
	if (wm_wake_to >= 0) {
		int to = wm_wake_to;
		wm_wake_to = -1;
		if (powerd_active()) {
			char c[32];
			snprintf(c, sizeof(c), "warmth set %d", to);
			powerd_cmd(c, NULL, 0);
		}
		wm_lv = to;
		logm("warmth: the wake: %d", to);
	}
	if (wake_to < 0) return;
	if (powerd_active()) {
		char c[32];
		snprintf(c, sizeof(c), "light set %d", wake_to);
		powerd_cmd(c, NULL, 0);
	}
	logm("light: the wake: %d", wake_to);
	wake_to = -1;
}

void light_set(int n) {
	if (lm_base >= 0 || lm_target >= 0) fd_from = -1;
	light_forget();
	n = n < 0 ? 0 : n > light_mx ? light_mx : n;
	if (deferred(n, "the level")) { light_note(); return; }
	if (powerd_active()) {
		char c[32];
		snprintf(c, sizeof(c), "light set %d", n);
		powerd_cmd(c, NULL, 0);
	}
	light_lv = n;
	light_note();
	logm("light %d", n);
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
static void wm_apply(int n, const char *why) {
	n = n < 0 ? 0 : n > wm_mx ? wm_mx : n;
	wm_lv = n;
	if (asleep || now_ms() - coming_at < COMING_MS) {
		wm_wake_to = n;
		logm("warmth: asleep: %s %d waits for the wake", why, n);
		return;
	}
	wm_wake_to = -1;
	if (powerd_active()) {
		char cmd[32];
		snprintf(cmd, sizeof(cmd), "warmth set %d", n);
		powerd_cmd(cmd, NULL, 0);
	}
}
int warmth_read(void) {
	if (wm_lv == -1) return -1;
	if (powerd_active()) {
		char b[64] = "";
		int lv = -1, mx = 0;
		if (powerd_cmd("warmth get", b, sizeof(b)) == 0 && sscanf(b, "ok %d %d", &lv, &mx) == 2 && lv >= 0 && mx > 0) {
			wm_lv = lv, wm_mx = mx;
			return wm_lv;
		}
	}
	wm_lv = -1;
	return -1;
}
int warmth_level(void) { return wm_lv; }
int warmth_max(void) { return wm_mx; }
int warmth_is_ref(void) { return wm_ref; }
void warmth_forget(void) { wm_base = -1, wm_ref = 0, wm_base_save(-1); }
void warmth_set(int n) {
	if (wm_lv == -2) warmth_read();
	if (wm_lv < 0) return;
	warmth_forget();
	wm_apply(n, "set");
	logm("warmth %d", wm_lv);
}
void warmth_ref(int on, const char *who) {
	if (on) {
		if (wm_ref) return;
		if (warmth_read() < 0) return;
		wm_ref = 1;
		if (wm_base < 0) {
			int saved = wm_base_load();
			wm_base = saved >= 0 ? saved : wm_lv;
			if (wm_base > 0) wm_base_save(wm_base);
		}
		if (wm_lv > 0) {
			logm("warmth: %s: reference mode (0; was %d)", who ? who : "ref", wm_base);
			wm_apply(0, "reference mode");
		}
		return;
	}
	int was_ref = wm_ref;
	wm_ref = 0;
	if (wm_base < 0) wm_base = wm_base_load();
	if (wm_base < 0) return;
	int to = wm_base;
	wm_base = -1;
	wm_base_save(-1);
	if (warmth_read() < 0) return;
	if (to != wm_lv || was_ref) {
		logm("warmth: %s: back to %d", who ? who : "ref", to);
		wm_apply(to, "restore");
	}
}
void warmth_restore_stale(void) {
	if (wm_ref) return;
	int saved = wm_base_load();
	if (saved < 0) return;
	wm_base = saved;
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
