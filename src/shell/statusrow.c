/*
 * statusrow.c — the system's sync (docs/device-contract.md), behind the control center's Sync button (status.c's
 * status_sync).
 *
 * The core sync is what the owner never thinks of: Messages (White Noise: `wnkit.sh check`: start, catch up, unread
 * count, stop), the to-do list and calendar and the recordings waiting (the Python apps in CORE: their own syncs,
 * pyapp_sync_now), and the sleep face's data. It runs by itself when Apps or a synced app opens AUTO_SYNC_S (6 h)
 * after the last one, and at the charger, unless Wi-Fi is held off (srow_sync_if_stale, srow_sync_charger).
 * The control center's Sync, and only it, pulls everything: every Python app with a sync of its own and Podcasts'
 * feeds (podcasts_sync, whose downloads go on in the background), for before a trip; it overrides a Wi-Fi hold.
 * Either runs side by side with a 75 s cap; Wi-Fi is held via wifi_need.c for a minute after. Writes
 * cache/today-synced as "EPOCH ok|failed" (read by the Today sleep screen). Driven by cyberslate.c's prog_tick via
 * srow_sync_tick so sync continues regardless of which app is in front.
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
#include "cyberslate.h"

#define AUTO_SYNC_S (6 * 3600)   /* auto-sync when opening Apps or a synced app if the last sync is at least 6 h old */
#define BURST_MAX_MS 75000.0      /* a sync gives up after this (Wi-Fi never came, a relay hung) */

static int burst, cal_started, cal_done, wn_started, wn_done, burst_bad, burst_gen;   /* the sync */
static int burst_all;   /* this one is the owner's: everything, not the core alone */
static const char *const CORE[] = {"calendar", "journal"};   /* the to-do list and calendar; the recordings waiting */
static int is_core(const char *id) {
	for (size_t i = 0; i < sizeof(CORE) / sizeof(*CORE); i++)
		if (!strcmp(id, CORE[i])) return 1;
	return !strcmp(id, screensaver_mode());   /* (the sleep face's data) */
}
static int sync_result = -1;   /* the last sync: 1 good, 0 bad, -1 none yet (the arrows' ✓ / !) */
static double burst_t0;
static void (*sync_changed)(void);   /* (status.c: the panel redraws) */
static const char *wn_data(void) { return env_or("WNKIT_DATA", "/var/local/whitenoise-kit"); }
int wn_unread_count(void) {   /* White Noise's unread messages (-1: not set up, or not Messages' protocol), for its tile */
	static char cpath[600];
	static time_t cmt = -1;
	static off_t csz = -1;
	static int cval = -1;
	char p[600], b[32] = "";
	if (strcmp(messages_proto(), "whitenoise")) return -1;
	snprintf(p, sizeof(p), "%s/unread", wn_data());
	struct stat st;
	if (stat(p, &st) != 0) { cpath[0] = 0; cmt = -1; csz = -1; return -1; }
	if (!strcmp(cpath, p) && cmt == st.st_mtime && csz == st.st_size) return cval;
	snprintf(cpath, sizeof(cpath), "%s", p);
	cmt = st.st_mtime, csz = st.st_size;
	cval = read_file(p, b, sizeof(b)) > 0 ? atoi(b) : -1;
	return cval;
}

/* ---- the sync ----------------------------------------------------------------------------------------------------- */
static time_t synced_at;
static time_t last_sync(void) {   /* cache/today-synced: "EPOCH ok|failed" (sets sync_result) */
	char p[600], b[48] = "";
	snprintf(p, sizeof(p), "%s/cache/today-synced", cs_home);
	if (read_file(p, b, sizeof(b)) <= 0) return 0;
	if (!burst) sync_result = strstr(b, "failed") ? 0 : strstr(b, "ok") ? 1 : -1;
	return synced_at = (time_t)atoll(b);
}
static void burst_end(const char *why, int bad) {
	burst = 0, burst_gen++;
	sync_result = !bad;
	char p[600], t[48];
	snprintf(p, sizeof(p), "%s/cache", cs_home);
	mkdir(p, 0755);
	snprintf(p, sizeof(p), "%s/cache/today-synced", cs_home);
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
	burst_all = user;
	logm("sync: starting (%s)", user ? "the owner's: everything" : "the core");
	wifi_need_on("the sync", user, 60000);   /* (on for it, even held off if the user asked: wifi_need.c) */
	if (sync_changed) sync_changed();
}
void srow_sync_now(void) { sync_start(1); }   /* (the control center's Sync: the user's) */
void srow_sync_charger(void) { if (!wifi_held()) sync_start(0); }   /* (cyberslate.h) plugged in: not while the user holds Wi-Fi off */
int srow_sync_if_stale(void) {   /* (cyberslate.h) a sync of everything if the last is AUTO_SYNC_S old; not while held off */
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
	static const char **ids;
	static int nids, capids;
	static double asked;
	if (!cal_started) {
		cal_started = 1, asked = now_ms();
		int need = pyapp_count();
		if (need > capids) {
			const char **ni = realloc(ids, (size_t)need * sizeof(*ids));
			if (ni) ids = ni, capids = need;
		}
		nids = 0;
		if (ids && capids > 0) pyapp_sync_ids(ids, &nids, capids);
		if (!burst_all) {   /* (the core alone: the rest sync when they are opened) */
			int k = 0;
			for (int i = 0; i < nids; i++)
				if (is_core(ids[i])) ids[k++] = ids[i];
			nids = k;
		}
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
	if (!pod_started) {   /* (the owner's: Podcasts' feeds too, open or closed: its own fetching keeps Wi-Fi; not waited for) */
		pod_started = 1;
		if (burst_all) podcasts_sync();
	}
	if (!wn_started) {
		wn_started = 1;
		char p[600];
		snprintf(p, sizeof(p), "%s/unread", wn_data());
		if (exists(p) && !strcmp(messages_proto(), "whitenoise")) {   /* only contact relays once White Noise is
						set up and selected as Messages' protocol */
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

/* ---- Apps' hooks: sync on open or resume when the last sync is AUTO_SYNC_S old ------------------------------------ */
void srow_enter(void) {   /* (the light: status.c's status_setup and its minute, in the background) */
	srow_sync_if_stale();   /* (else the cache, Wi-Fi as it is: the panel syncs) */
}
void srow_resume(void) { srow_enter(); }
