/*
 * SSH — the on/off switch for the SSH server (dropbear, key login only, port
 * 2222). Starting and stopping is kapps/apps/ssh.sh (firewall, keys, the 2 h
 * auto-stop); this screen shows the address, the host key and time left.
 * Without a Wi-Fi address it offers "Turn Wi-Fi on" (airplane mode off,
 * Amazon's com.lab126.cmd wirelessEnable) or "Reconnect Wi-Fi", so SSH can be
 * brought up without leaving for the Wi-Fi screen.
 *
 * ssh_script, ssh_keys_file, ssh_dropbear: set by cyberslate/src/main.c for its standalone sshd/ (sshd.sh, which also
 * turns Wi-Fi on when starting); NULL falls back to kapps' own.
 * ssh_wake_file: enables the "Back on after sleep" switch above the button; when the file exists, sleepscreen.c starts
 * sshd.sh on every wake with KSSH_IDLE=600 so SSH stops after 10 minutes with no login (/var/run/kssh.idle holds the
 * timeout while running).
 */
#include <signal.h>
#include <stdio.h>
#include <sys/stat.h>
#include <unistd.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "apps.h"
#include "cyberslate.h"

#define PORT 2222
#define MAX_SECS 7200   /* ssh.sh's auto-stop */
const char *ssh_script, *ssh_keys_file, *ssh_dropbear;
const char *ssh_wake_file;
const char *ssh_stay_file;   /* (apps.h) */
int ssh_switching;            /* (apps.h) guards against starting/stopping sshd.sh concurrently from two switches */
int ssh_stay_on(void) { return ssh_stay_file && access(ssh_stay_file, F_OK) == 0; }
const char *ssh_name;   /* set: the Mac finds it by this name too (the Kindle Basic 2024: cyberslate.local, sshd/kmdns) */
/* Set by CyberSlate's prog_init (sshshare.c): adds "Add a computer" in the header to share a client key via QR code.
 * NULL on Bitchit, which never displays private keys. */
void (*ssh_share_open)(void);
static void cs_path(char *p, size_t n, const char *set, const char *base, const char *rel) {
	if (set) snprintf(p, n, "%s", set);
	else snprintf(p, n, "%s/%s", base, rel);
}
static char fp[128], msg[200];
static int busy, keys, shown_sig;
static int radio = -1, radio_busy, wifi_working;   /* wirelessEnable: -1 unknown */
static double checked, wifi_since;
enum { HOT_TOGGLE = 1, HOT_WIFI, HOT_WAKE, HOT_SHARE, HOT_STAY };
#define WAKE_Y 734.0   /* the switch's row (ssh_wake_file set) */
#define STAY_Y 636.0   /* "Stay on" row above WAKE_Y (replaces the explanatory note when ssh_stay_file is set) */

static int ssh_port(void) { return startup_is_kobo() ? 22 : PORT; }
static void ensure_parent(const char *path) {
	char dir[600];
	snprintf(dir, sizeof(dir), "%s", path);
	char *sl = strrchr(dir, '/');
	if (sl && sl > dir) { *sl = 0; mkdir(dir, 0755); }
}
static int wake_on(void) { return ssh_wake_file && access(ssh_wake_file, F_OK) == 0; }
static int idle_secs(void) {   /* > 0: this SSH was started by a wake and stops after that long with no login */
	char b[32];
	return read_file("/var/run/kssh.idle", b, sizeof(b)) > 0 ? atoi(b) : 0;
}
static void wake_row(void) {
	int on = wake_on();
	text_box(SEMI, 12, MARGIN, WAKE_Y, DW - 2 * MARGIN - 130, 44, LEFT, BLACK, "Back on after sleep");
	text_box(SANS, 9, MARGIN, WAKE_Y + 40, DW - 2 * MARGIN - 130, 34, LEFT, DARK,
		 ssh_stay_on() ? "Stay on: every wake starts SSH" : on ? "Each wake starts SSH; off again after 10 min with no login"
			 : "Off: SSH stays off after a sleep");
	switch_pill(DW - MARGIN - SWITCH_W, WAKE_Y + 8, on || ssh_stay_on(), ssh_stay_on() ? GRAY : BLACK);
	hot_shape(HOT_WAKE, MARGIN, WAKE_Y - 6, DW - 2 * MARGIN, 88, DW - MARGIN - SWITCH_W, WAKE_Y + 8, SWITCH_W, SWITCH_H, SWITCH_H / 2);
}
/* "Stay on" dev mode: presence of ssh_stay_file disables the 2 h and idle auto-stops in sshd.sh, restarts SSH on
 * every wake and watcher start (sleepscreen.c), holds the Kindle awake while a login is active or within 30 min of
 * one (awake.c, sshd.sh watchdog), and turns itself and SSH off after 24 h with no login. */
static void stay_row(void) {
	int on = ssh_stay_on();
	text_box(SEMI, 12, MARGIN, STAY_Y, DW - 2 * MARGIN - 130, 44, LEFT, BLACK, "Stay on");
	text_box(SANS, 9, MARGIN, STAY_Y + 40, DW - 2 * MARGIN - 130, 34, LEFT, DARK,
		 on ? "Never stops; keeps it awake 30 min after a login; off after a day unused" : "Off: SSH stops after 2 hours");
	switch_pill(DW - MARGIN - SWITCH_W, STAY_Y + 8, on, BLACK);
	hot_shape(HOT_STAY, MARGIN, STAY_Y - 6, DW - 2 * MARGIN, 88, DW - MARGIN - SWITCH_W, STAY_Y + 8, SWITCH_W, SWITCH_H, SWITCH_H / 2);
}

static int ssh_running(void) {
	return getenv("CYBERSLATE_FAKE_SSH") != NULL || ssh_is_running();
}
static long started_at(void) {
	char b[32];
	if (getenv("CYBERSLATE_FAKE_SSH")) return time(NULL) - 1800;
	if (read_file("/var/run/kssh.started", b, sizeof(b)) > 0) return atol(b);
	return time(NULL);
}

static void got_fp(int st, const char *out, void *ctx) {
	(void)st, (void)ctx;
	snprintf(fp, sizeof(fp), "%.*s", (int)strcspn(out, "\n"), out);
	if (top() == &ssh_screen) redraw(RD_FAST);
}
static int count_keys(void) {
	char p[512], b[8192];
	cs_path(p, sizeof(p), ssh_keys_file, cs_home, "ssh/authorized_keys");
	if (read_file(p, b, sizeof(b)) <= 0) return 0;
	int n = 0;
	for (char *l = b; *l; l = strchr(l, '\n') ? strchr(l, '\n') + 1 : l + strlen(l))
		if (*l && *l != '\n' && *l != '#') n++;
	return n;
}
static int signature(void) {   /* what's on screen: on/off, IP, minute */
	char ip[32];
	wifi_ip(ip, sizeof(ip));
	int h = ssh_running() * 7919 + (int)(time(NULL) / 60) + radio * 131 + wifi_working * 17;
	for (char *c = ip; *c; c++) h = h * 31 + *c;
	return h;
}

static void got_radio(int st, const char *out, void *ctx) {
	(void)st, (void)ctx;
	radio_busy = 0;
	int r = *out == '1' ? 1 : *out == '0' ? 0 : -1;
	if (r != radio) {
		radio = r;
		if (top() == &ssh_screen) redraw(RD_FAST);
	}
}
static void ask_radio(void) {
	if (radio_busy) return;
	if (netd_active()) {
		int r = -1;
		if (netd_status(&r, NULL, 0, NULL, NULL, 0, NULL, 0) == 0) {
			char b[8];
			snprintf(b, sizeof(b), "%d\n", r);
			got_radio(0, b, NULL);
			return;
		}
	}
	radio_busy = 1;
	spawn("lipc-get-prop com.lab126.cmd wirelessEnable 2>/dev/null", got_radio, NULL);
}

static void enter(void) {
	msg[0] = 0;
	wifi_working = 0;
	ask_radio();
	keys = count_keys();
	if (!fp[0]) {
		char cmd[800], db[512];
		if (!ssh_dropbear) {
			snprintf(cmd, sizeof(cmd),
				 "ssh-keygen -lf /etc/ssh/ssh_host_ed25519_key.pub 2>/dev/null | awk '{print $2}'");
		} else {
			cs_path(db, sizeof(db), ssh_dropbear, cs_dir, "bin/dropbearmulti");
			snprintf(cmd, sizeof(cmd),
				 "'%s' dropbearkey -y -f /var/local/kssh/ed25519 2>/dev/null | sed -n 's/^Fingerprint: //p'", db);
		}
		unsigned m = spawn_mark();
		spawn(cmd, got_fp, NULL);
		ui_run_since(m, 600);
	}
	checked = now_ms();
}

/* the Wi-Fi button, shown while there is no address */
static void wifi_button(double y) {
	const char *l = wifi_working ? "Wi-Fi: working…" : radio == 0 ? "Turn Wi-Fi on" : "Reconnect Wi-Fi";
	double w = 420;
	button(wifi_working ? -1 : HOT_WIFI, DW / 2 - w / 2, y, w, 76, l, 0);
}

static void draw(void) {
	char s[256], ip[32];
	clear_screen(WHITE);
	header("SSH", ssh_share_open ? "Add a computer" : NULL, ssh_share_open ? HOT_SHARE : 0);
	int on = ssh_running(), have_ip = wifi_ip(ip, sizeof(ip));
	shown_sig = signature();
	/* status pill */
	double cy = 150;
	const char *st = on ? "SSH is on" : "SSH is off";
	double w = text_w(SEMI, 13, st) + 80;
	if (on) round_rect(DW / 2 - w / 2, cy - 30, w, 60, 30, BLACK);
	else round_frame(DW / 2 - w / 2, cy - 30, w, 60, 30, 3, BLACK);
	disc(DW / 2 - w / 2 + 34, cy, 8, on ? WHITE : BLACK);
	text_box(SEMI, 13, DW / 2 - w / 2 + 50, cy - 30, w - 64, 60, CENTRE, on ? WHITE : BLACK, st);

	if (on) {
		if (!have_ip) {
			text_box(SEMI, 17, MARGIN, 196, DW - 2 * MARGIN, 80, CENTRE, BLACK,
				 radio == 0 ? "Wi-Fi is off" : "Waiting for Wi-Fi…");
			wifi_button(286);
		} else {
			int port = ssh_port();
			text_box(BOLD, 26, MARGIN, 210, DW - 2 * MARGIN, 100, CENTRE, BLACK, ip);
			if (port == 22) snprintf(s, sizeof(s), "ssh root@%s", ip);
			else snprintf(s, sizeof(s), "ssh -p %d root@%s", port, ssh_name ? ssh_name : ip);
			text_box(MONO, 10, MARGIN, 310, DW - 2 * MARGIN, 40, CENTRE, DARK, s);
		}
		double py = 380, x = MARGIN + 24, rw = DW - 2 * MARGIN - 48;
		panel(MARGIN, py, DW - 2 * MARGIN, 230);
		snprintf(s, sizeof(s), "%d · key login only", ssh_port());
		kv_row(x, py + 12, rw, "Port", s);
		long t0 = started_at(), left = (MAX_SECS - (time(NULL) - t0)) / 60;
		time_t end = t0 + MAX_SECS;
		char at[32];
		strftime(at, sizeof(at), "%I:%M %p", localtime(&end));
		int idle = idle_secs();
		if (ssh_stay_on()) snprintf(s, sizeof(s), "never (Stay on)");
		else if (idle > 0) snprintf(s, sizeof(s), "%d min with no login, or %s", idle / 60, at[0] == '0' ? at + 1 : at);
		else snprintf(s, sizeof(s), "in %ld min (%s)", left < 0 ? 0 : left, at[0] == '0' ? at + 1 : at);
		kv_row(x, py + 62, rw, "Stops by itself", s);
		text(SANS, 10, x, py + 122, DARK, "Host key (SHA256)");
		text_wrap(MONO, 8.5, x, py + 160, rw, 2, 0, LEFT, BLACK, fp[0] ? (strncmp(fp, "SHA256:", 7) ? fp : fp + 7) : "…");
		if (!ssh_stay_file) text_wrap(SANS, 10, MARGIN, 640, DW - 2 * MARGIN, ssh_wake_file ? 2 : 3, 0, LEFT, BLACK,
			  ssh_wake_file ? "While SSH is on the Kindle stays awake. The power button turns SSH off and puts "
					  "the Kindle to sleep."
					: "While SSH is on the Kindle stays awake. Pressing the power button turns SSH off and puts "
					  "the Kindle to sleep.");
	} else {
		int port = ssh_port();
		if (ssh_stay_file)   /* (shorter: "Stay on" has the room below) */
			snprintf(s, sizeof(s), "Turning it on turns Wi-Fi on and starts an SSH server on port %d (key login only; %d key%s). "
					       "It keeps the Kindle awake.", port, keys, keys == 1 ? "" : "s");
		else snprintf(s, sizeof(s),
			 "Turning it on %sstarts an SSH server on Wi-Fi port %d (key login only; %d key%s in "
			 "%s). It keeps the Kindle awake and stops by itself after 2 hours, "
			 "or when you put the Kindle to sleep.",
			 ssh_script ? "turns Wi-Fi on and " : "", port, keys, keys == 1 ? "" : "s",
			 ssh_keys_file ? ssh_keys_file : "cyberslate/ssh/authorized_keys");
		text_wrap(SANS, 11, MARGIN, 230, DW - 2 * MARGIN, 0, 0, LEFT, BLACK, s);
		double py = ssh_stay_file ? 410 : 470;   /* (room for the Wi-Fi button above "Stay on") */
		panel(MARGIN, py, DW - 2 * MARGIN, 80);
		kv_row(MARGIN + 24, py + 18, DW - 2 * MARGIN - 48, "Wi-Fi",
		       have_ip ? ip : radio == 0 ? "off (airplane mode)" : "not connected");
		if (!have_ip) wifi_button(py + (ssh_stay_file ? 100 : 110));
	}
	if (ssh_stay_file) stay_row();
	if (ssh_wake_file) wake_row();
	if (msg[0]) text_wrap(SANS, 10, MARGIN, ssh_wake_file ? 806 : 750, DW - 2 * MARGIN, ssh_wake_file ? 1 : 2, 0, CENTRE, BLACK, msg);
	button(HOT_TOGGLE, MARGIN, 840, DW - 2 * MARGIN, 110,
	       busy ? (on ? "Stopping…" : "Starting…") : on ? "Turn SSH off" : "Turn SSH on", 1);
}

static void done(int st, const char *out, void *ctx) {
	(void)ctx;
	busy = 0, ssh_switching = 0;
	/* ssh.sh prints what happened; show its last line if it failed */
	msg[0] = 0;
	if (st != 0) {
		const char *last = out;
		for (const char *p = out; *p; p++)
			if (*p == '\n' && p[1]) last = p + 1;
		snprintf(msg, sizeof(msg), "%.*s", (int)strcspn(last, "\n"), last);
		if (!msg[0]) snprintf(msg, sizeof(msg), "Failed: see %s", ssh_script ? "sshd/ssh.txt" : "cyberslate/logs/ssh.txt");
	}
	logm("ssh: %s (exit %d)", ssh_running() ? "on" : "off", st);
	if (top() == &ssh_screen) redraw(RD_FAST);
}

static void event(const Ev *e) {
	if (e->type == EV_TAP && e->hot == HOT_BACK) { pop(); return; }
	if (e->type == EV_TAP && e->hot == HOT_WIFI && !wifi_working && wifi_mode_held()) {
		snprintf(msg, sizeof(msg), "%s holds Wi-Fi off", wifi_mode_held());
		redraw(RD_FAST);
		return;
	}
	if (e->type == EV_TAP && e->hot == HOT_WIFI && !wifi_working) {
		if (netd_active()) {
			logm("ssh: wifi %s (cyberslate-netd)", radio == 0 ? "on" : "ensure");
			netd_cmd(radio == 0 ? "on" : "ensure", NULL, 0);
		} else if (radio == 0) {
			logm("ssh: wirelessEnable 1");
			lipc_set_bg("com.lab126.cmd", "wirelessEnable", "1");
		} else {
			logm("ssh: wifi ensureConnection");
			lipc_set_str_bg("com.lab126.cmd", "ensureConnection", "wifi");
		}
		wifi_working = 1, wifi_since = now_ms();
		redraw(RD_FAST);
		return;
	}
	if (e->type == EV_TAP && e->hot == HOT_SHARE && ssh_share_open) { ssh_share_open(); return; }
	if (e->type == EV_TAP && e->hot == HOT_STAY && ssh_stay_file) {
		int on = !ssh_stay_on();
		if (on) { ensure_parent(ssh_stay_file); FILE *f = fopen(ssh_stay_file, "w"); if (f) fputs("SSH stays on (the SSH app's Stay on: development)\n", f), fclose(f); }
		else unlink(ssh_stay_file);
		logm("ssh: stay on: %s%s", on ? "on" : "off", ssh_stay_on() == on ? "" : " (failed)");
		redraw(RD_FAST);
		return;
	}
	if (e->type == EV_TAP && e->hot == HOT_WAKE && ssh_stay_on()) return;   /* (Stay on has it: the switch is grey) */
	if (e->type == EV_TAP && e->hot == HOT_WAKE && ssh_wake_file) {
		int on = !wake_on();
		if (on) { ensure_parent(ssh_wake_file); FILE *f = fopen(ssh_wake_file, "w"); if (f) fputs("SSH starts at every wake (the SSH app)\n", f), fclose(f); }
		else unlink(ssh_wake_file);
		logm("ssh: back on after sleep: %s%s", on ? "on" : "off", wake_on() == on ? "" : " (failed)");
		redraw(RD_FAST);
		return;
	}
	if (e->type != EV_TAP || e->hot != HOT_TOGGLE || busy || ssh_switching) return;
	char cmd[800], sp[512];
	cs_path(sp, sizeof(sp), ssh_script, cs_dir, "apps/ssh.sh");
	snprintf(cmd, sizeof(cmd), "sh '%s' %s 2>&1", sp, ssh_running() ? "stop" : "start");
	busy = 1, ssh_switching = 1;
	msg[0] = 0;
	spawn(cmd, done, NULL);
	redraw(RD_FAST);
}

static void tick(void) {
	char ip[32];
	int have_ip = wifi_ip(ip, sizeof(ip));
	if (now_ms() - checked < (wifi_working ? 1500 : 3000) || busy) return;
	checked = now_ms();
	/* "working…" until an address shows up (20 s at most: a known network may be out of range) */
	if (wifi_working && (have_ip || now_ms() - wifi_since > 20000)) wifi_working = 0;
	if (!have_ip) ask_radio();
	if (signature() != shown_sig) redraw(RD_FAST);   /* Wi-Fi came up, a minute passed, auto-stop */
}

Screen ssh_screen = {.name = "ssh", .enter = enter, .draw = draw, .event = event, .tick = tick};
