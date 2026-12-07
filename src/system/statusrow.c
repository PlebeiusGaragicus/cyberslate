/*
 * statusrow.c — the CyberSlate's sync, the control center's Sync row (status.c's status_sync). Until 2026-11-10 this was
 * the row of switches along Apps' bottom (Wi-Fi · sync | SSH | Bluetooth | the light, 2026-11-06/07, and its Light
 * popup); the user, 2026-11-10: "a wifi and battery indicator that's also a shortcut for "system" controls ... more
 * standard across our apps", and the row was replaced by the header's indicator (status.c), the same on Apps as in
 * every app. What stays here:
 *   THE SYNC: the Python apps' own syncs (pyapp_sync_now: Calendar's feeds and To-do), White Noise (`wnkit.sh check`: start, catch up,
 *     unread count, stop) and Podcasts' feeds (podcasts_sync, 2026-11-14: its downloads go on after) side by side,
 *     done in ≤ 75 s; Wi-Fi is a need of the sync's (wifi_need.c: off a minute after, unless something else needs it).
 *     It runs by itself when Apps or an app with synced data opens AUTO_SYNC_S (6 h) after the last, not while the
 *     user holds Wi-Fi off (srow_sync_if_stale), and from the panel's Sync row (the user's: even held off). cache/today-synced: "EPOCH ok|failed" (the Today sleep
 *     screen's data come from it). cyberslate.c's prog_tick runs srow_sync_tick, so a sync goes on while an app is
 *     in front.
 * (The light was here too until 2026-11-13: light.c now, shared with Bitchit; this file is the CyberSlate's only.)
 */
#include <math.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include "icons.h"
#include "player_ui.h"
#include "rossini.h"

#define AUTO_SYNC_S (6 * 3600)   /* opening Apps or an app with synced data syncs by itself when the last sync is this old
				    (a day until 2026-11-14; the user: "if its data is 6+ hours old it can wake wifi and try to sync") */
#define BURST_MAX_MS 75000.0      /* a sync gives up after this (Wi-Fi never came, a relay hung) */

static int burst, cal_started, cal_done, wn_started, wn_done, burst_bad, burst_gen;   /* the sync */
static int sync_result = -1;   /* the last sync: 1 good, 0 bad, -1 none yet (the arrows' ✓ / !) */
static double burst_t0;
static void (*sync_changed)(void);   /* (status.c: the panel redraws) */
static const char *wn_data(void) { return env_or("WNKIT_DATA", "/var/local/whitenoise-kit"); }
int wn_unread_count(void) {   /* White Noise's unread messages (-1: not set up, or not Messages' protocol), for its tile */
	char p[600], b[32] = "";
	if (strcmp(messages_proto(), "whitenoise")) return -1;
	snprintf(p, sizeof(p), "%s/unread", wn_data());
	return read_file(p, b, sizeof(b)) > 0 ? atoi(b) : -1;
}

/* ---- the sync ----------------------------------------------------------------------------------------------------- */
static time_t synced_at;
static time_t last_sync(void) {   /* cache/today-synced: "EPOCH ok|failed" (sets sync_result) */
	char p[600], b[48] = "";
	snprintf(p, sizeof(p), "%s/cache/today-synced", kapps_home);
	if (read_file(p, b, sizeof(b)) <= 0) return 0;
	if (!burst) sync_result = strstr(b, "failed") ? 0 : strstr(b, "ok") ? 1 : -1;
	return synced_at = (time_t)atoll(b);
}
static void burst_end(const char *why, int bad) {
	burst = 0, burst_gen++;
	sync_result = !bad;
	char p[600], t[48];
	snprintf(p, sizeof(p), "%s/cache", kapps_home);
	mkdir(p, 0755);
	snprintf(p, sizeof(p), "%s/cache/today-synced", kapps_home);
	snprintf(t, sizeof(t), "%lld %s", (long long)time(NULL), bad ? "failed" : "ok");
	write_file(p, t);
	synced_at = time(NULL);
	logm("sync %s%s (%.0f s)", why, bad ? ", not all of it" : "", (now_ms() - burst_t0) / 1000);
	wifi_need_off("the sync");   /* (a minute more; Podcasts' downloads it started keep Wi-Fi while they go) */
	if (top() == &apps_screen) redraw(RD_FAST);   /* (Messages' unread count) */
	if (sync_changed) sync_changed();
}
static void burst_check(void) {
	if (burst && cal_done && wn_done) burst_end("done", burst_bad);
}
static void cal_synced(int ok) {
	if (!burst) return;   /* (a sync given up on: its result is in) */
	cal_done = 1;
	logm("sync: the apps' own %s", ok ? "synced" : "didn't all sync");
	if (ok) wifi_note_online();   /* (the internet answered) */
	else burst_bad = 1;
	burst_check();
}
static void wn_checked(int st, const char *out, void *ctx) {
	char l[120];
	snprintf(l, sizeof(l), "%s", out ? out : "");
	l[strcspn(l, "\n")] = 0;
	logm("sync: white noise (%d): %s", st, l);
	if (!burst || (int)(intptr_t)ctx != burst_gen) return;   /* (a sync given up on: its result is in) */
	wn_done = 1;
	if (st == 0 && strstr(l, " OK")) wifi_note_online();   /* ("unread N OK …": the relays answered) */
	else if (st != 0 || strncmp(l, "unread - ", 9) || strstr(l, "error")) burst_bad = 1;   /* (not "unread - nokey" &c.:
		not set up to sync, nothing failed) */
	burst_check();
}
static int pod_started;
static void sync_start(int user) {
	if (burst) return;
	if (wifi_mode_held()) { logm("sync: not started: %s holds Wi-Fi off (the schedule waits)", wifi_mode_held()); return; }
	burst = 1, cal_started = cal_done = wn_started = wn_done = pod_started = burst_bad = 0, burst_t0 = now_ms();
	logm("sync: starting%s", user ? " (the user's)" : "");
	wifi_need_on("the sync", user, 60000);   /* (on for it, even held off if the user asked: wifi_need.c) */
	if (sync_changed) sync_changed();
}
void srow_sync_now(void) { sync_start(1); }   /* (the control center's Sync: the user's) */
void srow_sync_charger(void) { if (!wifi_held()) sync_start(0); }   /* (rossini.h) plugged in: not while the user holds Wi-Fi off */
int srow_sync_if_stale(void) {   /* (rossini.h) a sync of everything if the last is AUTO_SYNC_S old; not while held off */
	if (burst || wifi_held() || time(NULL) - last_sync() < AUTO_SYNC_S) return 0;
	logm("sync: the last one is over %d h old", AUTO_SYNC_S / 3600);
	sync_start(0);
	return 1;
}
int srow_syncing(void) { return burst; }
int srow_sync_result(void) { return sync_result; }
time_t srow_synced_at(void) { return synced_at ? synced_at : last_sync(); }
int srow_sync_look(void) {   /* everything the arrows' drawing depends on: turning (its step), ✓, ! */
	return burst ? 10 + (int)(now_ms() / 500) % 4 : sync_result + 1;
}
void srow_on_sync_changed(void (*f)(void)) { sync_changed = f; }
/* (main.c's tick, once a second: the sync goes on whatever is in front) */
void srow_sync_tick(void) {
	if (!burst) return;
	if (now_ms() - burst_t0 > BURST_MAX_MS) { burst_end("gave up", 1); return; }
	if (!wifi_online()) return;
	/* the Python apps' own syncs (Calendar's: its feeds and its To-do): each asked once, then watched until none runs */
	static const char *ids[8];
	static int nids;
	static double asked;
	if (!cal_started) {
		cal_started = 1, asked = now_ms();
		pyapp_sync_ids(ids, &nids, 8);
		for (int i = 0; i < nids; i++) pyapp_sync_now(ids[i]);
		if (!nids) cal_done = 1;
	} else if (!cal_done && now_ms() - asked > 1500) {
		int busy = 0, bad = 0;
		for (int i = 0; i < nids; i++) {
			int b, r = pyapp_sync_state(ids[i], &b);
			busy |= b, bad |= r == 0;
		}
		if (!busy) cal_synced(!bad);
	}
	if (!pod_started) {   /* (Podcasts' feeds too, open or closed: its own fetching keeps Wi-Fi; not waited for) */
		pod_started = 1;
		podcasts_sync();
	}
	if (!wn_started) {
		wn_started = 1;
		char p[600];
		snprintf(p, sizeof(p), "%s/unread", wn_data());
		if (exists(p) && !strcmp(messages_proto(), "whitenoise")) {   /* (White Noise is set up here, and chosen: no
						relays before then, the user 2026-11-11) */
			char cmd[700];
			snprintf(cmd, sizeof(cmd), "sh %s check 2>&1", env_or("WNKIT_SH", "/mnt/us/whitenoise/wnkit.sh"));
			spawn(cmd, wn_checked, (void *)(intptr_t)burst_gen);
		} else wn_done = 1;
	}
	burst_check();
}

/* the control center's Sync row (status.c; cyberslate.c's prog_init sets status_sync to it) */
const StatusSync srow_status_sync = {srow_sync_now, srow_syncing, srow_sync_result, srow_sync_look, srow_synced_at,
				     srow_on_sync_changed, sync_icon};

/* ---- Apps' hooks: a sync when it opens or comes back and the last is a day old ------------------------------------ */
void srow_enter(void) {   /* (the light: status.c's status_setup and its minute, in the background) */
	srow_sync_if_stale();   /* (else the cache, Wi-Fi as it is: the panel syncs) */
}
void srow_resume(void) { srow_enter(); }
