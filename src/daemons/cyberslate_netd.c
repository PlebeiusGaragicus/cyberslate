/*
 * cyberslate_netd.c — Standalone pure-Linux Wi-Fi, DHCP & clock daemon for CyberSlate.
 *
 * Replaces Amazon's wifid, cmd, and tzd in a single static-musl binary with zero glibc/LIPC deps:
 *   - Direct MT6631 radio power via /dev/wmtWifi ("1" STA / "0" off) or wmt_cli, independent of Bluetooth.
 *   - Manages wpa_supplicant (/var/local/cyberslate/wpa_supplicant.conf, mode 0600) and speaks its native
 *     UNIX datagram control socket (/var/run/wpa_supplicant/wlan0) for status, signal polling, scanning,
 *     saved profiles, joining, adding (via 0600 temp file), and forgetting networks.
 *   - Spawns udhcpc (with /opt/cyberslate/dhcp.sh for IP, routes, /var/run/resolv.conf, kmdns, and NTP+hwclock)
 *     on CTRL-EVENT-CONNECTED and tears it down cleanly on disconnect or radio off.
 *   - Enforces CyberSlate radio modes (Boondocking / No emissions in config/radio.conf) at the daemon boundary.
 *   - Off in a sleep and on again at its wake, by the power daemon's word (power_hear.h), whoever else runs.
 *   - The slate's own network (hostnet.sh: Piggyback, Web Config, a hotspot of an app's): the station side paused and
 *     resumed (ap-pause / ap-resume), and between the two the radio's mode, an access point and a station again
 *     (ap-start / ap-stop: "A" and "S" to /dev/wmtWifi). hostnet.sh runs hostapd and the addresses on ap0.
 *   - What the radio hears, for an app that measures it (Hotspot Hunt): `scan FREQ,…` (those channels only) and
 *     `heard [BSSID…]` (each access point's level): an app has no socket to wpa_supplicant of its own.
 *   - Exposes a line-based UNIX stream control socket (/var/run/cyberslate/netd.sock) plus `--cmd` CLI client mode.
 *
 * Environment overrides (all optional; used by tools/netd-test.py on host):
 *   CYBERSLATE_NETD_SOCK           control socket path (default /var/run/cyberslate/netd.sock)
 *   CYBERSLATE_NETD_WPA_CONF       wpa_supplicant.conf path (default /var/local/cyberslate/wpa_supplicant.conf)
 *   CYBERSLATE_NETD_WPA_CTRL_DIR   wpa_supplicant ctrl_interface dir (default /var/run/wpa_supplicant)
 *   CYBERSLATE_NETD_IFACE          interface name (default wlan0)
 *   CYBERSLATE_NETD_WMT_DEV        /dev/wmtWifi path (default /dev/wmtWifi)
 *   CYBERSLATE_NETD_RADIO_ON_CMD   override command to power Wi-Fi radio on
 *   CYBERSLATE_NETD_RADIO_OFF_CMD  override command to power Wi-Fi radio off
 *   CYBERSLATE_NETD_WPA_BIN        wpa_supplicant binary (default /usr/bin/wpa_supplicant; "none" for external mock)
 *   CYBERSLATE_NETD_DHCP_CMD       command started on connect (default udhcpc -f -i IFACE -s /opt/cyberslate/dhcp.sh ...)
 *   CYBERSLATE_NETD_FLUSH_CMD      optional override to flush interface IP on disconnect/off
 *   CYBERSLATE_NETD_RADIO_CONF     config/radio.conf path (default /mnt/onboard/cyberslate/config/radio.conf)
 *   CYBERSLATE_NETD_INIT_OFF       "1" to start with radio off (default "0")
 *   CYBERSLATE_NETD_SIG_POLL_MS    signal poll interval while connected (default 15000)
 *   CYBERSLATE_NETD_REENABLE_MS    delay after SELECT_NETWORK before re-enabling all saved profiles (default 25000)
 *   CYBERSLATE_POWERD_SOCK         the power daemon's socket, heard for a sleep (default /var/run/cyberslate/powerd.sock)
 */
#define _GNU_SOURCE
#include <arpa/inet.h>
#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <net/if.h>
#include <poll.h>
#include <signal.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <sys/types.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include "power_hear.h"

#define MAX_CLIENTS 16
#define MAX_NETS 64
#define MAX_BSS 128

enum { RADIO_OFF = 0, RADIO_ON = 1, RADIO_AP = 2 };

typedef struct {
	int fd;
	int subscribed;
	char buf[1024];
	size_t len;
} Client;

/* Configuration */
static char cfg_sock[256];
static char cfg_wpa_conf[256];
static char cfg_wpa_ctrl_dir[256];
static char cfg_iface[32];
static char cfg_wmt_dev[256];
static char cfg_radio_on_cmd[512];
static char cfg_radio_off_cmd[512];
static char cfg_wpa_bin[256];
static char cfg_dhcp_cmd[512];
static char cfg_flush_cmd[256];
static char cfg_radio_conf[256];
static int cfg_init_off = 0;
static int cfg_sig_poll_ms = 15000;
static int cfg_giveup_ms = 900000;    /* the radio on this long with no network joined: off (docs/device-contract.md) */
static char cfg_hotspots[256];        /* the networks marked as a phone's hotspot, or not: "SSID\t1|0" a line (the shell writes it) */
static char cfg_route[128];           /* the kernel's routes (the gateway the keep-alive is sent to) */
static int cfg_reenable_ms = 25000;

/* Runtime state */
static volatile sig_atomic_t g_stop = 0;
static int g_srv_fd = -1;
static Client g_clients[MAX_CLIENTS];

static int g_wpa_cmd_fd = -1;
static int g_wpa_mon_fd = -1;
static char g_wpa_cmd_path[108];
static char g_wpa_mon_path[108];

static pid_t g_wpa_pid = -1;
static pid_t g_dhcp_pid = -1;

static int g_radio = RADIO_OFF;
static char g_state[24] = "NA";   /* NA, READY, PENDING, CONNECTING, CONNECTED */
static int g_sig = 0;             /* 0..5 */
static int g_rssi = 0;            /* dBm */
static char g_ssid[72] = "";
static char g_ip[32] = "";

static double g_last_sig_ms = 0;
static double g_last_wpa_try_ms = 0;
static double g_last_ip_chk_ms = 0;
static double g_last_keepalive_ms = 0;
static int g_keepalive_logged = 0;
static double g_unjoined_since = 0;   /* the radio has been on with no network joined since (0: joined, or off) */
static double g_reenable_at = 0;
static double g_wpa_boot_until = 0;
static int g_wpa_restarts = 0;
static int g_iface_up = 0;
static int g_wpa_need_kick = 0;
static int g_joining_id = -1;
static int g_wpa2_retried = 0;

/* ---- Utilities --------------------------------------------------------------------------------------------------- */
static const char *env_or(const char *k, const char *def) {
	const char *v = getenv(k);
	return (v && *v) ? v : def;
}

static int env_int(const char *k, int def) {
	const char *v = getenv(k);
	return (v && *v) ? atoi(v) : def;
}

static double now_ms(void) {
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (double)ts.tv_sec * 1000.0 + (double)ts.tv_nsec / 1e6;
}

static void logf(const char *fmt, ...) {
	time_t t = time(NULL);
	struct tm tm;
	localtime_r(&t, &tm);
	char ts[32];
	strftime(ts, sizeof(ts), "%Y-%m-%d %H:%M:%S", &tm);
	fprintf(stderr, "%s netd: ", ts);
	va_list ap;
	va_start(ap, fmt);
	vfprintf(stderr, fmt, ap);
	va_end(ap);
	fputc('\n', stderr);
	fflush(stderr);
}

static void on_sig(int s) { (void)s; g_stop = 1; }

static void send_all(int fd, const char *s) {
	if (fd < 0 || !s) return;
	size_t n = strlen(s), off = 0;
	while (off < n) {
		ssize_t w = write(fd, s + off, n - off);
		if (w < 0) {
			if (errno == EINTR) continue;
			break;
		}
		off += (size_t)w;
	}
}

static void broadcast(const char *fmt, ...) {
	char body[512], line[540];
	va_list ap;
	va_start(ap, fmt);
	vsnprintf(body, sizeof(body), fmt, ap);
	va_end(ap);
	snprintf(line, sizeof(line), "event %s\n", body);
	for (int i = 0; i < MAX_CLIENTS; i++)
		if (g_clients[i].fd >= 0 && g_clients[i].subscribed)
			send_all(g_clients[i].fd, line);
}

static int run_sh(const char *cmd) {
	if (!cmd || !*cmd) return 0;
	pid_t p = fork();
	if (p < 0) return -1;
	if (p == 0) {
		int fd = open("/dev/null", O_RDWR);
		if (fd >= 0) { dup2(fd, 0); if (fd > 2) close(fd); }
		execl("/bin/sh", "sh", "-c", cmd, (char *)NULL);
		_exit(127);
	}
	int st = 0;
	while (waitpid(p, &st, 0) < 0 && errno == EINTR) {}
	return WIFEXITED(st) ? WEXITSTATUS(st) : -1;
}

static int write_dev(const char *path, const char *val) {
	int fd = open(path, O_WRONLY | O_CLOEXEC);
	if (fd < 0) return -1;
	size_t n = strlen(val);
	ssize_t w = write(fd, val, n);
	close(fd);
	return w == (ssize_t)n ? 0 : -1;
}

/* Radio mode guard (Boondocking / No emissions in config/radio.conf) */
static const char *radio_mode_held(void) {
	static char mode[32];
	FILE *f = fopen(cfg_radio_conf, "r");
	if (!f) return NULL;
	mode[0] = 0;
	char line[128];
	while (fgets(line, sizeof(line), f)) {
		line[strcspn(line, "\r\n")] = 0;
		if (!strncmp(line, "mode=", 5) && line[5]) {
			snprintf(mode, sizeof(mode), "%s", line + 5);
			break;
		}
	}
	fclose(f);
	if (!strcmp(mode, "boondocking")) return "Boondocking";
	if (!strcmp(mode, "none") || !strcmp(mode, "no_emissions") || !strcmp(mode, "no-emissions") || !strcmp(mode, "silent")) return "No emissions";
	if (mode[0] && strcmp(mode, "normal") != 0 && strcmp(mode, "off") != 0) return mode;
	return NULL;
}

static int rssi_to_bars(int rssi) {
	if (rssi == 0) return 0;
	if (rssi >= -55) return 5;
	if (rssi >= -65) return 4;
	if (rssi >= -75) return 3;
	if (rssi >= -85) return 2;
	return 1;
}

/* Read interface IPv4 address via SIOCGIFADDR (on Linux real wlan0; skipped in mock tests where iface isn't real) */
static int read_iface_ip(char *out, size_t n) {
	out[0] = 0;
#ifdef __linux__
	int s = socket(AF_INET, SOCK_DGRAM, 0);
	if (s < 0) return 0;
	struct ifreq ifr;
	memset(&ifr, 0, sizeof(ifr));
	snprintf(ifr.ifr_name, sizeof(ifr.ifr_name), "%s", cfg_iface);
	int ok = 0;
	if (ioctl(s, SIOCGIFADDR, &ifr) == 0) {
		struct sockaddr_in *sa = (struct sockaddr_in *)&ifr.ifr_addr;
		if (sa->sin_addr.s_addr != 0 && inet_ntop(AF_INET, &sa->sin_addr, out, (socklen_t)n))
			ok = 1;
	}
	close(s);
	return ok;
#else
	(void)n;
	return 0;
#endif
}

#ifdef __linux__
static int iface_hw_ready(void) {
	char p[128], b[64] = "";
	snprintf(p, sizeof(p), "/sys/class/net/%s/address", cfg_iface);
	int fd = open(p, O_RDONLY | O_CLOEXEC);
	if (fd < 0) return 0;
	ssize_t n = read(fd, b, sizeof(b) - 1);
	close(fd);
	if (n <= 0) return 0;
	b[n] = 0;
	b[strcspn(b, "\r\n")] = 0;
	return strlen(b) >= 17 && strcmp(b, "00:00:00:00:00:00") != 0;
}
#endif

/* the network joined is marked as a phone's hotspot: 1 or 0 as its line in cfg_hotspots says; with no line, by its address
 * (iOS Personal Hotspot 172.20.10.x, Android 192.168.43.x) */
static int hotspot_marked(void) {
	char b[4096];
	FILE *f = cfg_hotspots[0] && g_ssid[0] ? fopen(cfg_hotspots, "r") : NULL;
	size_t n = f ? fread(b, 1, sizeof(b) - 1, f) : 0, sl = strlen(g_ssid);
	if (f) fclose(f);
	b[n] = 0;
	for (char *l = b; *l; ) {
		char *e = strchr(l, '\n');
		if (!strncmp(l, g_ssid, sl) && l[sl] == '\t') return l[sl + 1] == '1';
		if (!e) break;
		l = e + 1;
	}
	return !strncmp(g_ip, "172.20.10.", 10) || !strncmp(g_ip, "192.168.43.", 11);
}
/* the interface's default gateway (the kernel's routes: "IFACE 00000000 GATEWAY-hex …"); with none read, the address's .1 */
static int gateway(char *o, size_t n) {
	char line[256], ifn[32], dst[16], gwh[16];
	FILE *f = fopen(cfg_route, "r");
	o[0] = 0;
	while (f && fgets(line, sizeof(line), f))
		if (sscanf(line, "%31s %15s %15s", ifn, dst, gwh) == 3 && !strcmp(ifn, cfg_iface) && !strcmp(dst, "00000000")) {
			unsigned long g = strtoul(gwh, NULL, 16);
			if (g) snprintf(o, n, "%lu.%lu.%lu.%lu", g & 255, (g >> 8) & 255, (g >> 16) & 255, (g >> 24) & 255);
			break;
		}
	if (f) fclose(f);
	if (!o[0]) {
		snprintf(o, n, "%s", g_ip);
		char *dot = strrchr(o, '.');
		if (dot && (size_t)(dot - o) + 3 <= n) snprintf(dot, n - (size_t)(dot - o), ".1");
		else o[0] = 0;
	}
	return o[0] != 0;
}

static void set_state(const char *st) {
	if (!strcmp(g_state, st)) return;
	snprintf(g_state, sizeof(g_state), "%s", st);
	logf("state -> %s (ssid=%s ip=%s sig=%d)", g_state, g_ssid[0] ? g_ssid : "-", g_ip[0] ? g_ip : "-", g_sig);
	broadcast("state %s", g_state);
}

static void set_ip(const char *ip) {
	const char *nv = (ip && *ip && strcmp(ip, "-") != 0) ? ip : "";
	if (!strcmp(g_ip, nv)) return;
	snprintf(g_ip, sizeof(g_ip), "%s", nv);
	broadcast("ip %s", g_ip[0] ? g_ip : "-");
}

static void set_sig(int sig, int rssi) {
	if (sig < 0) sig = 0;
	if (sig > 5) sig = 5;
	g_rssi = rssi;
	if (sig != g_sig) {
		g_sig = sig;
		broadcast("signal %d", g_sig);
	}
}

/* ---- wpa_supplicant.conf bootstrap & header hygiene -------------------------------------------------------------- */
static void ensure_wpa_conf(void) {
	struct stat st;
	if (stat(cfg_wpa_conf, &st) == 0 && st.st_size > 0) {
		if (st.st_mode & 0077) chmod(cfg_wpa_conf, 0600);
		/* Ensure ctrl_interface, update_config=1, and country=US exist (migrated stock Kobo configs often omit
		 * them, blocking SAVE_CONFIG and 5 GHz US hotspot channels), and strip wpa_supplicant-2.10-only sae_pwe. */
		FILE *f = fopen(cfg_wpa_conf, "r");
		if (!f) return;
		char *orig = malloc((size_t)st.st_size + 1);
		if (!orig) { fclose(f); return; }
		size_t nr = fread(orig, 1, (size_t)st.st_size, f);
		fclose(f);
		orig[nr] = 0;
		int has_ctrl = strstr(orig, "ctrl_interface=") != NULL;
		int has_upd  = strstr(orig, "update_config=") != NULL;
		int has_ctry = strstr(orig, "country=") != NULL;
		int has_sae  = strstr(orig, "sae_pwe=") != NULL;
		if (has_ctrl && has_upd && has_ctry && !has_sae) {
			free(orig);
			return;
		}
		char tmp[300];
		snprintf(tmp, sizeof(tmp), "%s.tmp.%d", cfg_wpa_conf, (int)getpid());
		mode_t old = umask(0077);
		int fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600);
		umask(old);
		if (fd >= 0) {
			char hdr[384];
			int k = 0;
			if (!has_ctrl) k += snprintf(hdr + k, sizeof(hdr) - (size_t)k, "ctrl_interface=%s\n", cfg_wpa_ctrl_dir);
			if (!has_upd)  k += snprintf(hdr + k, sizeof(hdr) - (size_t)k, "update_config=1\n");
			if (!has_ctry) k += snprintf(hdr + k, sizeof(hdr) - (size_t)k, "country=US\n");
			if (k > 0 && write(fd, hdr, (size_t)k) < 0) {}
			for (char *p = orig; *p;) {
				char *nl = strchr(p, '\n');
				size_t len = nl ? (size_t)(nl - p + 1) : strlen(p);
				if (strncmp(p, "sae_pwe=", 8) != 0) {
					if (write(fd, p, len) < 0) {}
				}
				p += len;
			}
			fsync(fd);
			close(fd);
			if (rename(tmp, cfg_wpa_conf) == 0)
				logf("sanitized %s headers (ctrl=%d upd=%d country=%d stripped_sae_pwe=%d)",
				     cfg_wpa_conf, !has_ctrl, !has_upd, !has_ctry, has_sae);
			else
				unlink(tmp);
		}
		free(orig);
		return;
	}
	/* Ensure parent dir exists */
	char dir[256];
	snprintf(dir, sizeof(dir), "%s", cfg_wpa_conf);
	char *sl = strrchr(dir, '/');
	if (sl && sl > dir) { *sl = 0; mkdir(dir, 0750); }

	mode_t old = umask(0077);
	int fd = open(cfg_wpa_conf, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600);
	umask(old);
	if (fd < 0) {
		logf("couldn't create %s: %s", cfg_wpa_conf, strerror(errno));
		return;
	}
	char hdr[512];
	int n = snprintf(hdr, sizeof(hdr),
	                 "ctrl_interface=%s\n"
	                 "update_config=1\n"
	                 "ap_scan=1\n"
	                 "country=US\n"
	                 "pmf=1\n"
	                 "okc=1\n"
	                 "scan_res_valid_for_connect=25\n",
	                 cfg_wpa_ctrl_dir);
	if (write(fd, hdr, (size_t)n) < 0) {}
	fsync(fd);
	close(fd);
	logf("created empty %s (0600)", cfg_wpa_conf);
}

/* ---- wpa_supplicant control socket client ------------------------------------------------------------------------ */
static void wpa_close_socks(void) {
	if (g_wpa_cmd_fd >= 0) { close(g_wpa_cmd_fd); g_wpa_cmd_fd = -1; }
	if (g_wpa_mon_fd >= 0) { close(g_wpa_mon_fd); g_wpa_mon_fd = -1; }
	if (g_wpa_cmd_path[0]) { unlink(g_wpa_cmd_path); g_wpa_cmd_path[0] = 0; }
	if (g_wpa_mon_path[0]) { unlink(g_wpa_mon_path); g_wpa_mon_path[0] = 0; }
}

static int wpa_open_one(char *local_path, size_t lpn, const char *tag) {
	char peer[256];
	snprintf(peer, sizeof(peer), "%s/%s", cfg_wpa_ctrl_dir, cfg_iface);
	struct stat st;
	if (stat(peer, &st) != 0) return -1;

	int fd = socket(AF_UNIX, SOCK_DGRAM, 0);
	if (fd < 0) return -1;
	fcntl(fd, F_SETFD, FD_CLOEXEC);

	/* Put local client socket inside cfg_wpa_ctrl_dir (writable in both /var/run/wpa_supplicant and test temp dirs) */
	snprintf(local_path, lpn, "%s/.netd-%d-%s", cfg_wpa_ctrl_dir, (int)getpid(), tag);
	unlink(local_path);

	struct sockaddr_un la, da;
	memset(&la, 0, sizeof(la));
	memset(&da, 0, sizeof(da));
	la.sun_family = AF_UNIX;
	da.sun_family = AF_UNIX;
	snprintf(la.sun_path, sizeof(la.sun_path), "%s", local_path);
	snprintf(da.sun_path, sizeof(da.sun_path), "%s", peer);

	if (bind(fd, (struct sockaddr *)&la, sizeof(la)) < 0 ||
	    connect(fd, (struct sockaddr *)&da, sizeof(da)) < 0) {
		close(fd);
		unlink(local_path);
		local_path[0] = 0;
		return -1;
	}
	return fd;
}

static int wpa_req_fd(int fd, const char *cmd, char *out, size_t n, int timeout_ms) {
	if (fd < 0) return -1;
	char junk[512];
	while (recv(fd, junk, sizeof(junk), MSG_DONTWAIT) > 0) {}
	size_t clen = strlen(cmd);
	if (send(fd, cmd, clen, 0) != (ssize_t)clen) return -1;
	struct pollfd p = {.fd = fd, .events = POLLIN};
	if (poll(&p, 1, timeout_ms) <= 0) return -1;
	ssize_t k = recv(fd, out, n - 1, 0);
	if (k <= 0) return -1;
	out[k] = 0;
	return 0;
}

static int wpa_req(const char *cmd, char *out, size_t n) {
	return wpa_req_fd(g_wpa_cmd_fd, cmd, out, n, 1200);
}

static void wpa_poll_signal(void) {
	if (g_wpa_cmd_fd < 0) return;
	char b[512];
	if (wpa_req("SIGNAL_POLL", b, sizeof(b)) != 0) return;
	g_last_sig_ms = now_ms();
	for (char *l = b; l && *l;) {
		char *nl = strchr(l, '\n');
		if (nl) *nl = 0;
		if (!strncmp(l, "RSSI=", 5)) {
			int rssi = atoi(l + 5);
			if (rssi < 0 && rssi > -120) set_sig(rssi_to_bars(rssi), rssi);
			break;
		}
		l = nl ? nl + 1 : NULL;
	}
}

/* Decode wpa_supplicant hex/escaped SSID (handles \xNN, \", \\) */
static void unescape_ssid(const char *in, char *out, size_t n) {
	size_t k = 0;
	for (const char *p = in; *p && k + 1 < n; p++) {
		if (*p == '\\' && p[1] == 'x' && isxdigit((unsigned char)p[2]) && isxdigit((unsigned char)p[3])) {
			char hx[3] = {p[2], p[3], 0};
			int v = (int)strtol(hx, NULL, 16);
			if (v >= 0x20 && v != 0x7f) out[k++] = (char)v;
			p += 3;
		} else if (*p == '\\' && p[1]) {
			p++;
			out[k++] = *p;
		} else {
			out[k++] = *p;
		}
	}
	out[k] = 0;
}

/* Hex-encode arbitrary bytes for wpa_supplicant SET_NETWORK ssid (safe for spaces, quotes, UTF-8) */
static void hex_encode(const char *in, char *out, size_t n) {
	static const char HX[] = "0123456789abcdef";
	size_t k = 0;
	for (const unsigned char *p = (const unsigned char *)in; *p && k + 2 < n; p++) {
		out[k++] = HX[*p >> 4];
		out[k++] = HX[*p & 0xf];
	}
	out[k] = 0;
}

static void wpa_sync_status(void);

static int wpa_connect_ctrl(void) {
	if (g_wpa_cmd_fd >= 0 && g_wpa_mon_fd >= 0) return 0;
	g_last_wpa_try_ms = now_ms();
	wpa_close_socks();
	g_wpa_cmd_fd = wpa_open_one(g_wpa_cmd_path, sizeof(g_wpa_cmd_path), "cmd");
	if (g_wpa_cmd_fd < 0) return -1;
	char b[128];
	if (wpa_req("PING", b, sizeof(b)) != 0 || strncmp(b, "PONG", 4) != 0) {
		wpa_close_socks();
		return -1;
	}
	g_wpa_mon_fd = wpa_open_one(g_wpa_mon_path, sizeof(g_wpa_mon_path), "mon");
	if (g_wpa_mon_fd < 0 || wpa_req_fd(g_wpa_mon_fd, "ATTACH", b, sizeof(b), 1000) != 0 || strncmp(b, "OK", 2) != 0) {
		wpa_close_socks();
		return -1;
	}
	g_wpa_restarts = 0;
	logf("connected to wpa_supplicant ctrl socket (%s/%s)", cfg_wpa_ctrl_dir, cfg_iface);
	if (g_wpa_need_kick) {
		g_wpa_need_kick = 0;
		wpa_req("ENABLE_NETWORK all", b, sizeof(b));
		wpa_req("RECONNECT", b, sizeof(b));
	}
	wpa_sync_status();
	return 0;
}

/* ---- Child process management: udhcpc & wpa_supplicant ----------------------------------------------------------- */
static void kill_child(pid_t *pp, const char *name) {
	if (*pp <= 0) return;
	pid_t p = *pp;
	*pp = -1;
	if (kill(p, SIGTERM) == 0) {
		for (int i = 0; i < 24; i++) {
			int st = 0;
			if (waitpid(p, &st, WNOHANG) == p) return;
			usleep(25000);
		}
		kill(p, SIGKILL);
		waitpid(p, NULL, 0);
	}
	logf("stopped %s (pid %d)", name, (int)p);
}

static void stop_dhcp_and_wpa(void) {
	wpa_close_socks();
	pid_t dp = g_dhcp_pid, wp = g_wpa_pid;
	g_dhcp_pid = -1;
	g_wpa_pid = -1;
	if (dp > 0) kill(dp, SIGTERM);
	if (wp > 0) kill(wp, SIGTERM);
	if (dp <= 0 && wp <= 0) return;
	for (int i = 0; i < 24 && (dp > 0 || wp > 0); i++) {
		int st = 0;
		if (dp > 0 && waitpid(dp, &st, WNOHANG) == dp) dp = -1;
		if (wp > 0 && waitpid(wp, &st, WNOHANG) == wp) wp = -1;
		if (dp > 0 || wp > 0) usleep(25000);
	}
	if (dp > 0) { kill(dp, SIGKILL); waitpid(dp, NULL, 0); logf("stopped udhcpc (pid %d)", (int)dp); }
	if (wp > 0) { kill(wp, SIGKILL); waitpid(wp, NULL, 0); logf("stopped wpa_supplicant (pid %d)", (int)wp); }
}

static void stop_dhcp(void) {
	kill_child(&g_dhcp_pid, "udhcpc");
}

static void start_dhcp(void) {
	stop_dhcp();
	if (!cfg_dhcp_cmd[0] || !strcmp(cfg_dhcp_cmd, "none")) return;
	pid_t p = fork();
	if (p < 0) {
		logf("fork udhcpc failed: %s", strerror(errno));
		return;
	}
	if (p == 0) {
		setenv("CYBERSLATE_NETD_SOCK", cfg_sock, 1);
		int fd = open("/dev/null", O_RDWR);
		if (fd >= 0) { dup2(fd, 0); if (fd > 2) close(fd); }
		execl("/bin/sh", "sh", "-c", cfg_dhcp_cmd, (char *)NULL);
		_exit(127);
	}
	g_dhcp_pid = p;
	logf("started dhcp client (pid %d)", (int)p);
}

static void flush_iface_ip(void) {
	set_ip("");
	if (cfg_flush_cmd[0]) {
		run_sh(cfg_flush_cmd);
		return;
	}
#ifdef __linux__
	char cmd[128];
	snprintf(cmd, sizeof(cmd), "/sbin/ifconfig %s 0.0.0.0 2>/dev/null || ip addr flush dev %s 2>/dev/null", cfg_iface, cfg_iface);
	run_sh(cmd);
#endif
}

static int ensure_iface_ready(void) {
#ifdef __linux__
	if (g_iface_up) return 1;
	if (!iface_hw_ready()) return 0;
	char cmd[128];
	snprintf(cmd, sizeof(cmd), "/sbin/ifconfig %s up 2>/dev/null || ip link set %s up 2>/dev/null", cfg_iface, cfg_iface);
	run_sh(cmd);
	g_iface_up = 1;
	return 1;
#else
	g_iface_up = 1;
	return 1;
#endif
}

static int start_wpa_proc(void) {
	if (!strcmp(cfg_wpa_bin, "none")) return 0;
	if (g_wpa_pid > 0 && kill(g_wpa_pid, 0) == 0) return 0;
	ensure_wpa_conf();
	mkdir(cfg_wpa_ctrl_dir, 0755);

	/* Clean stale ctrl socket if no wpa_supplicant holds it */
	char sockp[256];
	snprintf(sockp, sizeof(sockp), "%s/%s", cfg_wpa_ctrl_dir, cfg_iface);
	unlink(sockp);

	pid_t p = fork();
	if (p < 0) {
		logf("fork wpa_supplicant failed: %s", strerror(errno));
		return -1;
	}
	if (p == 0) {
		int fd = open("/dev/null", O_RDWR);
		if (fd >= 0) { dup2(fd, 0); dup2(fd, 1); if (fd > 2) close(fd); }
		umask(0077);   /* (SAVE_CONFIG writes the file anew with the process's umask: the passwords stay 0600) */
		execl(cfg_wpa_bin, "wpa_supplicant", "-t", "-c", cfg_wpa_conf, "-i", cfg_iface, "-D", "nl80211", (char *)NULL);
		_exit(127);
	}
	g_wpa_pid = p;
	logf("started wpa_supplicant (pid %d, conf=%s)", (int)p, cfg_wpa_conf);
	return 0;
}

static int wpa_step_connect(void) {
	if (g_wpa_cmd_fd >= 0 && g_wpa_mon_fd >= 0) return 0;
	g_last_wpa_try_ms = now_ms();
	if (!strcmp(cfg_wpa_bin, "none")) return wpa_connect_ctrl();
	if (!ensure_iface_ready()) return -1;
	if (g_wpa_pid <= 0) {
		if (g_wpa_restarts >= 5) return -1;
		g_wpa_restarts++;
		if (start_wpa_proc() != 0) return -1;
	} else {
		int st = 0;
		if (waitpid(g_wpa_pid, &st, WNOHANG) == g_wpa_pid) {
			g_wpa_pid = -1;
			logf("wpa_supplicant exited early (status=%d)", st);
			return -1;
		}
	}
	return wpa_connect_ctrl();
}

static int wpa_wait_ready(int max_ms) {
	if (g_wpa_cmd_fd >= 0) return 0;
	int steps = max_ms / 50;
	for (int i = 0; i < steps; i++) {
		if (wpa_step_connect() == 0) return 0;
		usleep(50000);
	}
	return g_wpa_cmd_fd >= 0 ? 0 : -1;
}

static void wpa_sync_status(void) {
	char b[1024];
	if (wpa_req("STATUS", b, sizeof(b)) != 0) return;
	char wst[48] = "", ssid[72] = "";
	for (char *l = b; l && *l;) {
		char *nl = strchr(l, '\n');
		if (nl) *nl = 0;
		if (!strncmp(l, "wpa_state=", 10)) snprintf(wst, sizeof(wst), "%s", l + 10);
		else if (!strncmp(l, "ssid=", 5)) unescape_ssid(l + 5, ssid, sizeof(ssid));
		l = nl ? nl + 1 : NULL;
	}
	if (ssid[0]) snprintf(g_ssid, sizeof(g_ssid), "%s", ssid);
	else if (strcmp(wst, "COMPLETED") != 0) g_ssid[0] = 0;

	if (!strcmp(wst, "COMPLETED")) {
		char ip[32];
		if (g_ip[0] || read_iface_ip(ip, sizeof(ip))) {
			if (!g_ip[0] && ip[0]) set_ip(ip);
			set_state("CONNECTED");
			wpa_poll_signal();
		} else {
			set_state("CONNECTING");
			if (g_dhcp_pid <= 0) start_dhcp();
		}
	} else if (!strcmp(wst, "ASSOCIATING") || !strcmp(wst, "ASSOCIATED") ||
	           !strcmp(wst, "4WAY_HANDSHAKE") || !strcmp(wst, "GROUP_HANDSHAKE") ||
	           !strcmp(wst, "AUTHENTICATING")) {
		set_state("CONNECTING");
	} else if (!strcmp(wst, "SCANNING")) {
		set_state("PENDING");
	} else if (g_radio == RADIO_ON) {
		set_state("READY");
	}
}

/* ---- Radio power control (MT6631 /dev/wmtWifi, zero Bluetooth impact!) ------------------------------------------- */
static int radio_hw_on(void) {
	if (cfg_radio_on_cmd[0]) {
		return run_sh(cfg_radio_on_cmd);
	}
	if (cfg_wmt_dev[0]) {
		struct stat st;
		if (stat(cfg_wmt_dev, &st) == 0) {
			if (write_dev(cfg_wmt_dev, "1") != 0) {
				/* Fallback to wmt_cli if direct write rejected */
				run_sh("wmt_cli wifi on >/dev/null 2>&1");
			}
		}
	}
	return 0;
}

static int radio_hw_off(void) {
	if (cfg_radio_off_cmd[0]) {
		return run_sh(cfg_radio_off_cmd);
	}
#ifdef __linux__
	char cmd[128];
	snprintf(cmd, sizeof(cmd), "/sbin/ifconfig %s down 2>/dev/null || ip link set %s down 2>/dev/null", cfg_iface, cfg_iface);
	run_sh(cmd);
#endif
	if (cfg_wmt_dev[0]) {
		struct stat st;
		if (stat(cfg_wmt_dev, &st) == 0) {
			if (write_dev(cfg_wmt_dev, "0") != 0) {
				run_sh("wmt_cli wifi off >/dev/null 2>&1");
			}
		}
	}
	return 0;
}

/* The radio's mode for the network the slate hosts: "A" an access point (the driver makes ap0), "S" a station again.
 * A line, as a shell's echo writes it. */
static int radio_hw_mode(char mode) {
	char v[3] = {mode, '\n', 0};
	return write_dev(cfg_wmt_dev, v);
}

static int do_radio_on(const char *why, int kick, char *err, size_t en) {
	const char *held = radio_mode_held();
	if (held) {
		logf("radio on refused (%s): held by %s", why, held);
		if (err && en) snprintf(err, en, "held by %s", held);
		return -1;
	}
	if (g_radio == RADIO_AP) {
		if (err && en) snprintf(err, en, "AP mode active");
		return -1;
	}
	int was = g_radio;
	g_radio = RADIO_ON;
	if (was != RADIO_ON) {
		g_iface_up = 0;
		g_wpa_restarts = 0;
		g_wpa_need_kick = kick ? 1 : 0;
		g_wpa_boot_until = now_ms() + 8000.0;
		logf("radio on (%s)", why);
		broadcast("radio 1");
		set_state("PENDING");
		radio_hw_on();
	}
	if (g_wpa_cmd_fd < 0) {
		wpa_step_connect();
	} else if (kick) {
		char b[64];
		wpa_req("ENABLE_NETWORK all", b, sizeof(b));
		wpa_req("RECONNECT", b, sizeof(b));
		wpa_sync_status();
	}
	return 0;
}

static void do_radio_off(const char *why) {
	int was = g_radio;
	g_radio = RADIO_OFF;
	g_reenable_at = 0;
	g_wpa_boot_until = 0;
	g_iface_up = 0;
	g_wpa_need_kick = 0;
	stop_dhcp_and_wpa();
	flush_iface_ip();
	g_ssid[0] = 0;
	set_sig(0, 0);
	radio_hw_off();
	if (was != RADIO_OFF) {
		logf("radio off (%s)", why);
		broadcast("radio 0");
	}
	set_state("NA");
}

/* The power daemon's word (power_hear.h). Sleep turns off both station and hosted AP ("Sleep: off"). */
static int sleep_is_on(void) { return g_radio == RADIO_ON || g_radio == RADIO_AP; }
static void sleep_put(int on, const char *why) {
	if (on) {
		do_radio_on(why, 1, NULL, 0);
	} else {
		if (g_radio == RADIO_AP) {
			logf("sleep: ending hosted access point");
			radio_hw_mode('S');
		}
		do_radio_off(why);
	}
}
static PowerHear g_power = {.fd = -1, .is_on = sleep_is_on, .put = sleep_put, .say = logf};

/* ---- wpa_supplicant unsolicited event handler -------------------------------------------------------------------- */
static void handle_wpa_event(void) {
	char buf[1024];
	ssize_t n = recv(g_wpa_mon_fd, buf, sizeof(buf) - 1, MSG_DONTWAIT);
	if (n <= 0) {
		if (n < 0 && (errno == EAGAIN || errno == EINTR)) return;
		logf("wpa monitor socket closed");
		wpa_close_socks();
		return;
	}
	buf[n] = 0;
	/* Strip priority prefix "<3>" */
	char *msg = buf;
	if (msg[0] == '<') {
		char *gt = strchr(msg, '>');
		if (gt) msg = gt + 1;
	}
	msg[strcspn(msg, "\r\n")] = 0;

	if (!strncmp(msg, "CTRL-EVENT-CONNECTED", 20)) {
		logf("wpa: %s", msg);
		g_joining_id = -1;
		g_wpa2_retried = 0;
		if (g_reenable_at > 0) {
			/* Re-enable other saved profiles once targeted SELECT_NETWORK succeeds so future roaming works */
			g_reenable_at = 0;
			char eb[64];
			wpa_req("ENABLE_NETWORK all", eb, sizeof(eb));
		}
		char prev_ssid[72];
		snprintf(prev_ssid, sizeof(prev_ssid), "%s", g_ssid);
		char b[512];
		if (wpa_req("STATUS", b, sizeof(b)) == 0) {
			for (char *l = b; l && *l;) {
				char *nl = strchr(l, '\n');
				if (nl) *nl = 0;
				if (!strncmp(l, "ssid=", 5)) { unescape_ssid(l + 5, g_ssid, sizeof(g_ssid)); break; }
				l = nl ? nl + 1 : NULL;
			}
		}
		wpa_poll_signal();
		int same_ssid = (g_ssid[0] && !strcmp(prev_ssid, g_ssid));
		if (same_ssid && g_ip[0]) {
			set_state("CONNECTED");
		} else if (same_ssid && g_dhcp_pid > 0) {
			set_state("CONNECTING");
		} else {
			set_state("CONNECTING");
			start_dhcp();
		}
	} else if (!strncmp(msg, "CTRL-EVENT-DISCONNECTED", 23)) {
		logf("wpa: %s", msg);
		stop_dhcp();
		flush_iface_ip();
		g_ssid[0] = 0;
		set_sig(0, 0);
		if (g_radio == RADIO_ON) set_state("READY");
	} else if (!strncmp(msg, "CTRL-EVENT-SCAN-RESULTS", 23)) {
		broadcast("scan_done");
		if (g_radio == RADIO_ON && !strcmp(g_state, "PENDING")) wpa_sync_status();
	} else if (!strncmp(msg, "CTRL-EVENT-ASSOC-REJECT", 23) ||
	           !strncmp(msg, "CTRL-EVENT-AUTH-REJECT", 22) ||
	           !strncmp(msg, "CTRL-EVENT-SSID-TEMP-DISABLED", 29) ||
	           strstr(msg, "4-Way Handshake failed") != NULL) {
		logf("wpa auth/assoc issue: %s", msg);
		/* Modern iOS/Android Personal Hotspots advertise WPA2/WPA3-Transition; Kobo's Linux 4.9.77
		 * wlan_drv_gen4m + wpa_supplicant 2.9 often fails SAE/PMF negotiation on them. Automatically
		 * downgrade the joining profile to pure WPA2-PSK (ieee80211w=0) and retry once. */
		if (g_joining_id >= 0 && !g_wpa2_retried && g_wpa_cmd_fd >= 0) {
			char gcmd[64], kmr[96] = "";
			snprintf(gcmd, sizeof(gcmd), "GET_NETWORK %d key_mgmt", g_joining_id);
			if (wpa_req(gcmd, kmr, sizeof(kmr)) == 0 && strstr(kmr, "SAE")) {
				char rep[64];
				g_wpa2_retried = 1;
				logf("wpa3/pmf rejected -> retrying network id=%d with WPA2-PSK (ieee80211w=0)", g_joining_id);
				snprintf(gcmd, sizeof(gcmd), "SET_NETWORK %d key_mgmt WPA-PSK", g_joining_id);
				wpa_req(gcmd, rep, sizeof(rep));
				snprintf(gcmd, sizeof(gcmd), "SET_NETWORK %d ieee80211w 0", g_joining_id);
				wpa_req(gcmd, rep, sizeof(rep));
				wpa_req("SAVE_CONFIG", rep, sizeof(rep));
				wpa_req("BLACKLIST clear", rep, sizeof(rep));
				wpa_req("BSSID_IGNORE clear", rep, sizeof(rep));
				snprintf(gcmd, sizeof(gcmd), "SELECT_NETWORK %d", g_joining_id);
				wpa_req(gcmd, rep, sizeof(rep));
				wpa_req("REASSOCIATE", rep, sizeof(rep));
				set_state("CONNECTING");
				return;
			}
		}
		const char *why = strstr(msg, "WRONG_KEY") || strstr(msg, "4-Way Handshake failed") ? "wrong_key"
		                : !strncmp(msg, "CTRL-EVENT-ASSOC-REJECT", 23) ? "assoc_reject"
		                : !strncmp(msg, "CTRL-EVENT-AUTH-REJECT", 22) ? "auth_reject"
		                : "temp_disabled";
		g_joining_id = -1;
		g_wpa2_retried = 0;
		broadcast("auth_fail %s", why);
		if (g_radio == RADIO_ON && !g_ip[0]) set_state("READY");
	} else if (!strncmp(msg, "CTRL-EVENT-TERMINATING", 22)) {
		logf("wpa_supplicant terminating");
		wpa_close_socks();
	}
}

/* ---- Dump in exact app_wifinets.c format (zero PSKs ever exposed!) ----------------------------------------------- */
static void parse_key_mgmt(const char *flags, char *km, size_t kmn, int *secured) {
	*secured = 0;
	km[0] = 0;
	if (!flags || !*flags) return;
	if (strstr(flags, "SAE")) { *secured = 1; snprintf(km, kmn, "WPA3-SAE"); }
	else if (strstr(flags, "WPA2-PSK") || strstr(flags, "RSN-PSK")) { *secured = 1; snprintf(km, kmn, "WPA2-PSK"); }
	else if (strstr(flags, "WPA-PSK")) { *secured = 1; snprintf(km, kmn, "WPA-PSK"); }
	else if (strstr(flags, "WPA2-EAP") || strstr(flags, "WPA-EAP")) { *secured = 1; snprintf(km, kmn, "WPA-EAP"); }
	else if (strstr(flags, "WEP")) { *secured = 1; snprintf(km, kmn, "WEP"); }
}

/* One access point of wpa_supplicant's table: WHICH is FIRST, NEXT-id (the one after), or its BSSID. 1: there is one.
 * The table is read an entry a request: SCAN_RESULTS is empty while a scan runs, and BSS RANGE=ALL stops at the
 * reply's 4 KB. MASK 0x1b87: id, bssid, freq, level, tsf, age, flags, ssid. */
typedef struct { int id, freq, level, age; char bssid[18], tsf[24], flags[160], ssid[72]; } Bss;
static int wpa_bss(const char *which, Bss *b) {
	static char bb[2048];
	char cmd[64];
	snprintf(cmd, sizeof(cmd), "BSS %s MASK=0x1b87", which);
	if (wpa_req(cmd, bb, sizeof(bb)) != 0 || strncmp(bb, "id=", 3)) return 0;
	memset(b, 0, sizeof(*b));
	b->level = -90;
	for (char *l = bb; l && *l;) {
		char *nl = strchr(l, '\n');
		if (nl) *nl = 0;
		if (!strncmp(l, "id=", 3)) b->id = atoi(l + 3);
		else if (!strncmp(l, "bssid=", 6)) snprintf(b->bssid, sizeof(b->bssid), "%s", l + 6);
		else if (!strncmp(l, "freq=", 5)) b->freq = atoi(l + 5);
		else if (!strncmp(l, "level=", 6)) b->level = atoi(l + 6);
		else if (!strncmp(l, "tsf=", 4)) snprintf(b->tsf, sizeof(b->tsf), "%s", l + 4);
		else if (!strncmp(l, "age=", 4)) b->age = atoi(l + 4);
		else if (!strncmp(l, "flags=", 6)) snprintf(b->flags, sizeof(b->flags), "%s", l + 6);
		else if (!strncmp(l, "ssid=", 5)) unescape_ssid(l + 5, b->ssid, sizeof(b->ssid));
		l = nl ? nl + 1 : NULL;
	}
	return 1;
}

/* What the radio hears, for an app that measures it (Hotspot Hunt): a line an access point, "B BSSID FREQ LEVEL AGE
 * TSF SSID", up to END. MHz, dBm, the seconds since it was heard, the access point's clock at the beacon the level
 * was read from (the same TSF: the same reading), and its name last (none: hidden). WHICH: the BSSIDs asked after, a
 * request each; none: the whole table. */
static void heard_line(int fd, const Bss *b) {
	char line[200];
	snprintf(line, sizeof(line), "B %s %d %d %d %s %s\n", b->bssid, b->freq, b->level, b->age,
	         b->tsf[0] ? b->tsf : "0", b->ssid);
	send_all(fd, line);
}
static void handle_heard(int fd, char *which) {
	Bss b;
	char next[24] = "FIRST";
	int named = 0;
	for (char *sv, *m = strtok_r(which, " ", &sv); m; m = strtok_r(NULL, " ", &sv), named = 1)
		if (strlen(m) == 17 && strspn(m, "0123456789abcdefABCDEF:") == 17 && wpa_bss(m, &b)) heard_line(fd, &b);
	for (int guard = 0; !named && guard < 400 && wpa_bss(next, &b); guard++) {
		heard_line(fd, &b);
		snprintf(next, sizeof(next), "NEXT-%d", b.id);
	}
	send_all(fd, "END\n");
}

static void handle_dump(int fd) {
	char line[256];
	snprintf(line, sizeof(line), "R %d\nC %s\nQ %d/5\n", g_radio == RADIO_ON ? 1 : 0, g_state, g_sig);
	send_all(fd, line);
	int is_conn = (g_radio == RADIO_ON && !strcmp(g_state, "CONNECTED") && g_ssid[0]);
	if (g_ssid[0]) {
		snprintf(line, sizeof(line), "N %s\nY %s\n", g_ssid, is_conn ? "yes" : "no");
		send_all(fd, line);
	} else {
		send_all(fd, "Y no\n");
	}

	/* Saved networks via LIST_NETWORKS (never reads PSKs!) */
	char saved_names[MAX_NETS][72];
	int nsaved = 0;
	if (g_wpa_cmd_fd >= 0) {
		static char nb[8192];
		if (wpa_req("LIST_NETWORKS", nb, sizeof(nb)) == 0) {
			int first = 1;
			for (char *l = nb; l && *l;) {
				char *nl = strchr(l, '\n');
				if (nl) *nl = 0;
				if (first) { first = 0; l = nl ? nl + 1 : NULL; continue; }
				char *t1 = strchr(l, '\t');
				if (t1) {
					*t1 = 0;
					int id = atoi(l);
					char *s = t1 + 1;
					char *t2 = strchr(s, '\t');
					if (t2) *t2 = 0;
					char essid[72] = "", gcmd[64], sr[128] = "";
					/* Prefer GET_NETWORK <id> ssid (Amazon's patched wpa_supplicant wraps LIST_NETWORKS SSIDs in [...]) */
					snprintf(gcmd, sizeof(gcmd), "GET_NETWORK %d ssid", id);
					if (wpa_req(gcmd, sr, sizeof(sr)) == 0) {
						sr[strcspn(sr, "\r\n")] = 0;
						if (strcmp(sr, "FAIL") != 0 && sr[0]) {
							size_t sl = strlen(sr);
							if (sl >= 2 && sr[0] == '"' && sr[sl - 1] == '"') {
								sr[sl - 1] = 0;
								unescape_ssid(sr + 1, essid, sizeof(essid));
							} else {
								unescape_ssid(sr, essid, sizeof(essid));
							}
						}
					}
					if (!essid[0]) {
						size_t sl = strlen(s);
						if (sl >= 2 && s[0] == '[' && s[sl - 1] == ']') {
							s[sl - 1] = 0;
							s++;
						}
						unescape_ssid(s, essid, sizeof(essid));
					}
					if (essid[0]) {
						/* Check key_mgmt for this network id (never psk!) */
						char kmr[64] = "";
						snprintf(gcmd, sizeof(gcmd), "GET_NETWORK %d key_mgmt", id);
						if (wpa_req(gcmd, kmr, sizeof(kmr)) == 0)
							kmr[strcspn(kmr, "\r\n")] = 0;
						if (!strcmp(kmr, "FAIL")) kmr[0] = 0;
						snprintf(line, sizeof(line), "P\nI %d\nE %s\n", id, essid);
						send_all(fd, line);
						if (kmr[0]) {
							snprintf(line, sizeof(line), "M %s\n", kmr);
							send_all(fd, line);
						}
						if (nsaved < MAX_NETS)
							snprintf(saved_names[nsaved++], sizeof(saved_names[0]), "%s", essid);
					}
				}
				l = nl ? nl + 1 : NULL;
			}
		}

		/* Nearby: the access points with a name, heard in the last two minutes */
		Bss b;
		char next[24] = "FIRST";
		for (int guard = 0; guard < MAX_BSS && wpa_bss(next, &b); guard++) {
			if (b.ssid[0] && b.age <= 120) {
				int known = 0;
				for (int j = 0; j < nsaved; j++)
					if (!strcmp(saved_names[j], b.ssid)) { known = 1; break; }
				int secured = 0;
				char km[32] = "";
				parse_key_mgmt(b.flags, km, sizeof(km), &secured);
				snprintf(line, sizeof(line), "S\nE %s\nG %d\nK %s\nL %s\n",
				         b.ssid, rssi_to_bars(b.level), known ? "yes" : "no", secured ? "yes" : "no");
				send_all(fd, line);
				if (km[0]) {
					snprintf(line, sizeof(line), "M %s\n", km);
					send_all(fd, line);
				}
			}
			snprintf(next, sizeof(next), "NEXT-%d", b.id);
		}
	}
	send_all(fd, "END\n");
}

/* Prepare wpa_supplicant for a targeted join: clear stale hotspot BSSID blacklists and enable active probing. */
static void wpa_prepare_join(int id) {
	char cmd[64], rep[64];
	wpa_req("BLACKLIST clear", rep, sizeof(rep));
	wpa_req("BSSID_IGNORE clear", rep, sizeof(rep));
	snprintf(cmd, sizeof(cmd), "SET_NETWORK %d scan_ssid 1", id);
	wpa_req(cmd, rep, sizeof(rep));
	g_joining_id = id;
	g_wpa2_retried = 0;
}

/* Remove any pre-existing saved network entry with the exact same SSID so re-adding never leaves stale duplicates. */
static void wpa_remove_duplicate_ssid(const char *ssid) {
	if (g_wpa_cmd_fd < 0 || !ssid || !*ssid) return;
	static char nb[8192];
	if (wpa_req("LIST_NETWORKS", nb, sizeof(nb)) != 0) return;
	int first = 1;
	for (char *l = nb; l && *l;) {
		char *nl = strchr(l, '\n');
		if (nl) *nl = 0;
		if (first) { first = 0; l = nl ? nl + 1 : NULL; continue; }
		char *t1 = strchr(l, '\t');
		if (t1) {
			*t1 = 0;
			int id = atoi(l);
			char *s = t1 + 1;
			char *t2 = strchr(s, '\t');
			if (t2) *t2 = 0;
			char essid[72] = "", gcmd[64], sr[128] = "";
			snprintf(gcmd, sizeof(gcmd), "GET_NETWORK %d ssid", id);
			if (wpa_req(gcmd, sr, sizeof(sr)) == 0) {
				sr[strcspn(sr, "\r\n")] = 0;
				if (strcmp(sr, "FAIL") != 0 && sr[0]) {
					size_t sl = strlen(sr);
					if (sl >= 2 && sr[0] == '"' && sr[sl - 1] == '"') {
						sr[sl - 1] = 0;
						unescape_ssid(sr + 1, essid, sizeof(essid));
					} else {
						unescape_ssid(sr, essid, sizeof(essid));
					}
				}
			}
			if (!essid[0]) unescape_ssid(s, essid, sizeof(essid));
			if (essid[0] && !strcmp(essid, ssid)) {
				char rcmd[64], rrep[64];
				snprintf(rcmd, sizeof(rcmd), "REMOVE_NETWORK %d", id);
				wpa_req(rcmd, rrep, sizeof(rrep));
				logf("removed duplicate saved profile id=%d for '%s'", id, ssid);
			}
		}
		l = nl ? nl + 1 : NULL;
	}
}

/* ---- Add network from 0600 file (SSID\nSECURED\nPSK\n; immediately unlinked!) ------------------------------------- */
static int add_network_from_file(const char *path, int *out_id, char *err, size_t en) {
	FILE *f = fopen(path, "r");
	if (!f) {
		snprintf(err, en, "cannot open file");
		return -1;
	}
	char ssid[128] = "", sec[16] = "", psk[128] = "";
	int got_ssid = fgets(ssid, sizeof(ssid), f) != NULL;
	int got_sec = fgets(sec, sizeof(sec), f) != NULL;
	int got_psk = fgets(psk, sizeof(psk), f) != NULL;
	(void)got_sec;
	(void)got_psk;
	fclose(f);
	unlink(path);   /* remove credentials file immediately */

	ssid[strcspn(ssid, "\r\n")] = 0;
	sec[strcspn(sec, "\r\n")] = 0;
	psk[strcspn(psk, "\r\n")] = 0;

	if (!got_ssid || !ssid[0]) {
		memset(psk, 0, sizeof(psk));
		snprintf(err, en, "empty ssid");
		return -1;
	}
	int secured = (!strcmp(sec, "1") || !strcmp(sec, "yes") || psk[0] != 0);
	if (secured && strlen(psk) < 8) {
		memset(psk, 0, sizeof(psk));
		snprintf(err, en, "password too short");
		return -1;
	}

	if (g_radio != RADIO_ON) {
		if (do_radio_on("add-file", 0, err, en) != 0) {
			memset(psk, 0, sizeof(psk));
			return -1;
		}
	}
	if (g_wpa_cmd_fd < 0 && wpa_wait_ready(4000) != 0) {
		memset(psk, 0, sizeof(psk));
		snprintf(err, en, "wpa_supplicant unavailable");
		return -1;
	}

	wpa_remove_duplicate_ssid(ssid);

	char rep[128];
	if (wpa_req("ADD_NETWORK", rep, sizeof(rep)) != 0 || !isdigit((unsigned char)rep[0])) {
		memset(psk, 0, sizeof(psk));
		snprintf(err, en, "ADD_NETWORK failed");
		return -1;
	}
	int id = atoi(rep);

	char hx[260], cmd[512];
	hex_encode(ssid, hx, sizeof(hx));
	snprintf(cmd, sizeof(cmd), "SET_NETWORK %d ssid %s", id, hx);
	int fail = (wpa_req(cmd, rep, sizeof(rep)) != 0 || strncmp(rep, "OK", 2) != 0);

	if (!fail) {
		snprintf(cmd, sizeof(cmd), "SET_NETWORK %d scan_ssid 1", id);
		wpa_req(cmd, rep, sizeof(rep));
		if (secured) {
			size_t plen = strlen(psk);
			int raw_hex = (plen == 64);
			for (size_t i = 0; raw_hex && i < plen; i++)
				if (!isxdigit((unsigned char)psk[i])) raw_hex = 0;
			if (raw_hex) {
				snprintf(cmd, sizeof(cmd), "SET_NETWORK %d psk %s", id, psk);
				fail = (wpa_req(cmd, rep, sizeof(rep)) != 0 || strncmp(rep, "OK", 2) != 0);
				memset(cmd, 0, sizeof(cmd));
				if (!fail) {
					snprintf(cmd, sizeof(cmd), "SET_NETWORK %d key_mgmt WPA-PSK", id);
					wpa_req(cmd, rep, sizeof(rep));
				}
			} else {
				/* The passphrase as typed: wpa_supplicant takes everything between the first quote and the
				 * last, with no escapes, so a " or a \ inside is itself */
				snprintf(cmd, sizeof(cmd), "SET_NETWORK %d psk \"%s\"", id, psk);
				fail = (wpa_req(cmd, rep, sizeof(rep)) != 0 || strncmp(rep, "OK", 2) != 0);
				memset(cmd, 0, sizeof(cmd));
				if (!fail) {
					/* Allow both WPA2-PSK and WPA3-SAE; fall back cleanly to WPA-PSK if wpa_supplicant rejects SAE */
					snprintf(cmd, sizeof(cmd), "SET_NETWORK %d key_mgmt WPA-PSK SAE", id);
					if (wpa_req(cmd, rep, sizeof(rep)) != 0 || strncmp(rep, "OK", 2) != 0) {
						snprintf(cmd, sizeof(cmd), "SET_NETWORK %d key_mgmt WPA-PSK", id);
						wpa_req(cmd, rep, sizeof(rep));
						snprintf(cmd, sizeof(cmd), "SET_NETWORK %d ieee80211w 0", id);
						wpa_req(cmd, rep, sizeof(rep));
					}
				}
			}
		} else {
			snprintf(cmd, sizeof(cmd), "SET_NETWORK %d key_mgmt NONE", id);
			fail = (wpa_req(cmd, rep, sizeof(rep)) != 0 || strncmp(rep, "OK", 2) != 0);
		}
	}
	memset(psk, 0, sizeof(psk));

	if (fail) {
		snprintf(cmd, sizeof(cmd), "REMOVE_NETWORK %d", id);
		wpa_req(cmd, rep, sizeof(rep));
		snprintf(err, en, "SET_NETWORK failed");
		return -1;
	}

	snprintf(cmd, sizeof(cmd), "ENABLE_NETWORK %d", id);
	wpa_req(cmd, rep, sizeof(rep));
	wpa_req("SAVE_CONFIG", rep, sizeof(rep));
	wpa_prepare_join(id);
	snprintf(cmd, sizeof(cmd), "SELECT_NETWORK %d", id);
	wpa_req(cmd, rep, sizeof(rep));
	wpa_req("REASSOCIATE", rep, sizeof(rep));
	g_reenable_at = now_ms() + (double)cfg_reenable_ms;
	set_state("CONNECTING");
	logf("added & selected network '%s' (id=%d, secured=%d)", ssid, id, secured);
	*out_id = id;
	return 0;
}

/* ---- Control socket command handler ------------------------------------------------------------------------------ */
static void handle_cmd(Client *c, char *line) {
	while (*line && isspace((unsigned char)*line)) line++;
	size_t l = strlen(line);
	while (l > 0 && isspace((unsigned char)line[l - 1])) line[--l] = 0;
	if (!*line) return;

	char out[512], rep[128], err[128] = "";
	if (!strcmp(line, "ping")) {
		send_all(c->fd, "ok pong\n");
	} else if (!strcmp(line, "state")) {
		snprintf(out, sizeof(out), "ok %s\n", g_state);
		send_all(c->fd, out);
	} else if (!strcmp(line, "radio")) {
		snprintf(out, sizeof(out), "ok %d\n", g_radio == RADIO_ON ? 1 : 0);
		send_all(c->fd, out);
	} else if (!strcmp(line, "status")) {
		snprintf(out, sizeof(out), "ok radio=%d state=%s sig=%d rssi=%d ip=%s ssid=%s\n",
		         g_radio == RADIO_ON ? 1 : 0, g_state, g_sig, g_rssi,
		         g_ip[0] ? g_ip : "-", g_ssid[0] ? g_ssid : "-");
		send_all(c->fd, out);
	} else if (!strcmp(line, "on")) {
		if (do_radio_on("cmd", 1, err, sizeof(err)) == 0) send_all(c->fd, "ok on\n");
		else { snprintf(out, sizeof(out), "err %s\n", err[0] ? err : "failed"); send_all(c->fd, out); }
	} else if (!strcmp(line, "off")) {
		do_radio_off("cmd");
		send_all(c->fd, "ok off\n");
	} else if (!strcmp(line, "ensure")) {
		const char *held = radio_mode_held();
		if (held) {
			snprintf(out, sizeof(out), "err held by %s\n", held);
			send_all(c->fd, out);
		} else if (g_radio != RADIO_ON) {
			send_all(c->fd, "err radio off\n");
		} else {
			g_wpa_need_kick = 1;
			if (g_wpa_cmd_fd < 0) wpa_step_connect();
			else {
				g_wpa_need_kick = 0;
				wpa_req("ENABLE_NETWORK all", rep, sizeof(rep));
				wpa_req("RECONNECT", rep, sizeof(rep));
				wpa_sync_status();
			}
			send_all(c->fd, "ok ensuring\n");
		}
	} else if (!strncmp(line, "join ", 5)) {
		int id = atoi(line + 5);
		if (do_radio_on("join", 0, err, sizeof(err)) != 0) {
			snprintf(out, sizeof(out), "err %s\n", err[0] ? err : "failed");
			send_all(c->fd, out);
		} else if (wpa_wait_ready(4000) == 0) {
			char cmd[64];
			wpa_prepare_join(id);
			snprintf(cmd, sizeof(cmd), "SELECT_NETWORK %d", id);
			if (wpa_req(cmd, rep, sizeof(rep)) == 0 && strncmp(rep, "OK", 2) == 0) {
				wpa_req("REASSOCIATE", rep, sizeof(rep));
				g_reenable_at = now_ms() + (double)cfg_reenable_ms;
				set_state("CONNECTING");
				snprintf(out, sizeof(out), "ok joining %d\n", id);
				send_all(c->fd, out);
			} else {
				g_joining_id = -1;
				send_all(c->fd, "err select failed\n");
			}
		} else {
			send_all(c->fd, "err wpa unavailable\n");
		}
	} else if (!strcmp(line, "disconnect")) {
		stop_dhcp();
		flush_iface_ip();
		if (g_wpa_cmd_fd >= 0) wpa_req("DISCONNECT", rep, sizeof(rep));
		g_ssid[0] = 0;
		set_sig(0, 0);
		if (g_radio == RADIO_ON) set_state("READY");
		send_all(c->fd, "ok disconnected\n");
	} else if (!strcmp(line, "reconnect") || !strncmp(line, "reconnect ", 10)) {
		int has_id = !strncmp(line, "reconnect ", 10);
		int id = has_id ? atoi(line + 10) : -1;
		if (do_radio_on("reconnect", 0, err, sizeof(err)) != 0) {
			snprintf(out, sizeof(out), "err %s\n", err[0] ? err : "failed");
			send_all(c->fd, out);
		} else if (wpa_wait_ready(4000) == 0) {
			stop_dhcp();
			flush_iface_ip();
			wpa_req("DISCONNECT", rep, sizeof(rep));
			if (has_id && id >= 0) {
				char cmd[64];
				wpa_prepare_join(id);
				snprintf(cmd, sizeof(cmd), "SELECT_NETWORK %d", id);
				wpa_req(cmd, rep, sizeof(rep));
				wpa_req("REASSOCIATE", rep, sizeof(rep));
				g_reenable_at = now_ms() + (double)cfg_reenable_ms;
			} else {
				wpa_req("BLACKLIST clear", rep, sizeof(rep));
				wpa_req("BSSID_IGNORE clear", rep, sizeof(rep));
				wpa_req("ENABLE_NETWORK all", rep, sizeof(rep));
				wpa_req("RECONNECT", rep, sizeof(rep));
			}
			set_state("CONNECTING");
			send_all(c->fd, "ok reconnecting\n");
		} else {
			send_all(c->fd, "err wpa unavailable\n");
		}
	} else if (!strcmp(line, "scan") || !strncmp(line, "scan ", 5)) {
		/* every channel, or "scan FREQ,FREQ…": those only (MHz). One at a time: wpa_supplicant refuses a second while
		 * one runs, and so it is said */
		const char *freqs = line[4] ? line + 5 : "";
		if (g_radio != RADIO_ON || g_wpa_cmd_fd < 0) {
			send_all(c->fd, "err radio off\n");
		} else if (strspn(freqs, "0123456789,") != strlen(freqs) || strlen(freqs) > 120) {
			send_all(c->fd, "err channels\n");
		} else {
			char cmd[160] = "SCAN";
			if (freqs[0]) snprintf(cmd, sizeof(cmd), "SCAN freq=%s", freqs);
			rep[0] = 0;
			if (wpa_req(cmd, rep, sizeof(rep)) == 0 && !strncmp(rep, "OK", 2)) send_all(c->fd, "ok scanning\n");
			else send_all(c->fd, !strncmp(rep, "FAIL-BUSY", 9) ? "err busy\n" : "err scan failed\n");
		}
	} else if (!strcmp(line, "heard") || !strncmp(line, "heard ", 6)) {
		handle_heard(c->fd, line + 5);
	} else if (!strcmp(line, "dump")) {
		handle_dump(c->fd);
	} else if (!strncmp(line, "add-file ", 9)) {
		int id = -1;
		if (add_network_from_file(line + 9, &id, err, sizeof(err)) == 0) {
			snprintf(out, sizeof(out), "ok added %d\n", id);
			send_all(c->fd, out);
		} else {
			snprintf(out, sizeof(out), "err %s\n", err[0] ? err : "add failed");
			send_all(c->fd, out);
		}
	} else if (!strncmp(line, "forget ", 7)) {
		int id = atoi(line + 7);
		if (g_wpa_cmd_fd >= 0) {
			char cmd[64];
			snprintf(cmd, sizeof(cmd), "REMOVE_NETWORK %d", id);
			if (wpa_req(cmd, rep, sizeof(rep)) == 0 && strncmp(rep, "OK", 2) == 0) {
				wpa_req("SAVE_CONFIG", rep, sizeof(rep));
				logf("forgot network id=%d", id);
				send_all(c->fd, "ok removed\n");
			} else {
				send_all(c->fd, "err remove failed\n");
			}
		} else {
			send_all(c->fd, "err wpa unavailable\n");
		}
	} else if (!strncmp(line, "bound ", 6)) {
		const char *ip = line + 6;
		if (g_radio == RADIO_ON) {
			set_ip(ip);
			if (!g_ssid[0] && g_wpa_cmd_fd >= 0) wpa_sync_status();
			wpa_poll_signal();
			set_state("CONNECTED");
		}
		send_all(c->fd, "ok bound\n");
	} else if (!strcmp(line, "deconfig")) {
		set_ip("");
		/* udhcpc runs deconfig before DHCP discover; stay CONNECTING while DHCP is in flight on an associated SSID */
		if (g_radio == RADIO_ON && !(g_dhcp_pid > 0 && g_ssid[0])) set_state("READY");
		send_all(c->fd, "ok deconfig\n");
	} else if (!strcmp(line, "ap-pause")) {
		logf("ap-pause: pausing STA wpa_supplicant & dhcp for AP mode");
		g_radio = RADIO_AP;
		g_reenable_at = 0;
		g_wpa_boot_until = 0;
		g_iface_up = 0;
		g_wpa_need_kick = 0;
		stop_dhcp_and_wpa();
		set_ip("");
		g_ssid[0] = 0;
		set_sig(0, 0);
		set_state("NA");
		send_all(c->fd, "ok ap-paused\n");
	} else if (!strcmp(line, "ap-start")) {
		/* (between ap-pause and ap-resume: this daemon's wpa_supplicant is never on a radio that is an access point,
		 * and a radio mode holds this as it holds the station) */
		const char *held = radio_mode_held();
		if (held) {
			logf("ap-start refused: held by %s", held);
			snprintf(out, sizeof(out), "err held by %s\n", held);
			send_all(c->fd, out);
		} else if (g_radio != RADIO_AP) {
			send_all(c->fd, "err not paused\n");
		} else if (radio_hw_mode('A') != 0) {
			logf("ap-start: %s takes no A: %s", cfg_wmt_dev, strerror(errno));
			send_all(c->fd, "err no AP mode\n");
		} else {
			logf("ap-start: the radio is an access point");
			send_all(c->fd, "ok ap-started\n");
		}
	} else if (!strcmp(line, "ap-stop")) {
		/* (asked for whatever this daemon knows: hostnet.sh ends a network that outlived a restart of it too) */
		if (radio_hw_mode('S') != 0) {
			logf("ap-stop: %s takes no S: %s", cfg_wmt_dev, strerror(errno));
			send_all(c->fd, "err no station mode\n");
		} else {
#ifdef __linux__
			/* Reset station interface type after ap0 teardown (only on real device iface, never mock tests). */
			if (strcmp(cfg_iface, "lo") && !getenv("CYBERSLATE_NETD_MOCK")) {
				char cmd[256];
				snprintf(cmd, sizeof(cmd),
				         "ip link set %s down 2>/dev/null; iw dev %s set type managed 2>/dev/null; ip link set %s up 2>/dev/null",
				         cfg_iface, cfg_iface, cfg_iface);
				(void)system(cmd);
			}
#endif
			logf("ap-stop: the radio is a station");
			send_all(c->fd, "ok ap-stopped\n");
		}
	} else if (!strcmp(line, "ap-resume") || !strncmp(line, "ap-resume ", 10)) {
		int want_on = !strncmp(line, "ap-resume 0", 11) ? 0 : 1;
		logf("ap-resume: returning from AP mode (want_on=%d)", want_on);
		g_radio = RADIO_OFF;
		if (want_on && !radio_mode_held()) {
			do_radio_on("ap-resume", 1, err, sizeof(err));
		} else {
			do_radio_off("ap-resume");
		}
		send_all(c->fd, "ok ap-resumed\n");
	} else if (!strcmp(line, "subscribe")) {
		c->subscribed = 1;
		send_all(c->fd, "ok subscribed\n");
	} else if (!strcmp(line, "quit")) {
		send_all(c->fd, "ok bye\n");
		g_stop = 1;
	} else {
		send_all(c->fd, "err unknown command\n");
	}
}

static void client_close(Client *c) {
	if (c->fd < 0) return;
	close(c->fd);
	c->fd = -1;
	c->subscribed = 0;
	c->len = 0;
}

static void client_read(Client *c) {
	ssize_t n = read(c->fd, c->buf + c->len, sizeof(c->buf) - 1 - c->len);
	if (n <= 0) {
		if (n < 0 && (errno == EINTR || errno == EAGAIN)) return;
		client_close(c);
		return;
	}
	c->len += (size_t)n;
	c->buf[c->len] = 0;
	char *start = c->buf, *nl;
	while ((nl = strchr(start, '\n')) != NULL) {
		*nl = 0;
		handle_cmd(c, start);
		start = nl + 1;
		if (c->fd < 0) return;
	}
	size_t rem = strlen(start);
	if (rem >= sizeof(c->buf) - 1) rem = 0;
	if (rem > 0) memmove(c->buf, start, rem);
	c->len = rem;
}

/* ---- Server socket & CLI client mode ----------------------------------------------------------------------------- */
static void ensure_parent_dir(const char *path) {
	char d[256];
	snprintf(d, sizeof(d), "%s", path);
	char *s = strrchr(d, '/');
	if (s && s != d) { *s = 0; mkdir(d, 0755); }
}

static int open_server_sock(const char *path) {
	ensure_parent_dir(path);
	int fd = socket(AF_UNIX, SOCK_STREAM, 0);
	if (fd < 0) return -1;
	struct sockaddr_un sa;
	memset(&sa, 0, sizeof(sa));
	sa.sun_family = AF_UNIX;
	snprintf(sa.sun_path, sizeof(sa.sun_path), "%s", path);
	unlink(path);
	if (bind(fd, (struct sockaddr *)&sa, sizeof(sa)) < 0 || listen(fd, 8) < 0) {
		close(fd);
		return -1;
	}
	chmod(path, 0660);
	return fd;
}

static int run_client_cmd(int argc, char **argv) {
	const char *sock = env_or("CYBERSLATE_NETD_SOCK", "/var/run/cyberslate/netd.sock");
	char cmd[256] = "";
	size_t off = 0;
	for (int i = 0; i < argc && off + 2 < sizeof(cmd); i++)
		off += (size_t)snprintf(cmd + off, sizeof(cmd) - off, "%s%s", i ? " " : "", argv[i]);
	if (!cmd[0]) return 2;

	int is_dump = !strcmp(cmd, "dump") || !strcmp(cmd, "heard") || !strncmp(cmd, "heard ", 6);   /* (lines up to END) */
	int bare = (!strcmp(cmd, "state") || !strcmp(cmd, "radio"));

	int fd = socket(AF_UNIX, SOCK_STREAM, 0);
	if (fd < 0) return 1;
	struct timeval tv = {5, 0};
	setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
	setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
	struct sockaddr_un sa;
	memset(&sa, 0, sizeof(sa));
	sa.sun_family = AF_UNIX;
	snprintf(sa.sun_path, sizeof(sa.sun_path), "%s", sock);
	if (connect(fd, (struct sockaddr *)&sa, sizeof(sa)) < 0) {
		close(fd);
		return 1;
	}
	char req[260];
	int n = snprintf(req, sizeof(req), "%s\n", cmd);
	if (write(fd, req, (size_t)n) != n) {
		close(fd);
		return 1;
	}

	if (is_dump) {
		FILE *in = fdopen(fd, "r");
		char line[256];
		while (in && fgets(line, sizeof(line), in)) {
			if (!strcmp(line, "END\n") || !strcmp(line, "END\r\n")) break;
			fputs(line, stdout);
		}
		if (in) fclose(in);
		else close(fd);
		return 0;
	}

	char rep[512];
	size_t rlen = 0;
	while (rlen + 1 < sizeof(rep)) {
		char ch;
		ssize_t r = read(fd, &ch, 1);
		if (r <= 0) break;
		if (ch == '\n') break;
		if (ch != '\r') rep[rlen++] = ch;
	}
	rep[rlen] = 0;
	close(fd);
	if (strncmp(rep, "ok", 2) != 0) {
		if (rep[0]) fprintf(stderr, "%s\n", rep);
		return 1;
	}
	if (bare && !strncmp(rep, "ok ", 3)) printf("%s\n", rep + 3);
	else printf("%s\n", rep);
	return 0;
}

static void load_config(void) {
	snprintf(cfg_sock, sizeof(cfg_sock), "%s", env_or("CYBERSLATE_NETD_SOCK", "/var/run/cyberslate/netd.sock"));
	snprintf(cfg_wpa_conf, sizeof(cfg_wpa_conf), "%s", env_or("CYBERSLATE_NETD_WPA_CONF", "/var/local/cyberslate/wpa_supplicant.conf"));
	snprintf(cfg_wpa_ctrl_dir, sizeof(cfg_wpa_ctrl_dir), "%s", env_or("CYBERSLATE_NETD_WPA_CTRL_DIR", "/var/run/wpa_supplicant"));
	snprintf(cfg_iface, sizeof(cfg_iface), "%s", env_or("CYBERSLATE_NETD_IFACE", "wlan0"));
	snprintf(cfg_wmt_dev, sizeof(cfg_wmt_dev), "%s", env_or("CYBERSLATE_NETD_WMT_DEV", "/dev/wmtWifi"));
	snprintf(cfg_radio_on_cmd, sizeof(cfg_radio_on_cmd), "%s", env_or("CYBERSLATE_NETD_RADIO_ON_CMD", ""));
	snprintf(cfg_radio_off_cmd, sizeof(cfg_radio_off_cmd), "%s", env_or("CYBERSLATE_NETD_RADIO_OFF_CMD", ""));
	const char *def_wpa = access("/usr/bin/wpa_supplicant", X_OK) == 0 ? "/usr/bin/wpa_supplicant" :
	                      access("/bin/wpa_supplicant", X_OK) == 0     ? "/bin/wpa_supplicant" :
	                                                                     "/usr/bin/wpa_supplicant";
	snprintf(cfg_wpa_bin, sizeof(cfg_wpa_bin), "%s", env_or("CYBERSLATE_NETD_WPA_BIN", def_wpa));
	char def_dhcp[256];
	snprintf(def_dhcp, sizeof(def_dhcp),
	         "/sbin/udhcpc -f -i %s -s /opt/cyberslate/dhcp.sh -t 8 -T 2 -A 10", cfg_iface);
	snprintf(cfg_dhcp_cmd, sizeof(cfg_dhcp_cmd), "%s", env_or("CYBERSLATE_NETD_DHCP_CMD", def_dhcp));
	snprintf(cfg_flush_cmd, sizeof(cfg_flush_cmd), "%s", env_or("CYBERSLATE_NETD_FLUSH_CMD", ""));
	snprintf(cfg_radio_conf, sizeof(cfg_radio_conf), "%s", env_or("CYBERSLATE_NETD_RADIO_CONF", "/mnt/onboard/cyberslate/config/radio.conf"));
	cfg_init_off = env_int("CYBERSLATE_NETD_INIT_OFF", 0);
	cfg_giveup_ms = env_int("CYBERSLATE_NETD_GIVEUP_MS", 900000);
	snprintf(cfg_hotspots, sizeof(cfg_hotspots), "%s", env_or("CYBERSLATE_NETD_HOTSPOTS", "/mnt/onboard/cyberslate/config/wifi-hotspots"));
	snprintf(cfg_route, sizeof(cfg_route), "%s", env_or("CYBERSLATE_NETD_ROUTE", "/proc/net/route"));
	cfg_sig_poll_ms = env_int("CYBERSLATE_NETD_SIG_POLL_MS", 15000);
	if (cfg_sig_poll_ms < 200) cfg_sig_poll_ms = 200;
	cfg_reenable_ms = env_int("CYBERSLATE_NETD_REENABLE_MS", 25000);
	if (cfg_reenable_ms < 500) cfg_reenable_ms = 500;
}

int main(int argc, char **argv) {
	if (argc > 1 && (!strcmp(argv[1], "-h") || !strcmp(argv[1], "--help"))) {
		printf("usage: cyberslate-netd [--cmd CMD [ARGS...]]   (configure via CYBERSLATE_NETD_* env vars)\n");
		return 0;
	}
	if (argc > 2 && !strcmp(argv[1], "--cmd")) return run_client_cmd(argc - 2, argv + 2);
	if (argc > 1) {   /* (a word after its name is not a command to the daemon: run so, it would be a second daemon) */
		fprintf(stderr, "cyberslate-netd: to ask the daemon something: cyberslate-netd --cmd %s\n", argv[1]);
		return 2;
	}

	signal(SIGPIPE, SIG_IGN);
	signal(SIGTERM, on_sig);
	signal(SIGINT, on_sig);

	load_config();
	for (int i = 0; i < MAX_CLIENTS; i++) g_clients[i].fd = -1;

	g_srv_fd = open_server_sock(cfg_sock);
	if (g_srv_fd < 0) {
		logf("can't listen on %s: %s", cfg_sock, strerror(errno));
		return 1;
	}

	const char *held = radio_mode_held();
	logf("started (sock=%s iface=%s conf=%s init_off=%d held=%s)",
	     cfg_sock, cfg_iface, cfg_wpa_conf, cfg_init_off, held ? held : "none");

	if (!cfg_init_off && !held) {
		char err[128];
		do_radio_on("startup", 1, err, sizeof(err));
	} else {
		do_radio_off(held ? held : "init_off");
	}

	double power_at = 0;   /* the power daemon is looked for then */
	while (!g_stop) {
		/* Reap any exited managed children */
		int st = 0;
		pid_t done;
		while ((done = waitpid(-1, &st, WNOHANG)) > 0) {
			if (done == g_wpa_pid) {
				g_wpa_pid = -1;
				wpa_close_socks();
				logf("wpa_supplicant exited (status=%d)", st);
			} else if (done == g_dhcp_pid) {
				g_dhcp_pid = -1;
				logf("dhcp client exited (status=%d)", st);
			}
		}

		double t = now_ms();
		if (g_power.fd < 0 && t >= power_at) power_at = t + POWER_RETRY_MS, power_hear_open(&g_power);

		/* Keep wpa_supplicant connected while radio is on (fast 150 ms ticks right after radio on, then 2 s) */
		double wpa_gap = (t < g_wpa_boot_until) ? 150.0 : 2000.0;
		if (g_radio == RADIO_ON && g_wpa_cmd_fd < 0 && t - g_last_wpa_try_ms >= wpa_gap) {
			wpa_step_connect();
		}

		/* Re-enable all saved networks after a targeted SELECT_NETWORK window so future roaming works */
		if (g_reenable_at > 0 && t >= g_reenable_at) {
			g_reenable_at = 0;
			if (g_radio == RADIO_ON && g_wpa_cmd_fd >= 0) {
				char rep[64];
				wpa_req("ENABLE_NETWORK all", rep, sizeof(rep));
			}
		}

		/* Periodic signal poll while connected */
		if (g_radio == RADIO_ON && !strcmp(g_state, "CONNECTED") && g_wpa_cmd_fd >= 0 &&
		    t - g_last_sig_ms >= (double)cfg_sig_poll_ms) {
			wpa_poll_signal();
		}

		/* A phone's hotspot stops serving a quiet client after ~90 s. On a network marked as one (Settings › Wi-Fi ›
		 * the network; unmarked, by a phone's address range), one 1-byte UDP datagram goes to the gateway's discard
		 * port every 25 s while connected: awake and in standby alike, no internet traffic, no cellular bytes. */
		if (g_radio == RADIO_ON && !strcmp(g_state, "CONNECTED") && g_ip[0] && strcmp(cfg_wpa_bin, "none") != 0) {
			if (t - g_last_keepalive_ms >= 25000.0) {
				g_last_keepalive_ms = t;
				char gw[32] = "";
				if (!hotspot_marked()) g_keepalive_logged = 0;
				else if (gateway(gw, sizeof(gw))) {
					int ufd = socket(AF_INET, SOCK_DGRAM, 0);
					if (ufd >= 0) {
						fcntl(ufd, F_SETFL, O_NONBLOCK);
						fcntl(ufd, F_SETFD, FD_CLOEXEC);
						struct sockaddr_in sa;
						memset(&sa, 0, sizeof(sa));
						sa.sin_family = AF_INET;
						sa.sin_port = htons(9);
						if (inet_pton(AF_INET, gw, &sa.sin_addr) == 1) {
							char z = 0;
							if (sendto(ufd, &z, 1, MSG_DONTWAIT, (struct sockaddr *)&sa, sizeof(sa)) >= 0 && !g_keepalive_logged) {
								g_keepalive_logged = 1;
								logf("hotspot keepalive active (%s, gw %s)", g_ssid, gw);
							}
						}
						close(ufd);
					}
				}
			}
		} else {
			g_keepalive_logged = 0;
		}

		/* The radio on and nothing joined for 15 minutes: off, and said (`gaveup`), so that it isn't left looking
		 * for a network that isn't there. The shell turns it on again at the charger, at a wake, or when asked. */
		if (g_radio == RADIO_ON && strcmp(g_state, "CONNECTED") != 0) {
			if (g_unjoined_since <= 0) g_unjoined_since = t;
			else if (t - g_unjoined_since >= (double)cfg_giveup_ms) {
				g_unjoined_since = 0;
				logf("no network joined in %d min: the radio off", cfg_giveup_ms / 60000);
				broadcast("gaveup");
				do_radio_off("no network found");
			}
		} else g_unjoined_since = 0;

		/* Periodic kernel IP check on real Linux wlan0 (and PENDING scan completion check) */
		if (g_radio == RADIO_ON && t - g_last_ip_chk_ms >= 3000.0) {
			g_last_ip_chk_ms = t;
			if (!strcmp(g_state, "PENDING") && g_wpa_cmd_fd >= 0) wpa_sync_status();
			if (strcmp(cfg_wpa_bin, "none") != 0) {
				char ip[32];
				if (read_iface_ip(ip, sizeof(ip))) {
					if (g_ssid[0] && (!g_ip[0] || strcmp(g_ip, ip) != 0)) {
						set_ip(ip);
						if (strcmp(g_state, "CONNECTED") != 0) set_state("CONNECTED");
					}
				} else if (!strcmp(g_state, "CONNECTED") && g_ssid[0]) {
					set_ip("");
					set_state("CONNECTING");
					if (g_dhcp_pid <= 0) start_dhcp();
				}
			}
		}

		fd_set rfds;
		FD_ZERO(&rfds);
		int maxfd = g_srv_fd;
		FD_SET(g_srv_fd, &rfds);
		if (g_wpa_mon_fd >= 0) {
			FD_SET(g_wpa_mon_fd, &rfds);
			if (g_wpa_mon_fd > maxfd) maxfd = g_wpa_mon_fd;
		}
		if (g_power.fd >= 0) {
			FD_SET(g_power.fd, &rfds);
			if (g_power.fd > maxfd) maxfd = g_power.fd;
		}
		for (int i = 0; i < MAX_CLIENTS; i++) {
			if (g_clients[i].fd >= 0) {
				FD_SET(g_clients[i].fd, &rfds);
				if (g_clients[i].fd > maxfd) maxfd = g_clients[i].fd;
			}
		}

		struct timeval tv = {0, (g_radio == RADIO_ON && g_wpa_cmd_fd < 0 && t < g_wpa_boot_until) ? 150000 : 500000};
		int r = select(maxfd + 1, &rfds, NULL, NULL, &tv);
		if (r < 0) {
			if (errno == EINTR) continue;
			break;
		}
		if (r == 0) continue;

		if (FD_ISSET(g_srv_fd, &rfds)) {
			int cfd = accept(g_srv_fd, NULL, NULL);
			if (cfd >= 0) {
				fcntl(cfd, F_SETFL, O_NONBLOCK);
				fcntl(cfd, F_SETFD, FD_CLOEXEC);
				int slot = -1;
				for (int i = 0; i < MAX_CLIENTS; i++)
					if (g_clients[i].fd < 0) { slot = i; break; }
				if (slot >= 0) {
					g_clients[slot].fd = cfd;
					g_clients[slot].subscribed = 0;
					g_clients[slot].len = 0;
				} else {
					send_all(cfd, "err too many clients\n");
					close(cfd);
				}
			}
		}
		if (g_wpa_mon_fd >= 0 && FD_ISSET(g_wpa_mon_fd, &rfds))
			handle_wpa_event();
		if (g_power.fd >= 0 && FD_ISSET(g_power.fd, &rfds) && power_hear_read(&g_power) < 0)
			power_hear_lost(&g_power);

		for (int i = 0; i < MAX_CLIENTS; i++)
			if (g_clients[i].fd >= 0 && FD_ISSET(g_clients[i].fd, &rfds))
				client_read(&g_clients[i]);
	}

	logf("stopping");
	for (int i = 0; i < MAX_CLIENTS; i++) client_close(&g_clients[i]);
	stop_dhcp_and_wpa();
	if (g_srv_fd >= 0) close(g_srv_fd);
	unlink(cfg_sock);
	logf("stopped");
	return 0;
}
