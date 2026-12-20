/*
 * light.c — the front light (used by the control center's light row and the audio players):
 *   THE LIGHT: powerd's flIntensity / flMaxIntensity (read when asked, not polled: a lipc call is a process), set with
 *     flAuto off as Amazon's Brightness panel does; light_icon draws the level as a sun whose rays light up.
 *   THE LIGHT WHILE LISTENING (light_mode): playback dims to 1 rather than 0, leaving 0 for the players' sleep screen.
 *     DIM fades from the current level to 1 in LIGHT_FADE_MS (1 s); NORMAL fades back up to it at the same pace; OFF
 *     sets 0 at once. The level to come back to is kept until reached; a level set by hand (light_set from the panel or
 *     a player's Light card via light_forget) cancels the saved base.
 */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>

#include "player_ui.h"
#include "cyberslate.h"
/* ---- the light ---------------------------------------------------------------------------------------------------- */
static int light_lv = -1, light_mx = 24;
static int fd_from = -1, fd_to;   /* the fade under way (fd_from -1: none): where it started and where it goes */
static double fd_at;
#define LIGHT_FADE_MS 1000.0   /* duration of a full fade, down or up */
void light_read(void) {   /* (waits for powerd: two processes under lipc; <0.5 ms IPC under cyberslate-powerd) */
	if (powerd_active()) {
		char b[64];
		int lv = -1, mx = 24;
		if (powerd_cmd("light get", b, sizeof(b)) == 0 && sscanf(b, "ok %d %d", &lv, &mx) >= 1 && lv >= 0) {
			light_lv = lv;
			light_mx = mx > 0 ? mx : 24;
			return;
		}
	}
	light_lv = lipc_get_int("com.lab126.powerd", "flIntensity", -1);
	light_mx = lipc_get_int("com.lab126.powerd", "flMaxIntensity", 24);
	if (light_mx <= 0) light_mx = 24;
}
/* Reading the level without blocking the loop on powerd (two lipc-get-prop calls take ~50–100 ms each): light_recall
 * loads the last known level from LIGHT_LAST (RAM) so a fresh start draws it at once; light_read_bg queries powerd in
 * the background and calls CHANGED if the answer differs (a level set since the query, or a fade under way, wins). */
#define LIGHT_LAST run_path("light")
static int light_said = -1, light_said_mx;
static double light_set_at;
static void light_note(void) {   /* (kept for the next start, when it changed) */
	if (light_lv < 0 || (light_lv == light_said && light_mx == light_said_mx)) return;
	char b[32];
	snprintf(b, sizeof(b), "%d %d\n", light_lv, light_mx);
	write_file(LIGHT_LAST, b);
	light_said = light_lv, light_said_mx = light_mx;
}
int light_recall(void) {   /* 1: known (from before); 0: nothing yet (light_read_bg will say) */
	char b[32];
	int lv, mx;
	if (light_lv >= 0) return 1;
	if (read_file(LIGHT_LAST, b, sizeof(b)) <= 0 || sscanf(b, "%d %d", &lv, &mx) != 2 || lv < 0 || mx <= 0) return 0;
	light_lv = light_said = lv, light_mx = light_said_mx = mx;
	return 1;
}
static int light_asking;
static void light_got(int st, const char *out, void *ctx) {
	(void)st;
	void (*changed)(void) = (void (*)(void))ctx;
	light_asking = 0;
	int lv = -1, mx = 0;
	if (sscanf(out, "%d %d", &lv, &mx) < 1 || lv < 0) return;
	if (light_set_at < 0) { light_set_at = 0; return; }   /* (set since the question: its own level stands) */
	if (fd_from >= 0 && now_ms() - fd_at < LIGHT_FADE_MS) return;   /* (a fade under way: where it's going stands) */
	if (mx <= 0) mx = light_mx;
	if (lv == light_lv && mx == light_mx) return;
	light_lv = lv, light_mx = mx;
	light_note();
	if (changed) changed();
}
void light_read_bg(void (*changed)(void)) {
	if (powerd_active()) {
		char b[64];
		int lv = -1, mx = 24;
		if (powerd_cmd("light get", b, sizeof(b)) == 0 && sscanf(b, "ok %d %d", &lv, &mx) >= 1 && lv >= 0) {
			if (mx <= 0) mx = light_mx;
			int diff = (lv != light_lv || mx != light_mx);
			light_lv = lv, light_mx = mx;
			light_note();
			if (diff && changed) changed();
			return;
		}
	}
	if (light_asking) return;
	light_asking = 1, light_set_at = 0;
	if (spawn("echo $(lipc-get-prop com.lab126.powerd flIntensity 2>/dev/null) $(lipc-get-prop com.lab126.powerd flMaxIntensity 2>/dev/null)",
		  light_got, (void *)changed) < 0) light_asking = 0;
}
int light_level(void) { return light_lv < 0 ? 0 : light_lv; }
int light_max(void) { return light_mx; }
static int lm_base = -1, lm_target = -1;   /* the level to come back to (-1: none kept); where the light is going */
#define FADE_STEPS 8           /* at most: a lipc call takes ~0.1 s, so 23 steps (24 → 1) wouldn't fit in 1 s; levels skip */
#define FADE_TOK run_path("lightfade")
/* The fade: one shell loop in the background (a step every FADE_MS / steps; each lipc call takes ~0.1 s), stopped by
 * the next fade or a manual light_set. Each fade writes its token number to FADE_TOK before the loop starts; the loop
 * checks it before every step and exits if another token or 0 is there (using a token avoids the race where a stop
 * arrives before a child has written its pid, which would leave the loop lighting the screen under sleep). */
/* While asleep (light_sleeping to light_woke: power 1 to power 0), nothing here writes flIntensity: powerd has turned
 * it off for the sleep screen, and any write then (such as a player fading back up when the lock covers it) would keep
 * the front light on for the whole sleep. Levels requested while asleep are saved in wake_to and applied at wake. */
static int asleep, wake_to = -1;
static int wm_lv = -2, wm_mx = 24;   /* frontlight warmth (-2 unread, -1 unsupported, 0..wm_mx) */
static int wm_base = -1, wm_ref, wm_wake_to = -1;   /* reference mode (Images): saved warmth, active flag, deferred wake */
static double coming_at = -1e9;   /* light_sleep_coming: a sleep asked for; power 1 due */
#define COMING_MS 3000.0          /* (power 1 comes well within this; if it doesn't, the light is ours again) */
static int deferred(int to, const char *what) {   /* 1: asleep (or a sleep just asked for), TO kept for the wake */
	if (!asleep && now_ms() - coming_at >= COMING_MS) return 0;
	wake_to = to, light_lv = to;
	logm("light: asleep: %s %d waits for the wake", what, to);
	return 1;
}
static unsigned fade_n;
static void fade_stop(void) { fd_from = -1, write_file(FADE_TOK, "0\n"); }   /* (the loop ends before its next step) */
static int level_now(void) {   /* where the light is now: partway through a fade, as far as it has come */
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
		light_lv = to, fd_from = from, fd_to = to, fd_at = now_ms();
		if (light_asking) light_set_at = -1;
		light_note();
		return;
	}
	int m = n < FADE_STEPS ? n : FADE_STEPS;
	long us = (long)(LIGHT_FADE_MS / m * 1000) - 100000;
	char cmd[1400];
	char tok[16];
	if (!++fade_n) fade_n = 1;   /* (0 is "stopped") */
	snprintf(tok, sizeof(tok), "%u\n", fade_n);
	write_file(FADE_TOK, tok);   /* (before the loop exists: a stop from now on is seen by it) */
	int k = snprintf(cmd, sizeof(cmd), "for v in");
	for (int i = 1; i <= m && k < (int)sizeof(cmd) - 120; i++)
		k += snprintf(cmd + k, sizeof(cmd) - (size_t)k, " %d", from + (int)lround((double)(to - from) * i / m));
	snprintf(cmd + k, sizeof(cmd) - (size_t)k,
		 "; do read t < '%s' 2>/dev/null; [ \"$t\" = %u ] || exit 0; lipc-set-prop com.lab126.powerd flIntensity $v; usleep %ld; done",
		 FADE_TOK, fade_n, us > 0 ? us : 0);
	run_bg(cmd);
	light_lv = to, fd_from = from, fd_to = to, fd_at = now_ms();
	if (light_asking) light_set_at = -1;
	light_note();
}
/* The level to come back to is persisted in config/light-base from dim until restored (or overridden by hand), so an
 * app restart while dimmed doesn't lose the pre-dim level and leave the light stuck at 1; light_restore_stale restores
 * it on startup. A dim that interrupts a fade back up keeps the fade's target, not the mid-fade level. */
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
int light_is_dim(void) { return lm_base >= 0 && lm_target > 0; }   /* (player_ui.h) dimmed by light_mode(LIGHT_DIM), not off */
void light_forget(void) { lm_base = -1, lm_target = -1, base_save(-1); }
void light_restore_stale(void) {   /* (player_ui.h; the CyberSlate's app start, nothing playing yet) */
	if (lm_base >= 0 || (lm_base = base_load()) < 0) return;
	light_mode(LIGHT_NORMAL, "a dim left from before");
}
void light_mode(int mode, const char *who) {
	if (light_lv < 0 && !light_recall()) light_read();
	if (lm_base < 0) lm_base = base_load();   /* (dimmed by an earlier run of the app) */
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
		lm_base = fd_from >= 0 ? fd_to : lv;   /* (a fade back up under way: where it was going) */
		base_save(lm_base);
	}
	if (mode == LIGHT_OFF) {
		if (lm_target == 0) return;
		fade_stop();
		if (!deferred(0, "off:")) {
			if (powerd_active()) powerd_cmd("light set 0", NULL, 0);
			else lipc_set_bg("com.lab126.powerd", "flIntensity", "0");
		}
		light_lv = 0, lm_target = 0;
		if (light_asking) light_set_at = -1;
		light_note();
		logm("light: %s: off (back to %d after)", who, lm_base);
		return;
	}
	int to = lm_base > 1 ? 1 : lm_base;   /* (DIM: down to 1, never off) */
	if (lm_target == to) return;
	logm("light: %s: dimming to %d (from %d)", who, to, level_now());
	fade_to(to);
	lm_target = to;
}
/* (shell.c, power 1) The Kindle sleeps: nothing writes flIntensity until wake. Any active fade is stopped at once and
 * its target is saved in wake_to for light_woke (writing the target here would relight the screen right after powerd
 * turns it off). A step already in flight (~0.1 s per lipc call) can still land after powerd turns the light off, so
 * stopping a fade also schedules a 0 write 0.4 s later if FADE_TOK is still "asleep". */
void light_sleeping(void) {
	asleep = 1, coming_at = -1e9;
	if (powerd_active()) {
		if (fd_from >= 0 && now_ms() - fd_at < LIGHT_FADE_MS + 1000) wake_to = fd_to;
		fd_from = -1;
		return;
	}
	if (fd_from < 0 || now_ms() - fd_at >= LIGHT_FADE_MS + 1000) { write_file(FADE_TOK, "asleep\n"); return; }
	fd_from = -1;
	write_file(FADE_TOK, "asleep\n");   /* (the loop's next look ends it) */
	char off_cmd[420];
	snprintf(off_cmd, sizeof(off_cmd),
		 "usleep 400000; read t < '%s' 2>/dev/null; [ \"$t\" = asleep ] && lipc-set-prop com.lab126.powerd flIntensity 0",
		 FADE_TOK);
	run_bg(off_cmd);
	wake_to = fd_to;
	logm("light: the sleep: the fade stopped; %d at the wake", fd_to);
}
/* (cyberslate.h; awake.c's sleep_ask) a sleep is asked for: the players' sleep screens close first (their light back up),
 * and a fade begun now would race powerd putting the light out. Their levels wait for the wake instead */
void light_sleep_coming(void) {
	coming_at = now_ms();
	if (fd_from < 0 || now_ms() - fd_at >= LIGHT_FADE_MS + 1000) return;
	fade_stop();
	wake_to = fd_to;
	logm("light: a sleep asked for: the fade stopped; %d at the wake", fd_to);
}
/* (shell.c, app closing while awake) Stop any fade in flight and jump to its target so the background loop cannot
 * outlive our process into a sleep started on Amazon's side; also restore any warmth held at 0 by reference mode. */
void light_closing(void) {
	if (wm_ref && wm_base >= 0) warmth_ref(0, "closing");
	if (asleep || fd_from < 0 || now_ms() - fd_at >= LIGHT_FADE_MS + 1000) return;
	if (powerd_active()) {
		char c[32];
		snprintf(c, sizeof(c), "light set %d", fd_to);
		powerd_cmd(c, NULL, 0);
		fd_from = -1;
		logm("light: closing: the fade stopped; %d now", fd_to);
		return;
	}
	fade_stop();
	char cmd[160];
	snprintf(cmd, sizeof(cmd), "usleep 200000; lipc-set-prop com.lab126.powerd flIntensity %d", fd_to);
	run_bg(cmd);
	logm("light: closing: the fade stopped; %d now", fd_to);
}
void light_woke(void) {   /* (shell.c, power 0) the level asked for while asleep, or where a fade the sleep stopped was going */
	asleep = 0, coming_at = -1e9;
	write_file(FADE_TOK, "0\n");
	if (wm_wake_to >= 0) {
		int to = wm_wake_to;
		wm_wake_to = -1;
		if (powerd_active()) {
			char c[32];
			snprintf(c, sizeof(c), "warmth set %d", to);
			powerd_cmd(c, NULL, 0);
		} else {
			char b[16];
			snprintf(b, sizeof(b), "%d", to);
			lipc_set_bg("com.lab126.powerd", "currentAmberLevel", b);
		}
		wm_lv = to;
		logm("warmth: the wake: %d", to);
	}
	if (wake_to < 0) return;
	if (powerd_active()) {
		char c[32];
		snprintf(c, sizeof(c), "light set %d", wake_to);
		powerd_cmd(c, NULL, 0);
	} else {
		char b[8];
		snprintf(b, sizeof(b), "%d", wake_to);
		lipc_set_bg("com.lab126.powerd", "flIntensity", b);
	}
	logm("light: the wake: %d (asked for while asleep, or where the fade the sleep stopped was going)", wake_to);
	wake_to = -1;
}
void light_set(int n) {
	char b[16];
	if (lm_base >= 0 || lm_target >= 0) fade_stop();
	light_forget();   /* (by hand: this is the level now) */
	n = n < 0 ? 0 : n > light_mx ? light_mx : n;
	if (deferred(n, "the level")) { light_note(); return; }
	if (powerd_active()) {
		char c[32];
		snprintf(c, sizeof(c), "light set %d", n);
		powerd_cmd(c, NULL, 0);
	} else {
		lipc_set_bg("com.lab126.powerd", "flAuto", "0");   /* (as the Brightness panel: no auto-brightness drifting) */
		snprintf(b, sizeof(b), "%d", n);
		lipc_set_bg("com.lab126.powerd", "flIntensity", b);
	}
	light_lv = n;
	if (light_asking) light_set_at = -1;   /* (an answer on its way is older than this) */
	light_note();
	logm("light %d", n);
}

/* ---- frontlight warmth & Color Reference Mode (zero warm light while viewing Images) ------------------------------ */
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
		return;
	}
	char v[16];
	snprintf(v, sizeof(v), "%d", n);
	lipc_set_bg("com.lab126.powerd", "currentAmberLevel", v);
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
		wm_lv = -1;
		return -1;
	}
	wm_lv = lipc_get_int("com.lab126.powerd", "currentAmberLevel", -1);
	return wm_lv;
}
int warmth_level(void) { return wm_lv; }
int warmth_max(void) { return wm_mx; }
int warmth_is_ref(void) { return wm_ref; }
void warmth_forget(void) { wm_base = -1, wm_ref = 0, wm_base_save(-1); }
void warmth_set(int n) {
	if (wm_lv == -2) warmth_read();
	if (wm_lv < 0) return;
	warmth_forget();   /* (manual adjustment wins over reference mode) */
	wm_apply(n, "set");
	logm("warmth %d", wm_lv);
}
void warmth_ref(int on, const char *who) {
	if (on) {
		if (wm_ref) return;
		if (warmth_read() < 0) return;   /* (no warm channel on this device) */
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
void warmth_restore_stale(void) {   /* (cyberslate.c start: restore warmth if an earlier run exited in reference mode) */
	if (wm_ref) return;
	int saved = wm_base_load();
	if (saved < 0) return;
	wm_base = saved;
	warmth_ref(0, "a reference mode left from before");
}
void icon_moon(double cx, double cy, double r, int g, int bg) {   /* a crescent */
	disc(cx, cy, r, g);
	disc(cx + r * 0.5, cy - r * 0.32, r * 0.86, bg);
}
/* brightness icon: a sun whose 8 rays light up clockwise from the top in eighths of the level, or a grey moon at 0 */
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
