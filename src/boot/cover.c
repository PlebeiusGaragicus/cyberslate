/*
 * cover.c — Magnetic sleep-cover runtime (Settings › Display: app_display.c). Saved in
 * CYBERSLATE_HOME/config/startup.conf as "cover=on|off" (defaults to off):
 *
 *   Off  disables the cover magnet sensor via eink_hall `hall_enable` 0 (drivers/char/eink_hall.c drops open and close
 *        events so stray magnets in a pocket or bag cannot wake the slate; only the power button wakes it). Because
 *        hall_suspend still arms the wake interrupt at suspend, any outOfScreenSaver 6 wake that powerd still
 *        attributes to the cover is sent straight back to sleep before the lock screen's 10 s. Under cyberslate-powerd
 *        (Kindle and Kobo), powerd reads startup.conf live on every Hall sensor event.
 *   On   enables the sensor: opening the cover wakes straight to the last screen without asking for the lock
 *        (power-button wakes still ask: Settings › Unlock); closing puts the slate to sleep.
 *
 * hall_enable is volatile kernel state (resets to 1 on every boot), so cover_apply writes it at watcher startup
 * (cyberslate.c's watch_started) and whenever the setting changes. Writes nothing to the root filesystem.
 */
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#include "cfg.h"
#include "player_ui.h"
#include "cyberslate.h"

#define WAKE_COVER 6   /* (powerd's outOfScreenSaver number for the cover; 1 is the power button: awake.c) */

static const char *hall_path(void) { return env_or("CYBERSLATE_HALL", "/sys/devices/platform/eink_hall/hall_enable"); }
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
/* the sensor as the choice says; logged when it changes (WHY: who asks) */
void cover_apply(const char *why) {
	char now[8] = "";
	if (read_file(hall_path(), now, sizeof(now)) < 0) return;   /* (no sensor: the Mac, Kobo gpio-keys) */
	const char *want = cover_on() ? "1" : "0";
	if (now[0] == want[0]) return;
	int fd = open(hall_path(), O_WRONLY | O_TRUNC);
	if (fd < 0 || write(fd, want, 1) != 1) logm("cover: %s: the magnet sensor couldn't be turned %s", why, cover_on() ? "on" : "off");
	else logm("cover: %s: the magnet sensor %s", why, cover_on() ? "on (a cover wakes and sleeps the slate)" : "off (No cover)");
	if (fd >= 0) close(fd);
}
/* (cyberslate.c's prog_woke, `power 0`, before the lock's time starts counting) SRC: what woke it, powerd's number */
void cover_woke(int src) {
	int disk = access(HIBERNATED, F_OK) == 0;
	unlink(HIBERNATED);
	if (src != WAKE_COVER) return;
	if (cover_on()) { lock_open("the cover opened (Settings \xe2\x80\xba Display)"); return; }
	/* out of hibernation, a power-button press can arrive as outOfScreenSaver 6; don't trust the wake source
	 * after suspend-to-disk (an unintended wake still sleeps after the lock screen's 10 s) */
	if (disk) { logm("cover: outOfScreenSaver 6 out of hibernation, and No cover: taken as the power button"); return; }
	logm("cover: a wake by the magnet sensor, and Settings \xe2\x80\xba Display says No cover: back to sleep");
	player_sleep_kindle();
}
