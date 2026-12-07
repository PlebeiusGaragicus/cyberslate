/*
 * radio.c — the radio modes, the CyberSlate's (2026-11-21, docs/plan-power.md step 3; tickets #70, #31, #55). The user:
 *   Boondocking: "I am Boondocking and will be away from Wi-Fi for one week but I want to use Bluetooth … when we are
 *     Boondocking … we just want to use the app off-line": Wi-Fi stays off no matter what. Bluetooth works.
 *   No emissions: "absolutely never turns on the radios. No electronic emissions": Wi-Fi and Bluetooth both held off.
 * Both hold until the user's own tap on the same switch, through sleeps and restarts: the mode is a file,
 * config/radio.conf (`mode=boondocking|no-emissions`, `since=EPOCH`; absent or empty: neither), read again when it
 * changes, by every process and by the shell (sshd.sh and hostnet.sh refuse to start in either). A value no one knows
 * counts as No emissions (closed, not open).
 *
 * THE GATES. Every place that turns a radio on asks radio_hold_hook first (wifi.c's wifi_mode_held/bt_mode_held: the
 * Wi-Fi tile, the header's icon, an app's need, Wi-Fi's screens, SSH's button, the sleep screen's syncs (no wake for
 * them at all: sleepscreen.c wakes), the wake's put-back, Bluetooth's switch and Listen's Connect). Bitchit leaves the
 * hook NULL: nothing held.
 *
 * THE GUARD (radio_guard_start, a child of the watcher, up from boot when Start up is Apps, else from the first app):
 * anything that turns a radio on anyway (Amazon's side, a restart, a path we missed) is turned off again at once and
 * logged with what was up then (logs/radio.txt). It waits on cmd's wirelessEnableChanged and btfd's BTstateChanged,
 * and looks once a minute whatever comes (the safety net; a restart: at its start).
 * Bluetooth off by itself (#55, the user: "turn Bluetooth off if not connected to a device in 15 minutes"): on with
 * nothing connected for config/radio.conf `bt_idle_min` (15; 0: never), awake, the Bluetooth screen not in front, no
 * Bitchat helper: off, logged. On again by its tile, its screen, Listen's Connect.
 * "Nothing connected" is btfd's BTstate 1 AND no headset our own stack has for calls (2026-12-03,
 * docs/proposal-headset-start.md task 1): btfd counts the music's link alone and ends that one itself after 20 min
 * with nothing playing, so 35 min after the last sound Bluetooth went off under a headset that was still connected
 * for calls, and its voice button and dictation did nothing until Bluetooth was turned on by hand (seven times in
 * three days). The user took what it costs: Bluetooth stays on for as long as that headset is on and near.
 *
 * Starting a mode: the file first (the guard reads it before the radio's events come), SSH stopped, Wi-Fi off (keeping
 * Bluetooth in Boondocking; not in No emissions), Bluetooth off (No emissions: the sound stops with it, the Basic's
 * audio is Bluetooth only). Ending one turns nothing on; the next sync, need or tap does.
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
#include "rossini.h"
#include "plat.h"

static const char *const WORD[] = {NULL, "Boondocking", "No emissions"};
static const char *const ID[] = {"", "boondocking", "no-emissions"};
static long mt = -2;
static int mode;
static void conf(char *p, size_t n) { cfg_path(p, n, "radio.conf"); }
int radio_mode(void) {   /* (rossini.h) RADIO_NORMAL, RADIO_BOONDOCKING, RADIO_NO_EMISSIONS */
	char p[600], v[32] = "";
	struct stat st;
	if (!kapps_home) return 0;
	conf(p, sizeof(p));
	long m = stat(p, &st) == 0 ? (long)st.st_mtime : -1;
	if (m == mt) return mode;
	mt = m;
	cfg_get(p, "mode", v, sizeof(v));
	mode = !v[0] ? RADIO_NORMAL : !strcmp(v, ID[1]) ? RADIO_BOONDOCKING : RADIO_NO_EMISSIONS;   /* (unknown: closed) */
	return mode;
}
const char *radio_mode_word(int m) { return m > 0 && m < 3 ? WORD[m] : NULL; }
static const char *hold(int which) {   /* (radio_hold_hook) */
	int m = radio_mode();
	if (!m || (which == RADIO_BT && m != RADIO_NO_EMISSIONS)) return NULL;
	return WORD[m];
}
long radio_mode_since(void) {
	char p[600];
	conf(p, sizeof(p));
	return cfg_int(p, "since", 0);
}
/* the user's tap (the control center's Boondocking, Utilities › Power's two switches): M on, or off (RADIO_NORMAL) */
void radio_mode_set(int m, const char *who) {
	char p[600], t[24];
	int was = radio_mode();
	if (m == was) return;
	conf(p, sizeof(p));
	cfg_set(p, "mode", ID[m]);
	snprintf(t, sizeof(t), "%ld", (long)time(NULL));
	cfg_set(p, "since", m ? t : "");
	mt = -2;
	if (!m) {
		logm("radio: %s off (%s): nothing turned on; the next need, sync or tap does", WORD[was], who);
		return;
	}
	logm("radio: %s on (%s): %s", WORD[m], who, m == RADIO_BOONDOCKING ? "Wi-Fi off and held off; Bluetooth as it was"
									   : "Wi-Fi and Bluetooth off and held off");
	run_bg("[ -f /var/run/kssh.pid ] && sh /mnt/us/sshd/sshd.sh stop >/dev/null 2>&1");
	wifi_off(WORD[m]);   /* (Boondocking: Bluetooth back if it was on; No emissions: down with it) */
	if (m == RADIO_NO_EMISSIONS) run_bg("lipc-set-prop com.lab126.btfd BTenable 0:6 2>/dev/null");
}
void radio_init(void) { radio_hold_hook = hold; }   /* (prog_init, every process) */

/* ---- the guard ----------------------------------------------------------------------------------------------------- */
static int idle_min(void) {
	char p[600];
	conf(p, sizeof(p));
	long m = cfg_int(p, "bt_idle_min", 15);
	return m < 0 ? 15 : (int)m;
}
static int running(const char *comm) {   /* a process called COMM (its /proc/PID/stat's "(COMM)") */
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
static void who_was_up(char *o, size_t n) {   /* what of ours could have asked (the guard can't see who did) */
	char b[64] = "";
	int k = 0;
	o[0] = 0;
	if (read_file("/var/run/kssh.pid", b, sizeof(b)) > 0 && atoi(b) > 0 && kill(atoi(b), 0) == 0) k += snprintf(o + k, n - k, "sshd runs; ");
	if (exists("/tmp/rossini-sleep-syncing")) k += snprintf(o + k, n - k, "a sleep sync runs; ");
	if (read_file("/tmp/rossini-app.pid", b, sizeof(b)) > 0 && atoi(b) > 0 && kill(atoi(b), 0) == 0 &&
	    read_file("/tmp/rossini-front", b, sizeof(b)) > 0) {
		b[strcspn(b, " \n")] = 0;
		k += snprintf(o + k, n - k, "%s in front; ", b);
	} else k += snprintf(o + k, n - k, "our app not up (Amazon's side); ");
	snprintf(o + k, n - k, "powerd %s", lipc_get_str("com.lab126.powerd", "state", b, sizeof(b)) == 0 ? b : "?");
}
static void look(const char *why) {
	static double bt1_since;
	int m = radio_mode(), w = lipc_get_int("com.lab126.cmd", "wirelessEnable", -1), b = lipc_get_int("com.lab126.btfd", "BTstate", -1);
	char up[200];
	if (m && w == 1) {
		who_was_up(up, sizeof(up));
		logm("radio: Wi-Fi came on in %s (%s): off again; up then: %s", WORD[m], why, up);
		wifi_off(WORD[m]);
	}
	if (m == RADIO_NO_EMISSIONS && b > 0) {
		who_was_up(up, sizeof(up));
		logm("radio: Bluetooth came on in No emissions (%s): off again; up then: %s", why, up);
		run_bg("lipc-set-prop com.lab126.btfd BTenable 0:6 2>/dev/null");
	}
	/* #55: on with nothing connected, too long */
	int im = idle_min();
	char f[32] = "";
	if (read_file("/tmp/rossini-front", f, sizeof(f)) > 0) f[strcspn(f, " \n")] = 0;
	int quiet = b == 1 && im > 0 && !exists("/tmp/rossini-asleep") && strcmp(f, "bluetooth") && !running("rossini-bitchat");
	static int calls_said;   /* (said once a stretch: the minute's look comes back here for as long as it lasts) */
	int calls = quiet && headset_calls_now();
	if (calls && !calls_said) logm("radio: Bluetooth on, nothing connected by btfd's count, a headset is here for calls: left on");
	if (!calls && calls_said && b > 0) logm("radio: that headset is gone%s", quiet ? ": off in bt_idle_min if nothing connects" : "");
	calls_said = calls;
	if (calls) quiet = 0;
	if (!quiet) { bt1_since = 0; return; }
	if (!bt1_since) bt1_since = now_ms();
	double wait_ms = im * 60000.0;
	if (getenv("ROSSINI_BT_IDLE_S")) wait_ms = atof(getenv("ROSSINI_BT_IDLE_S")) * 1000;   /* (the test's: seconds) */
	if (now_ms() - bt1_since < wait_ms) return;
	logm("radio: Bluetooth on with nothing connected for %d min: off (Settings › Power, bt_idle_min)", im);
	run_bg("lipc-set-prop com.lab126.btfd BTenable 0:6 2>/dev/null");
	bt1_since = 0;
}
/* `rossini radio-look SECONDS` (rossini.h): the guard's look once a second for that long, into the log it is given
 * (KAPPS_LOG) and what it sees on stdout. By hand over SSH (does the watcher's process see the headset?) and for
 * tools/bt-idle-test.py, which shortens the wait (ROSSINI_BT_IDLE_S). It acts as the guard would: by hand on the
 * Kindle keep SECONDS under bt_idle_min's minutes */
int radio_look_main(int argc, char **argv) {
	int secs = argc > 2 ? atoi(argv[2]) : 1;
	for (int i = 0; i < secs; i++) {
		if (i) sleep(1);
		look("radio-look");
	}
	printf("BTstate %d, a headset for calls %d, bt_idle_min %d\n", lipc_get_int("com.lab126.btfd", "BTstate", -1), headset_calls_now(), idle_min());
	return 0;
}
void radio_guard_start(void) {   /* (the watcher's start: a child that waits on the radios' events) */
	pid_t parent = getpid();
	if (fork() != 0) return;
	prctl(PR_SET_PDEATHSIG, SIGTERM);
	if (getppid() != parent) _exit(0);
	signal(SIGCHLD, SIG_DFL);
	char lp[600];
	snprintf(lp, sizeof(lp), "%s/logs/radio.txt", kapps_home);
	setenv("KAPPS_LOG", lp, 1);
	look("the guard's start");
	/* two lipc-wait-event (one publisher each), blocked till a change, into one pipe (as shell.c's radio_main) */
	static const char *const W[2][2] = {{"com.lab126.cmd", "wirelessEnableChanged"}, {"com.lab126.btfd", "BTstateChanged"}};
	int p[2] = {-1, -1};
	pid_t me = getpid();
	if (pipe(p) == 0)
		for (int i = 0; i < 2; i++)
			if (fork() == 0) {
				prctl(PR_SET_PDEATHSIG, SIGTERM);
				if (getppid() != me) _exit(0);
				dup2(p[1], 1);
				close(p[0]), close(p[1]);
				execlp("lipc-wait-event", "lipc-wait-event", "-m", W[i][0], W[i][1], (char *)NULL);
				_exit(127);
			}
	if (p[1] >= 0) close(p[1]);
	char buf[512];
	size_t have = 0;
	for (;;) {   /* a change, or the minute's look */
		struct pollfd pf = {p[0], POLLIN, 0};
		int r = p[0] >= 0 ? poll(&pf, 1, 60000) : (sleep(60), 0);
		if (r <= 0) { look("the minute's look"); continue; }
		ssize_t k = read(p[0], buf + have, sizeof(buf) - 1 - have);
		if (k <= 0) { close(p[0]), p[0] = -1; continue; }   /* (the waiters are gone: the minute's look alone) */
		have += (size_t)k, buf[have] = 0;
		char *nl;
		while ((nl = strchr(buf, '\n'))) {
			*nl = 0;
			look(buf);
			memmove(buf, nl + 1, strlen(nl + 1) + 1), have = strlen(buf);
		}
		if (have >= sizeof(buf) - 1) have = 0, buf[0] = 0;
	}
}
