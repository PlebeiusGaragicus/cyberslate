/*
 * cover.c — Apps › Utilities › Cover (2026-11-29, the user: "a utility where we can specify if we're using a cover or
 * not. I don't, so I want it off by default. A magnetic uncover might not use a swipe-to-unlock and send us right into
 * the cyberslate.. if I have a cover, but if not I need it to stay asleep in my pocket"). Two choices, saved as
 * KAPPS_HOME/config/startup.conf "cover=on|off" (off when there's none):
 *
 *   No cover  the cover's magnet sensor off: the kernel's eink_hall `hall_enable` 0 (drivers/char/eink_hall.c: its
 *             open and close events, which powerd wakes and sleeps on, are dropped), so only the power button wakes
 *             the Kindle. (2026-11-29 09:03–09:45, walking with things in a pocket: ~35 wakes "by the cover opened",
 *             each with our lock up for 10 s and the Wi-Fi and Bluetooth chip powered up and down: NOTES.)
 *             The driver still arms its interrupt as a wake source at every suspend (hall_suspend), so a magnet may
 *             still wake the SoC; a wake that powerd puts down to the cover anyway (outOfScreenSaver 6) is put back
 *             to sleep at once, before the lock's 10 s.
 *   Cover     the sensor on (Amazon's default): opening the cover wakes the Kindle straight to where it was, the lock
 *             opened without a slide, a pattern or a PIN (a press of the power button still asks: Utilities ›
 *             Unlock); closing it puts the Kindle to sleep (powerd's own).
 *
 * hall_enable is the kernel's, in RAM (1 at every power-on): written at the watcher's start (each power-on;
 * cyberslate.c's watch_started) and when the choice changes. Nothing on the root filesystem. The CyberSlate's only
 * (not in Bitchit's build: the PW4 keeps Amazon's cover behaviour).
 */
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#include "cfg.h"
#include "player_ui.h"
#include "rossini.h"

#define WAKE_COVER 6   /* (powerd's outOfScreenSaver number for the cover; 1 is the power button: awake.c) */

static const char *hall_path(void) { return env_or("ROSSINI_HALL", "/sys/devices/platform/eink_hall/hall_enable"); }
int cover_on(void) {
	char p[600], v[16];
	cfg_path(p, sizeof(p), "startup.conf");
	return cfg_get(p, "cover", v, sizeof(v)) && !strcmp(v, "on");
}
/* the sensor as the choice says; logged when it changes (WHY: who asks) */
void cover_apply(const char *why) {
	char now[8] = "";
	if (read_file(hall_path(), now, sizeof(now)) < 0) return;   /* (no sensor: the Mac, another Kindle) */
	const char *want = cover_on() ? "1" : "0";
	if (now[0] == want[0]) return;
	int fd = open(hall_path(), O_WRONLY | O_TRUNC);
	if (fd < 0 || write(fd, want, 1) != 1) logm("cover: %s: the magnet sensor couldn't be turned %s", why, cover_on() ? "on" : "off");
	else logm("cover: %s: the magnet sensor %s", why, cover_on() ? "on (a cover wakes and sleeps the Kindle)" : "off (No cover)");
	if (fd >= 0) close(fd);
}
/* (cyberslate.c's prog_woke, `power 0`, before the lock's time starts counting) SRC: what woke it, powerd's number */
void cover_woke(int src) {
	int disk = access(HIBERNATED, F_OK) == 0;
	unlink(HIBERNATED);
	if (src != WAKE_COVER) return;
	if (cover_on()) { lock_open("the cover opened (Settings › Cover)"); return; }
	/* (2026-12-06 16:30: out of hibernation, a press of the power button came as outOfScreenSaver 6, and this put the
	 * Kindle straight back to sleep. Out of a sleep that went to disk the number isn't trusted: the lock's own 10 s
	 * put a wake nobody wanted back to sleep) */
	if (disk) { logm("cover: outOfScreenSaver 6 out of hibernation, and No cover: taken as the power button"); return; }
	logm("cover: a wake by the magnet sensor, and Settings › Cover says No cover: back to sleep");
	player_sleep_kindle();
}

/* ---- Apps › Utilities › Cover ---------------------------------------------------------------------------------------- */
void icon_cover(double cx, double cy, double s, int g) {   /* the Kindle, its cover open to the left */
	round_frame(cx - s * 0.08, cy - s * 0.38, s * 0.44, s * 0.76, s * 0.07, s * 0.07, g);
	line(cx - s * 0.08, cy - s * 0.38, cx - s * 0.40, cy - s * 0.28, s * 0.07, g);
	line(cx - s * 0.40, cy - s * 0.28, cx - s * 0.40, cy + s * 0.28, s * 0.07, g);
	line(cx - s * 0.40, cy + s * 0.28, cx - s * 0.08, cy + s * 0.38, s * 0.07, g);
}
static const struct { const char *name, *what; } MODES[] = {
	{"No cover", "The cover's magnet sensor is off: only the power button wakes the Kindle. Something magnetic in a "
		     "pocket or a bag does nothing."},
	{"Cover", "Opening the cover wakes the Kindle where you left off, with no unlock. Closing it puts the Kindle to "
		  "sleep."},
};
enum { HOT_MODE0 = 10 };
#define CARD_Y (HEADER_H + 96)
#define CARD_H 190.0
static void cv_draw(void) {
	clear_screen(WHITE);
	header("Cover", NULL, 0);
	text_box(SANS, 10.5, MARGIN, HEADER_H + 20, DW - 2 * MARGIN, 56, LEFT, DARK, "Is there a sleep cover on this Kindle?");
	int cur = cover_on();
	for (int i = 0; i < 2; i++) {
		double y = CARD_Y + i * (CARD_H + 20), x = MARGIN, w = DW - 2 * MARGIN;
		int on = cur == i;
		round_frame(x, y, w, CARD_H, 20, on ? 4 : 2, on ? BLACK : LIGHT);
		ring(x + 46, y + 48, 16, 3, BLACK);
		if (on) disc(x + 46, y + 48, 9, BLACK);
		text_box(SEMI, 13, x + 84, y + 18, w - 110, 60, LEFT, BLACK, MODES[i].name);
		text_wrap(SANS, 9.5, x + 84, y + 76, w - 110, 4, 0, LEFT, DARK, MODES[i].what);
		hot(HOT_MODE0 + i, x, y, w, CARD_H, 20);
	}
	text_wrap(SANS, 9.5, MARGIN, DH - 160, DW - 2 * MARGIN, 3, 0, CENTRE, GRAY, "Takes effect at once. A wake by the power button still asks for Unlock's slide, pattern or PIN.");
}
static void cv_event(const Ev *e) {
	if (e->type != EV_TAP) return;
	if (e->hot == HOT_BACK) { pop(); return; }
	if (e->hot < HOT_MODE0 || e->hot >= HOT_MODE0 + 2) return;
	int on = e->hot - HOT_MODE0;
	char p[600];
	cfg_path(p, sizeof(p), "startup.conf");
	cfg_set(p, "cover", on ? "on" : "off");
	logm("cover: %s", on ? "Cover" : "No cover");
	cover_apply("Settings › Cover");
	redraw(RD_FAST);
}
Screen cover_screen = {.name = "cover", .draw = cv_draw, .event = cv_event};
