/*
 * os.h — Narrow OS service boundary exposed to C applications (src/apps/).
 *
 * Applications talk to hardware, orientation, power/light policy, wake leases, media ownership,
 * Wi-Fi, Bluetooth, and cross-app navigation strictly through these typed OS services — never raw
 * daemon command strings or /sys/.
 */
#ifndef CYBERSLATE_OS_H
#define CYBERSLATE_OS_H
#include <stddef.h>

/* ---- Display & Orientation (src/toolkit/ui.c) ---- */
enum {
	OS_ORIENT_LANDSCAPE   = 0,   /* buttons on bottom edge (1680x1264, primary OS mode) */
	OS_ORIENT_PORTRAIT_RH = 1,   /* buttons on right edge (1264x1680) */
	OS_ORIENT_PORTRAIT_LH = 3,   /* buttons on left edge (1264x1680) */
};
int os_display_orient(void);
int os_display_set_orient(int orient);

/* ---- Frontlight & Warmth (src/boot/light.c) ---- */
int os_light_level(void);
int os_light_max(void);
void os_light_read(void);
void os_light_set(int level);
void os_light_mode(int mode, const char *who);
int os_warmth_level(void);
int os_warmth_max(void);
void os_warmth_set(int level);
void os_warmth_ref(int on, const char *who);
int os_mic_hot(void);
void os_mic_sync(void);

/* ---- Accelerometer (KX122 / Linux input sysfs, screen frame) ---- */
/* Reads 3-axis acceleration in g:
 *   gx: +right / -left along screen width
 *   gy: +down  / -up   along screen height
 *   gz: perpendicular  (-1.0 g when lying flat face-up)
 * Returns 0 on success, -1 when no accelerometer is available. */
int os_accel_read(double *gx, double *gy, double *gz);

/* ---- Wake Leases & Power (src/boot/awake.c) ---- */
void os_wake_acquire(const char *name, const char *why, double ttl_ms);
void os_wake_release(const char *name);
int os_wake_held(const char *name);
void os_sleep_now(const char *who, const char *why);

/* ---- Media Session (src/shell/media_session.c) ---- */
enum {
	OS_MEDIA_TOGGLE    = 0,   /* AVRCP single-button toggle */
	OS_MEDIA_PAUSE     = 1,   /* idempotent Pause (paused stays paused) */
	OS_MEDIA_STOP      = 2,   /* Stop / Pause */
	OS_MEDIA_SKIP_FWD  = 3,   /* AVRCP Next / >> */
	OS_MEDIA_SKIP_BACK = 4,   /* AVRCP Prev / << */
	OS_MEDIA_PLAY      = 5,   /* idempotent Play (playing stays playing) */
	OS_MEDIA_SEEK_FWD  = 6,   /* >> time skip forward (never changes tracks) */
	OS_MEDIA_SEEK_BACK = 7,   /* << time skip back (never changes tracks) */
};
void os_media_claim(const char *who, unsigned keep_mask);
void os_media_quiet(const char *who);
void os_media_back(const char *who);
void os_media_stop_all(const char *why);
int os_media_is_playing(void);
int os_media_play(void);
int os_media_pause(void);
int os_media_route_button(int avrcp_code);

/* ---- Wi-Fi Network & Radio Policy (src/boot/{netd_cli,wifi,wifi_need,radio}.c) ---- */
int os_net_available(void);
int os_net_status(int *radio_out);
int os_net_online(void);
int os_net_ip(char *out, size_t n);
void os_net_auto_on(void);
void os_net_need(const char *who, double ms, int user);
int os_net_held(void);
const char *os_net_mode_held(void);
int os_net_on(void);
int os_net_off(void);
int os_net_ensure(void);
int os_net_scan(void);
int os_net_join(int netid);
int os_net_reconnect(int netid);
int os_net_forget(int netid);
int os_net_add_file(const char *path, char *reply, size_t n);
int os_net_dump(char *out, size_t n);

int os_radio_mode(void);
long os_radio_mode_since(void);
void os_radio_mode_set(int mode, const char *who);

/* ---- Bluetooth Service (src/boot/btd_cli.c) ---- */
int os_bt_available(void);
const char *os_bt_mode_held(void);
int os_bt_set_radio(int on);
int os_bt_scan(int secs);
int os_bt_scan_stop(void);
int os_bt_pair(const char *addr);
int os_bt_connect(const char *addr, int slot);   /* slot <= 0: auto */
int os_bt_disconnect(const char *addr);
int os_bt_forget(const char *addr);
int os_bt_route(const char *mode);               /* "both" | "1" | "2" */
int os_bt_swap(void);
int os_bt_pin(int slot, const char *addr_or_none);
int os_bt_dump(char *out, size_t n);

/* ---- Navigation & App Settings (src/shell/cyberslate.c, app_info.c) ---- */
void os_open(const char *target);
int os_app_settings_open(const char *app_id);

#endif
