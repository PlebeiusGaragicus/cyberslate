/*
 * os.h — Narrow OS service boundary exposed to C applications (src/apps/).
 *
 * Applications talk to hardware, power/light policy, wake leases, media ownership, Wi-Fi, and
 * Bluetooth strictly through these typed OS services — never raw daemon command strings or /sys/.
 */
#ifndef CYBERSLATE_OS_H
#define CYBERSLATE_OS_H
#include <stddef.h>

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

/* ---- Wake Leases & Power (src/boot/awake.c) ---- */
void os_wake_acquire(const char *name, const char *why, double ttl_ms);
void os_wake_release(const char *name);
int os_wake_held(const char *name);
void os_sleep_now(const char *who, const char *why);

/* ---- Media Session (src/shell/media_session.c) ---- */
void os_media_claim(const char *who, unsigned keep_mask);
void os_media_quiet(const char *who);
void os_media_back(const char *who);
void os_media_stop_all(const char *why);
int os_media_is_playing(void);
int os_media_route_button(int avrcp_code);

/* ---- Wi-Fi Network Service (src/boot/netd_cli.c) ---- */
int os_net_available(void);
int os_net_on(void);
int os_net_off(void);
int os_net_ensure(void);
int os_net_scan(void);
int os_net_join(int netid);
int os_net_reconnect(int netid);
int os_net_forget(int netid);
int os_net_add_file(const char *path, char *reply, size_t n);
int os_net_dump(char *out, size_t n);

/* ---- Bluetooth Service (src/boot/btd_cli.c) ---- */
int os_bt_available(void);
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

#endif
