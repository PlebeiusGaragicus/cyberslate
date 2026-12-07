/*
 * light.c — the front light (2026-11-13: until then a part of statusrow.c, which is the CyberSlate's sync now; the
 * control center's light row and the players use it, on both the CyberSlate and Bitchit):
 *   THE LIGHT: powerd's flIntensity / flMaxIntensity (read when asked, not polled: a lipc call is a process), set with
 *     flAuto off as Amazon's Brightness panel does; light_icon, the level as a picture (a sun whose rays light up).
 *   THE LIGHT WHILE LISTENING (2026-11-13, the user: "Brightness shouldn't go to zero during audio playback except when
 *     we press power button and go into pseudo sleep mode. … a 'dim during playback' setting … only go down to 1 and do
 *     so very slowly instead of a jump … It should also slowly go back up if playback is paused"): light_mode. DIM
 *     fades from the level to 1 in LIGHT_FADE_MS (2 s); NORMAL fades back up to it as fast; OFF
 *     (the players' sleep screen) is 0 at once. The level to come back to is kept until it's reached; a level set by
 *     hand (light_set: the panel, a player's Light card through light_forget) ends it all there.
 */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>

#include "player_ui.h"
#include "rossini.h"
/* ---- the light ---------------------------------------------------------------------------------------------------- */
static int light_lv = -1, light_mx = 24;
static int fd_from = -1, fd_to;   /* the fade under way (fd_from -1: none): where it started and where it goes */
static double fd_at;
#define LIGHT_FADE_MS 2000.0   /* a whole fade, down or up (the user, 2026-11-13: 17 s at a step a 1.5 s → "Let's go with 5";
				  then "I'd like it to take 2 seconds to dim") */
void light_read(void) {   /* (waits for powerd: two processes. light_recall + light_read_bg where a screen is waiting) */
	light_lv = lipc_get_int("com.lab126.powerd", "flIntensity", -1);
	light_mx = lipc_get_int("com.lab126.powerd", "flMaxIntensity", 24);
	if (light_mx <= 0) light_mx = 24;
}
/* The level without waiting for powerd (2026-11-15: two lipc-get-prop, ~50–100 ms each of the loop held, ran before
 * Apps' first frame twice over, at every return to Apps, at each opening of the control center and every minute):
 * light_recall, the level as this or an earlier run of the app last knew it (LIGHT_LAST, RAM: an app start draws it at
 * once); light_read_bg, powerd asked in the background, CHANGED called if the answer differs (a level set since the
 * question, or a fade under way, wins over the answer) */
#define LIGHT_LAST "/tmp/rossini-light"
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
	if (light_asking) return;
	light_asking = 1, light_set_at = 0;
	if (spawn("echo $(lipc-get-prop com.lab126.powerd flIntensity 2>/dev/null) $(lipc-get-prop com.lab126.powerd flMaxIntensity 2>/dev/null)",
		  light_got, (void *)changed) < 0) light_asking = 0;
}
int light_level(void) { return light_lv < 0 ? 0 : light_lv; }
int light_max(void) { return light_mx; }
static int lm_base = -1, lm_target = -1;   /* the level to come back to (-1: none kept); where the light is going */
#define FADE_STEPS 14          /* at most: a lipc call takes ~0.1 s, so 23 steps (24 → 1) wouldn't fit in 2 s; levels skip */
#define FADE_TOK "/tmp/rossini-lightfade"
/* the fade: one shell loop in the background (a step each FADE_MS / steps; a lipc call takes ~0.1 s), stopped by the
 * next fade or a level set by hand. Each fade has its number, written to FADE_TOK before the loop starts; the loop
 * reads it before every step and ends when it is another's (or 0: stopped). Until 2026-11-28 the loop wrote its pid and a
 * stop killed that: a stop in the same second as the start (the paused player's sleep screen closed for a sleep, the
 * fade back up begun) found no pid yet, and the light came back on under the sleep screen for the whole sleep
 * (11-25 14:22, 11-26 00:40 and 14:46: an hour each, battery.tsv's LIGHT asleep). */
/* Asleep (light_sleeping to light_woke: power 1 to power 0), nothing here writes the light: powerd has put it out
 * for the sleep screen, and any level set then lights it for the whole sleep. A level asked for meanwhile is kept
 * (wake_to) and set at the wake. 2026-11-17, the user: "it went to sleep again with the front light on": a podcast
 * playing, dimmed to 1; at the sleep the lock went over the player, and a tick later player_light_front ("the player
 * isn't in front") faded it back up to 9, after power 1 (#51's fix only stopped a fade already under way). */
static int asleep, wake_to = -1;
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
		 "; do read t < " FADE_TOK " 2>/dev/null; [ \"$t\" = %u ] || exit 0; lipc-set-prop com.lab126.powerd flIntensity $v; usleep %ld; done",
		 fade_n, us > 0 ? us : 0);
	run_bg(cmd);
	light_lv = to, fd_from = from, fd_to = to, fd_at = now_ms();
	if (light_asking) light_set_at = -1;
	light_note();
}
/* The level to come back to, kept in a file too (2026-11-13, the user: "When I listen to podcasts and it dims.. it will
 * stay dimmed"): in RAM only, a restart of the app while dimmed (a deploy, a crash, the app closed and opened) lost it,
 * and the next dim took 1 for the level: "back up to 1 (from 1)" ever after. Now config/light-base holds it from the
 * dim until the light is back (or a level is set by hand), and an app start with it there brings the light back
 * (light_restore_stale). A dim that catches a fade back up keeps the fade's end, not the level partway (24 → 20) */
static void base_path(char *p, size_t n) { snprintf(p, n, "%s/config/light-base", kapps_home); }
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
		if (!deferred(0, "off:")) lipc_set_bg("com.lab126.powerd", "flIntensity", "0");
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
/* (shell.c, power 1) the Kindle sleeps: nothing sets the light till the wake (above). A fade under way is stopped at
 * once (no loop setting the light under the sleep screen; 2026-11-13: the user wondered if the fade upset the sleep and
 * the lock's wake), and its end level kept for the wake (light_woke). Until 2026-11-16 (ticket #51: "backlight stayed
 * on when device went to sleep") its end level was written here: powerd had just put the light out for the sleep
 * screen and that lit it again (the paused player's sleep: its sleep screen closed first, the light fading back up to
 * 17, then the sleep: "the fade cut short, at 17") */
/* A step already sent when the fade stops (a lipc call is ~0.1 s) can still land after powerd put the light out: so a
 * fade stopped here is followed, 0.4 s on, by the light at 0, unless the Kindle woke meanwhile (FADE_TOK "asleep"
 * till then). Powerd's own level is then 0 too; the wake sets the one kept (light_woke). */
#define AFTER_STOP_OFF "usleep 400000; read t < " FADE_TOK " 2>/dev/null; [ \"$t\" = asleep ] && lipc-set-prop com.lab126.powerd flIntensity 0"
void light_sleeping(void) {
	asleep = 1, coming_at = -1e9;
	if (fd_from < 0 || now_ms() - fd_at >= LIGHT_FADE_MS + 1000) { write_file(FADE_TOK, "asleep\n"); return; }
	fd_from = -1;
	write_file(FADE_TOK, "asleep\n");   /* (the loop's next look ends it) */
	run_bg(AFTER_STOP_OFF);
	wake_to = fd_to;
	logm("light: the sleep: the fade stopped; %d at the wake", fd_to);
}
/* (rossini.h; awake.c's sleep_ask) a sleep is asked for: the players' sleep screens close first (their light back up),
 * and a fade begun now would race powerd putting the light out. Their levels wait for the wake instead */
void light_sleep_coming(void) {
	coming_at = now_ms();
	if (fd_from < 0 || now_ms() - fd_at >= LIGHT_FADE_MS + 1000) return;
	fade_stop();
	wake_to = fd_to;
	logm("light: a sleep asked for: the fade stopped; %d at the wake", fd_to);
}
/* (shell.c, the app closing awake) a fade under way would go on after us, into a sleep Amazon's side starts
 * (2026-11-27 11:33:44, back up to 11 as the app closed; the Kindle's own sleep at :47): its end level at once */
void light_closing(void) {
	if (asleep || fd_from < 0 || now_ms() - fd_at >= LIGHT_FADE_MS + 1000) return;
	fade_stop();
	char cmd[160];
	snprintf(cmd, sizeof(cmd), "usleep 200000; lipc-set-prop com.lab126.powerd flIntensity %d", fd_to);
	run_bg(cmd);
	logm("light: closing: the fade stopped; %d now", fd_to);
}
void light_woke(void) {   /* (shell.c, power 0) the level asked for while asleep, or where a fade the sleep stopped was going */
	asleep = 0, coming_at = -1e9;
	write_file(FADE_TOK, "0\n");
	if (wake_to < 0) return;
	char b[8];
	snprintf(b, sizeof(b), "%d", wake_to);
	lipc_set_bg("com.lab126.powerd", "flIntensity", b);
	logm("light: the wake: %d (asked for while asleep, or where the fade the sleep stopped was going)", wake_to);
	wake_to = -1;
}
void light_set(int n) {
	char b[16];
	if (lm_base >= 0 || lm_target >= 0) fade_stop();
	light_forget();   /* (by hand: this is the level now) */
	n = n < 0 ? 0 : n > light_mx ? light_mx : n;
	if (deferred(n, "the level")) { light_note(); return; }
	lipc_set_bg("com.lab126.powerd", "flAuto", "0");   /* (as the Brightness panel: no auto-brightness drifting) */
	snprintf(b, sizeof(b), "%d", n);
	lipc_set_bg("com.lab126.powerd", "flIntensity", b);
	light_lv = n;
	if (light_asking) light_set_at = -1;   /* (an answer on its way is older than this) */
	light_note();
	logm("light %d", n);
}
void icon_moon(double cx, double cy, double r, int g, int bg) {   /* a crescent */
	disc(cx, cy, r, g);
	disc(cx + r * 0.5, cy - r * 0.32, r * 0.86, bg);
}
/* the light's level as a picture (the user, 2026-11-06: "an icon that conveys 0-100 brightness visually instead of
 * through numbers"): a sun whose 8 rays are lit, clockwise from the top, in eighths of the level; off: a grey moon */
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
