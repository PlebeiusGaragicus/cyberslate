/*
 * os.c — Typed OS service boundary implementation (src/shell/os.h).
 *
 * Wraps display orientation, the mic light, sleep, MediaSession, the volume, the daemons' clients, wifi/radio,
 * LocalSend, transcripts, the models, Python apps, the shell's subcommands and navigation, so that application code
 * under src/apps/ never formats raw daemon commands or reads hardware sysfs files directly.
 */
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

#include "btstate.h"
#include "call.h"
#include "cyberslate.h"
#include "ical.h"
#include "llm_core.h"
#include "media_session.h"
#include "models.h"
#include "os.h"
#include "player_ui.h"
#include "pyapp.h"
#include "transcript.h"

/* ---- Display & Orientation -------------------------------------------------------------------------------------- */
int os_display_orient(void) {
	return (fb_rotate == OS_ORIENT_PORTRAIT_RH || fb_rotate == OS_ORIENT_PORTRAIT_LH) ? fb_rotate : OS_ORIENT_LANDSCAPE;
}

int os_display_set_orient(int orient) {
	if (orient != OS_ORIENT_LANDSCAPE && orient != OS_ORIENT_PORTRAIT_RH && orient != OS_ORIENT_PORTRAIT_LH) return -1;
	return ui_set_rotate(orient);
}

/* ---- Mic light: on while anything records ----------------------------------------------------------------------- */
static int mic_hot(void) {
	return pyapp_capture_active() || pyapp_mic_recording() || pyapp_record_early_on() ||
	       dictate_state() == 1 || call_mic_hot();
}

void os_mic_sync(void) { light_mic_pulse(mic_hot()); }
void os_light_night(int on, int warmth) { light_night(on, warmth); }

/* ---- Sleep ------------------------------------------------------------------------------------------------------ */
int os_awake(void) { return cyberslate_awake(); }
void os_sleep_timer_over(const char *who, const char *why) { awake_sleep(who, why); }

/* ---- A sound of the slate's own (os.h: os_click) -----------------------------------------------------------------
 * The Bluetooth daemon mixes a client's click over whatever it is playing, and plays it by itself when nothing is
 * (the players' helpers make theirs so: src/daemons/btd_pcm.h). The shell is such a client, for the presses no player
 * answers: 48 kHz stereo, one command and its samples. Sent without waiting: a daemon that does not take it is no
 * reason to hold the screen. */
#ifndef MSG_NOSIGNAL
#define MSG_NOSIGNAL 0
#endif
void os_click(int kind) {
	static const struct { double hz[2]; int ms; } S[] = {
		[OS_CLICK_PAGE] = {{1100, 0}, 24},      /* a tick */
		[OS_CLICK_SHOT] = {{1760, 1175}, 40},   /* two notes falling: a shutter */
	};
	static int fd = -1;
	static int16_t pcm[2 * 4800];
	if (kind < 0 || kind > OS_CLICK_SHOT || bt_state() != 2 || call_busy() || mic_hot()) return;
	int n = 0, per = 48 * S[kind].ms, fade = 48 * 6;
	for (int k = 0; k < 2 && S[kind].hz[k] > 0; k++)
		for (int i = 0; i < per && n < 4800; i++, n++) {
			double e = i < fade ? (double)i / fade : i > per - fade ? (double)(per - i) / fade : 1;
			pcm[2 * n] = pcm[2 * n + 1] = (int16_t)(7000 * e * sin(2 * M_PI * S[kind].hz[k] * i / 48000.0));
		}
	struct { uint32_t cmd, len; } hdr = {5, (uint32_t)n * 4u};   /* (BTD_PCM_CMD_CLICK) */
	for (int tries = 0; tries < 2; tries++) {
		if (fd < 0) {
			struct sockaddr_un sa = {.sun_family = AF_UNIX};
			snprintf(sa.sun_path, sizeof(sa.sun_path), "%s", env_or("CYBERSLATE_BTD_PCM", "/var/run/cyberslate/a2dp.pcm"));
			fd = socket(AF_UNIX, SOCK_STREAM, 0);
			if (fd < 0 || connect(fd, (struct sockaddr *)&sa, sizeof(sa)) != 0) {
				if (fd >= 0) close(fd), fd = -1;
				return;
			}
		}
		if (send(fd, &hdr, sizeof(hdr), MSG_DONTWAIT | MSG_NOSIGNAL) == (ssize_t)sizeof(hdr) &&
		    send(fd, pcm, (size_t)n * 4, MSG_DONTWAIT | MSG_NOSIGNAL) == (ssize_t)n * 4)
			return;
		close(fd), fd = -1;   /* (the daemon began again: once more, on a new connection) */
	}
}

/* ---- Accelerometer (KX122 / Linux input sysfs) ------------------------------------------------------------------ */
int os_accel_read(double *gx, double *gy, double *gz) {
	if (gx) *gx = 0;
	if (gy) *gy = 0;
	if (gz) *gz = 0;
	const char *ov = getenv("CYBERSLATE_ACCEL");   /* (the tests': "X,Y,Z", or a file that holds it, read each time) */
	if (ov && *ov) {
		double x = 0, y = 0, z = 0;
		char fb[96] = "";
		if (ov[0] == '/') ov = read_file(ov, fb, sizeof(fb)) > 0 ? fb : "";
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

/* ---- Media Session ---------------------------------------------------------------------------------------------- */
int os_media_is_playing(void) { return media_is_playing(); }
void os_audio_claim(const char *who, const OsPlayer *player) { media_claim(who, player); }
int os_vol_now(int own) { int h = headset_volume(); return h >= 0 ? h : own; }
float os_vol_gain(int own) { return headset_volume() >= 0 ? 1.0f : (float)(own * own) / 10000.0f; }
int os_vol_step(int *own, int dir) {
	if (headset_volume() >= 0) { headset_volume_step(dir); return 0; }
	int v = ((*own + 5) / 10 + (dir > 0 ? 1 : -1)) * 10;
	*own = v < 0 ? 0 : v > 100 ? 100 : v;
	return 1;
}
int os_media_by_hand;
int os_media_press(int avrcp_code) {
	os_media_by_hand = 1;
	int r = media_route_button(avrcp_code);
	os_media_by_hand = 0;
	return r;
}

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
const char *os_net_mode_held(void) { return wifi_mode_held(); }
int os_net_held(void) { return wifi_held(); }
const char *os_net_off_say(const char *otherwise) { return wifi_off_say(otherwise); }
void os_net_reached(void) { wifi_note_online(); }
void os_net_check(void) { wifi_check_soon(); }
void os_net_off(const char *why) { wifi_off(why); }
void os_net_joining(int active) { wifi_note_joining(active); }
void os_net_user_switch(int on) { if (wifi_user_switch) wifi_user_switch(on); }

int os_net_on(void) { return netd_active() ? netd_cmd("on", NULL, 0) : -1; }
int os_net_ensure(void) { return netd_active() ? netd_cmd("ensure", NULL, 0) : -1; }
int os_net_scan(const char *freqs) {
	if (!netd_active()) return -1;
	char c[160] = "scan", r[64];
	if (freqs && *freqs) snprintf(c, sizeof(c), "scan %s", freqs);
	if (netd_cmd(c, r, sizeof(r)) == 0) return 0;
	return !strcmp(r, "err busy") ? 1 : -1;
}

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
int os_net_heard(OsNetBss *b, int n, int max) {
	static char buf[24000];   /* (wpa_supplicant keeps 200 access points at the most, a line of under 100 bytes each) */
	char which[600] = "";
	if (!netd_active()) return -1;
	if (n > 32) n = 32;   /* (what a line to the daemon holds) */
	for (int i = 0, k = 0; i < n; i++) k += snprintf(which + k, sizeof(which) - k, "%s%s", i ? " " : "", b[i].bssid);
	if (netd_heard(which, buf, sizeof(buf)) != 0) return -1;
	int got = 0;
	for (char *sv, *l = strtok_r(buf, "\n", &sv); l; l = strtok_r(NULL, "\n", &sv)) {   /* B MAC FREQ LEVEL AGE TSF SSID */
		OsNetBss x = {0};
		int at = 0;
		if (sscanf(l, "B %17s %d %d %d %23s%n", x.bssid, &x.freq, &x.level, &x.age, x.tsf, &at) < 5) continue;
		snprintf(x.ssid, sizeof(x.ssid), "%s", l[at] ? l + at + 1 : "");
		int i = n > 0 ? 0 : got;
		while (n > 0 && i < n && strcmp(b[i].bssid, x.bssid)) i++;
		if (i < (n > 0 ? n : max)) b[i] = x, got++;
	}
	return got;
}
int os_net_ssid(char *out, size_t n) {
	if (!out || !n) return 0;
	out[0] = 0;
	if (netd_active()) netd_status(NULL, NULL, 0, NULL, out, n, NULL, 0);
	return out[0] != 0;
}

void os_sync_if_stale(void) { srow_sync_if_stale(); }
void os_ownnet(int on, const char *who) { ownnet_onoff_for(on, who); }
const OsOwnNet *os_ownnet_state(void) { return ownnet_state(); }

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

/* ---- Files from a phone ----------------------------------------------------------------------------------------- */
int os_receive(const LsAsk *ask, ls_done_fn done, void *ctx) { return localsend_receive(ask, done, ctx); }
int os_receive_move(const char *src, const char *dir, char *dst, size_t n) { return localsend_move(src, dir, dst, n); }
void os_receive_books(void) { localsend_books(); }
void os_receive_audiobooks(void) { localsend_audiobooks(); }

/* ---- A recording's transcript ----------------------------------------------------------------------------------- */
void os_transcript_dir(const char *key, char *dir, size_t n) { transcript_dir_of(key, dir, n); }
int os_transcript_prepare(const char *key, const char *title, const char *author, const char *app, const char *url,
			  const TrFile *f, int nf, double seconds, char *dir, size_t dn) {
	return transcript_prepare(key, title, author, app, url, f, nf, seconds, dir, dn);
}
int os_transcript_state(const char *dir, int *pct, char *why, size_t wn) { return transcript_state(dir, pct, why, wn); }
int os_transcript_start(const char *dir) { return transcript_start(dir); }
int os_transcript_busy(void) { return transcript_busy(); }
double os_transcript_time(const char *s) { return transcript_time_of(s); }

/* ---- The models ------------------------------------------------------------------------------------------------- */
int os_models(OsModel *o, int max) {   /* (cache/models.txt: ID \t NAME \t …; Claude's are in it too: not the Studio's) */
	char p[600], b[4096];
	int n = 0;
	snprintf(p, sizeof(p), "%s/cache/models.txt", cs_home);
	if (read_file(p, b, sizeof(b)) <= 0) return 0;
	for (char *sv, *l = strtok_r(b, "\n", &sv); l && n < max; l = strtok_r(NULL, "\n", &sv)) {
		char *nm = strchr(l, '\t');
		if (!nm || llm_is_claude(l)) continue;
		*nm++ = 0, nm[strcspn(nm, "\t")] = 0;
		snprintf(o[n].id, sizeof(o[n].id), "%s", l), snprintf(o[n].name, sizeof(o[n].name), "%s", nm), n++;
	}
	return n;
}
void os_models_refresh(void) { agent_models_refresh(); }
void os_model_name(const char *id, char *o, size_t n) {
	LlmModel m;
	llm_model_meta(id, &m);
	snprintf(o, n, "%s", m.name[0] ? m.name : id);
}
int os_model_default(char *name, size_t n) {
	char def[200], cur[200];
	name[0] = 0;
	if (llm_models(def, sizeof(def), cur, sizeof(cur)) != 0 || !def[0]) return 0;
	os_model_name(def, name, n);
	return 1;
}
void os_model_default_open(void) { agent_default_model_open(); }

/* ---- A Python app ----------------------------------------------------------------------------------------------- */
const char *os_app_name(const char *id) { return pyapp_name(id); }
int os_app_open(const char *id, const char *at) {
	Screen *s = pyapp_screen(id);
	if (s) pyapp_push_at(s, at);
	return s != NULL;
}

/* ---- The shell's own subcommands -------------------------------------------------------------------------------- */
pid_t os_sub(const char *pre, const char *const av[], job_fn fn, void *ctx) {
	size_t k, n = (pre ? strlen(pre) : 0) + 4 * strlen(self_exe) + 16;   /* (a quoted letter is four at the most) */
	for (int i = 0; av[i]; i++) n += 4 * strlen(av[i]) + 8;
	char *c = malloc(n);
	if (!c) return spawn("exit 1", fn, ctx);
	k = (size_t)snprintf(c, n, "%s%s", pre ? pre : "", pre ? " && " : "exec ");
	sh_quote(c + k, n - k, self_exe), k += strlen(c + k);
	for (int i = 0; av[i]; i++) c[k++] = ' ', sh_quote(c + k, n - k, av[i]), k += strlen(c + k);
	pid_t p = spawn(c, fn, ctx);
	free(c);
	return p;
}
int os_sub_start(Helper *h, const char *const av[]) {
	char *v[16] = {self_exe};
	int n = 1;
	for (int i = 0; av[i]; i++) {
		if (n == 15) return 0;
		v[n++] = (char *)av[i];
	}
	return helper_start(h, v, NULL);
}

/* ---- The clock -------------------------------------------------------------------------------------------------- */
long long os_day_start(long long t, int ndays) { return ical_day_start(t, ndays); }

/* ---- Navigation ------------------------------------------------------------------------------------------------- */
void os_open(const char *target) {
	if (target && *target) cyberslate_open(target);
}
void os_front(const char *id) { cyberslate_front(id); }
int os_settings_page_up(void) { return top() == &app_info_screen; }
