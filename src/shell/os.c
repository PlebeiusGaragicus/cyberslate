/*
 * os.c — Typed OS service boundary implementation (src/shell/os.h).
 *
 * Wraps power/light policy, wake leases, MediaSession, netd_cli, and btd_cli so application code
 * under src/apps/ never formats raw daemon commands or reads hardware sysfs files directly.
 */
#include <stdio.h>
#include <string.h>

#include "cyberslate.h"
#include "media_session.h"
#include "os.h"
#include "player_ui.h"

/* ---- Frontlight & Warmth ---------------------------------------------------------------------------------------- */
int os_light_level(void) { return light_level(); }
int os_light_max(void) { return light_max(); }
void os_light_read(void) { light_read(); }
void os_light_set(int level) { light_set(level); }
void os_light_mode(int mode, const char *who) { light_mode(mode, who); }
int os_warmth_level(void) { return warmth_level(); }
int os_warmth_max(void) { return warmth_max(); }
void os_warmth_set(int level) { warmth_set(level); }
void os_warmth_ref(int on, const char *who) { warmth_ref(on, who); }

/* ---- Wake Leases & Power ---------------------------------------------------------------------------------------- */
void os_wake_acquire(const char *name, const char *why, double ttl_ms) { awake_lease_acquire(name, why, ttl_ms); }
void os_wake_release(const char *name) { awake_lease_release(name); }
int os_wake_held(const char *name) { return awake_lease_held(name); }
void os_sleep_now(const char *who, const char *why) { awake_sleep(who, why); }

/* ---- Media Session ---------------------------------------------------------------------------------------------- */
void os_media_claim(const char *who, unsigned keep_mask) { media_claim(who, keep_mask); }
void os_media_quiet(const char *who) { media_quiet(who); }
void os_media_back(const char *who) { media_back(who); }
void os_media_stop_all(const char *why) { media_stop_all(why); }
int os_media_is_playing(void) { return media_is_playing(); }
int os_media_route_button(int avrcp_code) { return media_route_button(avrcp_code); }

/* ---- Wi-Fi Network Service -------------------------------------------------------------------------------------- */
int os_net_available(void) { return netd_active(); }
int os_net_on(void) { return netd_active() ? netd_cmd("on", NULL, 0) : -1; }
int os_net_off(void) { return netd_active() ? netd_cmd("off", NULL, 0) : -1; }
int os_net_ensure(void) { return netd_active() ? netd_cmd("ensure", NULL, 0) : -1; }
int os_net_scan(void) { return netd_active() ? netd_cmd("scan", NULL, 0) : -1; }

int os_net_join(int netid) {
	if (!netd_active()) return -1;
	char cmd[48];
	snprintf(cmd, sizeof(cmd), "join %d", netid);
	return netd_cmd(cmd, NULL, 0);
}

int os_net_reconnect(int netid) {
	if (!netd_active()) return -1;
	char cmd[48];
	snprintf(cmd, sizeof(cmd), "reconnect %d", netid);
	return netd_cmd(cmd, NULL, 0);
}

int os_net_forget(int netid) {
	if (!netd_active()) return -1;
	char cmd[48];
	snprintf(cmd, sizeof(cmd), "forget %d", netid);
	return netd_cmd(cmd, NULL, 0);
}

int os_net_add_file(const char *path, char *reply, size_t n) {
	if (!netd_active() || !path || !*path) return -1;
	char cmd[1400];
	snprintf(cmd, sizeof(cmd), "add-file %s", path);
	return netd_cmd(cmd, reply, n);
}

int os_net_dump(char *out, size_t n) { return netd_active() ? netd_dump(out, n) : -1; }

/* ---- Bluetooth Service ------------------------------------------------------------------------------------------ */
int os_bt_available(void) { return btd_active(); }
int os_bt_set_radio(int on) { return btd_active() ? btd_cmd(on ? "on" : "off", NULL, 0) : -1; }

int os_bt_scan(int secs) {
	if (!btd_active()) return -1;
	char cmd[32];
	snprintf(cmd, sizeof(cmd), "scan %d", secs > 0 ? secs : 15);
	return btd_cmd(cmd, NULL, 0);
}

int os_bt_scan_stop(void) { return btd_active() ? btd_cmd("scan-stop", NULL, 0) : -1; }

int os_bt_pair(const char *addr) {
	if (!btd_active() || !addr || !*addr) return -1;
	char cmd[64];
	snprintf(cmd, sizeof(cmd), "pair %s", addr);
	return btd_cmd(cmd, NULL, 0);
}

int os_bt_connect(const char *addr, int slot) {
	if (!btd_active() || !addr || !*addr) return -1;
	char cmd[64];
	if (slot > 0) snprintf(cmd, sizeof(cmd), "connect %s %d", addr, slot);
	else snprintf(cmd, sizeof(cmd), "connect %s", addr);
	return btd_cmd(cmd, NULL, 0);
}

int os_bt_disconnect(const char *addr) {
	if (!btd_active() || !addr || !*addr) return -1;
	char cmd[64];
	snprintf(cmd, sizeof(cmd), "disconnect %s", addr);
	return btd_cmd(cmd, NULL, 0);
}

int os_bt_forget(const char *addr) {
	if (!btd_active() || !addr || !*addr) return -1;
	char cmd[64];
	snprintf(cmd, sizeof(cmd), "forget %s", addr);
	return btd_cmd(cmd, NULL, 0);
}

int os_bt_route(const char *mode) {
	if (!btd_active() || !mode || !*mode) return -1;
	char cmd[32];
	snprintf(cmd, sizeof(cmd), "route %s", mode);
	return btd_cmd(cmd, NULL, 0);
}

int os_bt_swap(void) { return btd_active() ? btd_cmd("swap", NULL, 0) : -1; }

int os_bt_pin(int slot, const char *addr_or_none) {
	if (!btd_active() || slot <= 0 || !addr_or_none || !*addr_or_none) return -1;
	char cmd[64];
	snprintf(cmd, sizeof(cmd), "pin %d %s", slot, addr_or_none);
	return btd_cmd(cmd, NULL, 0);
}

int os_bt_dump(char *out, size_t n) { return btd_active() ? btd_dump(out, n) : -1; }
