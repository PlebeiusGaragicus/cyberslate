/*
 * os.c — Typed OS service boundary implementation (src/shell/os.h).
 *
 * Wraps display orientation, power/light policy, wake leases, MediaSession, netd_cli/wifi/radio,
 * btd_cli, and navigation so application code under src/apps/ never formats raw daemon commands
 * or reads hardware sysfs files directly.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "call.h"
#include "cyberslate.h"
#include "media_session.h"
#include "os.h"
#include "player_ui.h"
#include "pyapp.h"

/* ---- Display & Orientation -------------------------------------------------------------------------------------- */
int os_display_orient(void) {
	return (fb_rotate == OS_ORIENT_PORTRAIT_RH || fb_rotate == OS_ORIENT_PORTRAIT_LH) ? fb_rotate : OS_ORIENT_LANDSCAPE;
}

int os_display_set_orient(int orient) {
	if (orient != OS_ORIENT_LANDSCAPE && orient != OS_ORIENT_PORTRAIT_RH && orient != OS_ORIENT_PORTRAIT_LH) return -1;
	return ui_set_rotate(orient);
}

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

int os_mic_hot(void) {
	return pyapp_capture_active() || pyapp_mic_recording() || pyapp_record_early_on() ||
	       dictate_state() == 1 || call_mic_hot();
}

void os_mic_sync(void) { light_mic_pulse(os_mic_hot()); }

/* ---- Accelerometer (KX122 / Linux input sysfs) ------------------------------------------------------------------ */
int os_accel_read(double *gx, double *gy, double *gz) {
	if (gx) *gx = 0;
	if (gy) *gy = 0;
	if (gz) *gz = 0;
	const char *ov = getenv("CYBERSLATE_ACCEL");
	if (ov && *ov) {
		double x = 0, y = 0, z = 0;
		if (sscanf(ov, "%lf,%lf,%lf", &x, &y, &z) == 3) {
			if (gx) *gx = x;
			if (gy) *gy = y;
			if (gz) *gz = z;
			return 0;
		}
		return -1;
	}
#ifdef __linux__
	static char xyz_path[128];
	static int probed;
	if (!probed) {
		probed = 1;
		for (int i = 0; i < 16; i++) {
			char p[128];
			snprintf(p, sizeof(p), "/sys/class/input/input%d/xyz", i);
			if (access(p, R_OK) == 0) {
				snprintf(xyz_path, sizeof(xyz_path), "%s", p);
				break;
			}
		}
	}
	if (!xyz_path[0]) return -1;
	char b[96] = "";
	if (read_file(xyz_path, b, sizeof(b)) <= 0) return -1;
	const char *px = strstr(b, "x:"), *py = strstr(b, "y:"), *pz = strstr(b, "z:");
	if (!px || !py || !pz) return -1;
	double rx = atoi(px + 2) / 16384.0;
	double ry = atoi(py + 2) / 16384.0;
	double rz = atoi(pz + 2) / 16384.0;
	int orient = os_display_orient();
	double sx = rx, sy = ry;
	if (orient == OS_ORIENT_PORTRAIT_RH) sx = ry, sy = -rx;
	else if (orient == OS_ORIENT_PORTRAIT_LH) sx = -ry, sy = rx;
	if (gx) *gx = sx;
	if (gy) *gy = sy;
	if (gz) *gz = rz;
	return 0;
#else
	return -1;
#endif
}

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
int os_media_play(void) { return media_route_button(OS_MEDIA_PLAY); }
int os_media_pause(void) { return media_route_button(OS_MEDIA_PAUSE); }
int os_media_route_button(int avrcp_code) { return media_route_button(avrcp_code); }

/* ---- Wi-Fi Network & Radio Policy ------------------------------------------------------------------------------- */
int os_net_available(void) { return netd_active(); }
int os_net_status(int *radio_out) {
	if (!netd_active()) return -1;
	return netd_status(radio_out, NULL, 0, NULL, NULL, 0, NULL, 0);
}
int os_net_online(void) { return wifi_online(); }
int os_net_ip(char *out, size_t n) { return wifi_ip(out, n); }
void os_net_auto_on(void) { wifi_auto_on(); }
void os_net_need(const char *who, double ms, int user) { wifi_need_for(who, ms, user); }
int os_net_held(void) { return wifi_held(); }
const char *os_net_mode_held(void) { return wifi_mode_held(); }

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

int os_radio_mode(void) { return radio_mode(); }
long os_radio_mode_since(void) { return radio_mode_since(); }
void os_radio_mode_set(int mode, const char *who) { radio_mode_set(mode, who); }

/* ---- Bluetooth Service ------------------------------------------------------------------------------------------ */
int os_bt_available(void) { return btd_active(); }
const char *os_bt_mode_held(void) { return bt_mode_held(); }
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

/* ---- Navigation & App Settings ---------------------------------------------------------------------------------- */
void os_open(const char *target) {
	if (target && *target) cyberslate_open(target);
}

int os_app_settings_open(const char *app_id) {
	return app_id && *app_id ? apps_info(app_id) : 0;
}
