/*
 * cover.c — Magnetic sleep-cover preference (Settings › Display: app_display.c). Saved in
 * CYBERSLATE_HOME/config/startup.conf as "cover=on|off" (defaults to off).
 *
 * Under cyberslate-powerd on Kobo, powerd reads startup.conf live on every Hall sensor event (and in Phase 2
 * directly manages gpio-keys Hall.deepslp_wake_en). When enabled, opening the cover wakes straight to the last
 * screen without asking for the lock (power-button wakes still ask: Settings › Unlock); closing puts the slate
 * to sleep. When disabled, any unexpected cover wake goes straight back to sleep.
 */
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "cfg.h"
#include "player_ui.h"
#include "cyberslate.h"

#define WAKE_COVER 6

int cover_on(void) {
	char p[600], v[16];
	cfg_path(p, sizeof(p), "startup.conf");
	return cfg_get(p, "cover", v, sizeof(v)) && !strcmp(v, "on");
}

void cover_set(int on) {
	char p[600];
	cfg_path(p, sizeof(p), "startup.conf");
	cfg_set(p, "cover", on ? "on" : "off");
	logm("cover: %s", on ? "Cover" : "No cover");
	cover_apply("Settings \xe2\x80\xba Display");
}

void cover_apply(const char *why) {
	if (powerd_active()) powerd_cmd("cover-sync", NULL, 0);
	/* Optional sysfs override for tests or kernels exposing a dedicated hall_enable node */
	const char *hp = getenv("CYBERSLATE_HALL");
	if (!hp || !*hp) return;
	char now[8] = "";
	if (read_file(hp, now, sizeof(now)) < 0) return;
	const char *want = cover_on() ? "1" : "0";
	if (now[0] == want[0]) return;
	int fd = open(hp, O_WRONLY | O_TRUNC);
	if (fd < 0 || write(fd, want, 1) != 1) logm("cover: %s: the magnet sensor couldn't be turned %s", why, cover_on() ? "on" : "off");
	else logm("cover: %s: the magnet sensor %s", why, cover_on() ? "on (a cover wakes and sleeps the slate)" : "off (No cover)");
	if (fd >= 0) close(fd);
}

void cover_woke(int src) {
	if (src != WAKE_COVER) return;
	if (cover_on()) { logm("cover: woken by the cover (Settings \xe2\x80\xba Display)"); return; }
	logm("cover: a wake by the magnet sensor, and Settings \xe2\x80\xba Display says No cover: back to sleep");
	player_sleep_kindle();
}
