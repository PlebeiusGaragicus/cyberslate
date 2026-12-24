/*
 * radio.c — CyberSlate radio modes (Boondocking / No emissions) and idle Bluetooth auto-off via cyberslate-netd
 * and cyberslate-btd.
 *
 * Modes persist in config/radio.conf (`mode=boondocking|no-emissions`, `since=EPOCH`), enforced directly by
 * cyberslate-netd, cyberslate-btd, hostnet.sh, and Shell gates (`radio_hold_hook`).
 */
#include <dirent.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include "cfg.h"
#include "cyberslate.h"
#include "plat.h"
#include "ssh.h"

static const char *const WORD[] = {NULL, "Boondocking", "No emissions"};
static const char *const ID[] = {"", "boondocking", "no-emissions"};
static long mt = -2;
static int mode;
static void conf(char *p, size_t n) { cfg_path(p, n, "radio.conf"); }
int radio_mode(void) {
	char p[600], v[32] = "";
	struct stat st;
	if (!cs_home) return 0;
	conf(p, sizeof(p));
	long m = stat(p, &st) == 0 ? (long)st.st_mtime : -1;
	if (m == mt) return mode;
	mt = m;
	cfg_get(p, "mode", v, sizeof(v));
	mode = !v[0] ? RADIO_NORMAL : !strcmp(v, ID[1]) ? RADIO_BOONDOCKING : RADIO_NO_EMISSIONS;
	return mode;
}
static const char *hold(int which) {
	int m = radio_mode();
	if (!m || (which == RADIO_BT && m != RADIO_NO_EMISSIONS)) return NULL;
	return WORD[m];
}
long radio_mode_since(void) {
	char p[600];
	conf(p, sizeof(p));
	return cfg_int(p, "since", 0);
}
void radio_mode_set(int m, const char *who) {
	char p[600], t[24];
	int was = radio_mode();
	if (m == was) return;
	conf(p, sizeof(p));
	cfg_set(p, "mode", ID[m]);
	snprintf(t, sizeof(t), "%ld", (long)time(NULL));
	cfg_set(p, "since", m ? t : "");
	mt = -2;
	if (!m) {   /* (awake and in standby the radios are on: what the mode held off is asked for again) */
		logm("radio: %s off (%s): Wi-Fi%s asked for again", WORD[was], who, was == RADIO_NO_EMISSIONS ? " and Bluetooth" : "");
		wifi_retry(WORD[was]);   /* (not if the owner's own switch keeps it off) */
		if (was == RADIO_NO_EMISSIONS && btd_active()) btd_cmd("on", NULL, 0);
		return;
	}
	logm("radio: %s on (%s): %s", WORD[m], who, m == RADIO_BOONDOCKING ? "Wi-Fi off and held off; Bluetooth as it was"
									   : "Wi-Fi and Bluetooth off and held off");
	{
		char scmd[600];
		const char *sc = ssh_ctl_script();
		snprintf(scmd, sizeof(scmd), "[ -f '%s' ] && [ -f '%s' ] && sh '%s' stop >/dev/null 2>&1",
			 awake_ssh_pidfile(), sc, sc);
		run_bg(scmd);
	}
	wifi_off(WORD[m]);
	if (m == RADIO_NO_EMISSIONS && btd_active()) btd_cmd("off", NULL, 0);
}
void radio_init(void) { radio_hold_hook = hold; }

/* ---- radio enforcement & idle Bluetooth auto-off check ------------------------------------------------------------- */
static int idle_min(void) {
	char p[600];
	conf(p, sizeof(p));
	long m = cfg_int(p, "bt_idle_min", 15);
	return m < 0 ? 15 : (int)m;
}
static int running(const char *comm) {
	DIR *d = opendir("/proc");
	struct dirent *de;
	char want[40], p[64], b[128];
	snprintf(want, sizeof(want), "(%s)", comm);
	int found = 0;
	while (d && !found && (de = readdir(d))) {
		if (de->d_name[0] < '0' || de->d_name[0] > '9') continue;
		snprintf(p, sizeof(p), "/proc/%s/stat", de->d_name);
		found = read_file(p, b, sizeof(b)) > 0 && strstr(b, want) != NULL;
	}
	if (d) closedir(d);
	return found;
}
static void who_was_up(char *o, size_t n) {
	char b[64] = "", p[256];
	int k = 0;
	o[0] = 0;
	if (ssh_is_running()) k += snprintf(o + k, n - k, "sshd runs; ");
	snprintf(p, sizeof(p), "%s/sleep-syncing", cs_run_dir());
	if (exists(p)) k += snprintf(o + k, n - k, "a sleep sync runs; ");
	snprintf(p, sizeof(p), "%s/app.pid", cs_run_dir());
	if (read_file(p, b, sizeof(b)) > 0 && atoi(b) > 0 && kill(atoi(b), 0) == 0) {
		snprintf(p, sizeof(p), "%s/front", cs_run_dir());
		if (read_file(p, b, sizeof(b)) > 0) {
			b[strcspn(b, " \n")] = 0;
			k += snprintf(o + k, n - k, "%s in front; ", b);
		}
	} else k += snprintf(o + k, n - k, "our app not up; ");
	int ok = powerd_active() && powerd_state(b, sizeof(b)) == 0;
	snprintf(o + k, n - k, "powerd %s", ok ? b : "?");
}
void radio_guard_look(const char *why) {
	static double bt1_since;
	int m = radio_mode(), w = -1, b = -1;
	if (btd_active() && btd_status(NULL, &b, NULL, NULL, 0, NULL) != 0) b = -1;
	if (netd_active() && netd_status(&w, NULL, 0, NULL, NULL, 0, NULL, 0) != 0) w = -1;
	char up[200];
	if (m && w == 1) {
		who_was_up(up, sizeof(up));
		logm("radio: Wi-Fi came on in %s (%s): off again; up then: %s", WORD[m], why, up);
		wifi_off(WORD[m]);
	}
	if (m == RADIO_NO_EMISSIONS && b > 0) {
		who_was_up(up, sizeof(up));
		logm("radio: Bluetooth came on in No emissions (%s): off again; up then: %s", why, up);
		if (btd_active()) btd_cmd("off", NULL, 0);
	}
	int im = idle_min();
	char f[32] = "", fp[256], ap[256];
	snprintf(fp, sizeof(fp), "%s/front", cs_run_dir());
	snprintf(ap, sizeof(ap), "%s/asleep", cs_run_dir());
	if (read_file(fp, f, sizeof(f)) > 0) f[strcspn(f, " \n")] = 0;
	int quiet = b == 1 && im > 0 && !exists(ap) && strcmp(f, "bluetooth") && !running("cyberslate-bitchat");
	static int calls_said;
	int calls = quiet && headset_calls_now();
	if (calls && !calls_said) logm("radio: Bluetooth on, nothing connected on A2DP, a headset is here for calls: left on");
	if (!calls && calls_said && b > 0) logm("radio: that headset is gone%s", quiet ? ": off in bt_idle_min if nothing connects" : "");
	calls_said = calls;
	if (calls) quiet = 0;
	if (!quiet) { bt1_since = 0; return; }
	if (!bt1_since) bt1_since = now_ms();
	double wait_ms = im * 60000.0;
	if (getenv("CYBERSLATE_BT_IDLE_S")) wait_ms = atof(getenv("CYBERSLATE_BT_IDLE_S")) * 1000;
	if (now_ms() - bt1_since < wait_ms) return;
	logm("radio: Bluetooth on with nothing connected for %d min: off (Settings \xe2\x80\xba Bluetooth, bt_idle_min)", im);
	if (btd_active()) btd_cmd("off", NULL, 0);
	bt1_since = 0;
}
int radio_look_main(int argc, char **argv) {
	int secs = argc > 2 ? atoi(argv[2]) : 1;
	for (int i = 0; i < secs; i++) {
		if (i) sleep(1);
		radio_guard_look("radio-look");
	}
	int b = -1;
	if (btd_active()) btd_status(NULL, &b, NULL, NULL, 0, NULL);
	printf("BTstate %d, a headset for calls %d, bt_idle_min %d\n", b, headset_calls_now(), idle_min());
	return 0;
}
