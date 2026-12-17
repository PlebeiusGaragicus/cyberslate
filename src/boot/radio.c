/*
 * radio.c — CyberSlate radio modes and idle Bluetooth auto-off:
 *   Boondocking   Wi-Fi stays off no matter what; Bluetooth works normally (for offline use with headphones).
 *   No emissions  both Wi-Fi and Bluetooth are held off unconditionally.
 * Both modes persist across sleeps and restarts until toggled off: stored in config/radio.conf
 * (`mode=boondocking|no-emissions`, `since=EPOCH`; absent or empty = normal), reloaded on mtime change by every
 * process and by shell scripts (sshd.sh and hostnet.sh refuse to start in either mode). Any unknown value fails closed
 * as No emissions.
 *
 * THE GATES. Every radio turn-on path checks radio_hold_hook first (wifi.c's wifi_mode_held/bt_mode_held: Wi-Fi tile,
 * header icon, app needs, Wi-Fi screens, SSH button, sleep-screen syncs, wake restore, Bluetooth switch, and Listen's
 * Connect).
 *
 * THE GUARD (radio_guard_start, child of the watcher): turns back off and logs (logs/radio.txt) any radio enabled by
 * Amazon's UI, a restart, or a missed path. Listens to cmd wirelessEnableChanged and btfd BTstateChanged, plus a
 * 1-minute safety poll.
 * Idle Bluetooth auto-off: disables Bluetooth after config/radio.conf `bt_idle_min` (default 15; 0 disables) while
 * awake, not on the Bluetooth screen, no Bitchat helper running, and nothing connected. "Nothing connected" requires
 * both btfd BTstate 1 AND no headset connected for calls on our stack: btfd tracks only the A2DP music link and drops
 * it after 20 min of silence, so checking BTstate alone would kill Bluetooth while a headset is still connected for
 * HFP calls, dictation, and the voice button.
 *
 * Entering a mode writes radio.conf first (so the guard sees it before radio events arrive), stops SSH, turns Wi-Fi
 * off (keeping Bluetooth in Boondocking; turning Bluetooth off too in No emissions, which stops audio since audio on
 * the Basic is Bluetooth-only). Leaving a mode turns nothing on; the next sync, need, or tap does.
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

static const char *const WORD[] = {NULL, "Boondocking", "No emissions"};
static const char *const ID[] = {"", "boondocking", "no-emissions"};
static long mt = -2;
static int mode;
static void conf(char *p, size_t n) { cfg_path(p, n, "radio.conf"); }
int radio_mode(void) {   /* (cyberslate.h) RADIO_NORMAL, RADIO_BOONDOCKING, RADIO_NO_EMISSIONS */
	char p[600], v[32] = "";
	struct stat st;
	if (!cs_home) return 0;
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
/* Switch radio mode from the control center's Boondocking tile or Settings › Power: enable M, or return to RADIO_NORMAL */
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
	if (m == RADIO_NO_EMISSIONS) {
		if (btd_active()) btd_cmd("off", NULL, 0);
		else run_bg("lipc-set-prop com.lab126.btfd BTenable 0:6 2>/dev/null");
	}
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
static const char *run_dir(void) { return env_or("CYBERSLATE_RUN_DIR", "/tmp/cyberslate"); }
static void who_was_up(char *o, size_t n) {   /* what of ours could have asked (the guard can't see who did) */
	char b[64] = "", p[256];
	int k = 0;
	o[0] = 0;
	if (read_file("/var/run/kssh.pid", b, sizeof(b)) > 0 && atoi(b) > 0 && kill(atoi(b), 0) == 0) k += snprintf(o + k, n - k, "sshd runs; ");
	snprintf(p, sizeof(p), "%s/sleep-syncing", run_dir());
	if (exists(p)) k += snprintf(o + k, n - k, "a sleep sync runs; ");
	snprintf(p, sizeof(p), "%s/app.pid", run_dir());
	if (read_file(p, b, sizeof(b)) > 0 && atoi(b) > 0 && kill(atoi(b), 0) == 0) {
		snprintf(p, sizeof(p), "%s/front", run_dir());
		if (read_file(p, b, sizeof(b)) > 0) {
			b[strcspn(b, " \n")] = 0;
			k += snprintf(o + k, n - k, "%s in front; ", b);
		}
	} else k += snprintf(o + k, n - k, "our app not up (Amazon's side); ");
	int ok = powerd_active() ? (powerd_state(b, sizeof(b)) == 0) : (lipc_get_str("com.lab126.powerd", "state", b, sizeof(b)) == 0);
	snprintf(o + k, n - k, "powerd %s", ok ? b : "?");
}
static void look(const char *why) {
	static double bt1_since;
	int m = radio_mode(), w = -1, b = -1;
	if (btd_active()) {
		if (btd_status(NULL, &b, NULL, NULL, 0, NULL) != 0) b = -1;
	} else {
		b = lipc_get_int("com.lab126.btfd", "BTstate", -1);
	}
	if (netd_active()) {
		if (netd_status(&w, NULL, 0, NULL, NULL, 0, NULL, 0) != 0) w = -1;
	} else {
		w = lipc_get_int("com.lab126.cmd", "wirelessEnable", -1);
	}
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
		else run_bg("lipc-set-prop com.lab126.btfd BTenable 0:6 2>/dev/null");
	}
	/* auto-disable Bluetooth after bt_idle_min with nothing connected */
	int im = idle_min();
	char f[32] = "", fp[256], ap[256];
	snprintf(fp, sizeof(fp), "%s/front", run_dir());
	snprintf(ap, sizeof(ap), "%s/asleep", run_dir());
	if (read_file(fp, f, sizeof(f)) > 0) f[strcspn(f, " \n")] = 0;
	int quiet = b == 1 && im > 0 && !exists(ap) && strcmp(f, "bluetooth") && !running("cyberslate-bitchat");
	static int calls_said;   /* (said once a stretch: the minute's look comes back here for as long as it lasts) */
	int calls = quiet && headset_calls_now();
	if (calls && !calls_said) logm("radio: Bluetooth on, nothing connected by btfd's count, a headset is here for calls: left on");
	if (!calls && calls_said && b > 0) logm("radio: that headset is gone%s", quiet ? ": off in bt_idle_min if nothing connects" : "");
	calls_said = calls;
	if (calls) quiet = 0;
	if (!quiet) { bt1_since = 0; return; }
	if (!bt1_since) bt1_since = now_ms();
	double wait_ms = im * 60000.0;
	if (getenv("CYBERSLATE_BT_IDLE_S")) wait_ms = atof(getenv("CYBERSLATE_BT_IDLE_S")) * 1000;   /* (the test's: seconds) */
	if (now_ms() - bt1_since < wait_ms) return;
	logm("radio: Bluetooth on with nothing connected for %d min: off (Settings › Power, bt_idle_min)", im);
	if (btd_active()) btd_cmd("off", NULL, 0);
	else run_bg("lipc-set-prop com.lab126.btfd BTenable 0:6 2>/dev/null");
	bt1_since = 0;
}
/* `rossini radio-look SECONDS` (cyberslate.h): the guard's look once a second for that long, into the log it is given
 * (CYBERSLATE_LOG) and what it sees on stdout. By hand over SSH (does the watcher's process see the headset?) and for
 * tools/bt-idle-test.py, which shortens the wait (CYBERSLATE_BT_IDLE_S). It acts as the guard would: by hand on the
 * Kindle keep SECONDS under bt_idle_min's minutes */
int radio_look_main(int argc, char **argv) {
	int secs = argc > 2 ? atoi(argv[2]) : 1;
	for (int i = 0; i < secs; i++) {
		if (i) sleep(1);
		look("radio-look");
	}
	int b = -1;
	if (btd_active()) btd_status(NULL, &b, NULL, NULL, 0, NULL);
	else b = lipc_get_int("com.lab126.btfd", "BTstate", -1);
	printf("BTstate %d, a headset for calls %d, bt_idle_min %d\n", b, headset_calls_now(), idle_min());
	return 0;
}
void radio_guard_start(void) {   /* (the watcher's start: a child that waits on the radios' events) */
	pid_t parent = getpid();
	if (fork() != 0) return;
	prctl(PR_SET_PDEATHSIG, SIGTERM);
	if (getppid() != parent) _exit(0);
	signal(SIGCHLD, SIG_DFL);
	char lp[600];
	snprintf(lp, sizeof(lp), "%s/logs/radio.txt", cs_home);
	setenv("CYBERSLATE_LOG", lp, 1);
	look("the guard's start");
	/* Watch cyberslate-netd and/or cyberslate-btd directly when active, falling back to lipc-wait-event only for legacy radios. */
	int nfd = netd_active() ? netd_subscribe_fd() : -1;
	int bfd = btd_active() ? btd_subscribe_fd() : -1;
	static const char *const W[2][2] = {{"com.lab126.cmd", "wirelessEnableChanged"}, {"com.lab126.btfd", "BTstateChanged"}};
	int p[2] = {-1, -1};
	pid_t me = getpid();
	if ((nfd < 0 || bfd < 0) && pipe(p) == 0) {
		for (int i = 0; i < 2; i++) {
			if ((i == 0 && nfd >= 0) || (i == 1 && bfd >= 0)) continue;
			if (fork() == 0) {
				prctl(PR_SET_PDEATHSIG, SIGTERM);
				if (getppid() != me) _exit(0);
				dup2(p[1], 1);
				close(p[0]), close(p[1]);
				execlp("lipc-wait-event", "lipc-wait-event", "-m", W[i][0], W[i][1], (char *)NULL);
				_exit(127);
			}
		}
	}
	if (p[1] >= 0) close(p[1]);
	char buf[512], nbuf[512], bbuf[512];
	size_t have = 0, nhave = 0, bhave = 0;
	for (;;) {   /* a change, or the minute's look */
		struct pollfd pf[3];
		int nf = 0, ip = -1, in = -1, ib = -1;
		if (p[0] >= 0) ip = nf, pf[nf++] = (struct pollfd){p[0], POLLIN, 0};
		if (nfd >= 0) in = nf, pf[nf++] = (struct pollfd){nfd, POLLIN, 0};
		if (bfd >= 0) ib = nf, pf[nf++] = (struct pollfd){bfd, POLLIN, 0};
		int r = nf > 0 ? poll(pf, (nfds_t)nf, 60000) : (sleep(60), 0);
		if (r <= 0) {
			if (nfd < 0 && netd_active()) nfd = netd_subscribe_fd();
			if (bfd < 0 && btd_active()) bfd = btd_subscribe_fd();
			look("the minute's look");
			continue;
		}
		if (ip >= 0 && pf[ip].revents) {
			ssize_t k = read(p[0], buf + have, sizeof(buf) - 1 - have);
			if (k <= 0) { close(p[0]), p[0] = -1; }
			else {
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
		if (in >= 0 && pf[in].revents) {
			ssize_t k = read(nfd, nbuf + nhave, sizeof(nbuf) - 1 - nhave);
			if (k <= 0) { close(nfd), nfd = -1; }
			else {
				nhave += (size_t)k, nbuf[nhave] = 0;
				char *nl;
				while ((nl = strchr(nbuf, '\n'))) {
					*nl = 0;
					if (!strncmp(nl > nbuf ? nbuf : "", "event radio ", 12)) look(nbuf);
					memmove(nbuf, nl + 1, strlen(nl + 1) + 1), nhave = strlen(nbuf);
				}
				if (nhave >= sizeof(nbuf) - 1) nhave = 0, nbuf[0] = 0;
			}
		}
		if (ib >= 0 && pf[ib].revents) {
			ssize_t k = read(bfd, bbuf + bhave, sizeof(bbuf) - 1 - bhave);
			if (k <= 0) { close(bfd), bfd = -1; }
			else {
				bhave += (size_t)k, bbuf[bhave] = 0;
				char *nl;
				while ((nl = strchr(bbuf, '\n'))) {
					*nl = 0;
					if (!strncmp(bbuf, "event state ", 12)) look(bbuf);
					memmove(bbuf, nl + 1, strlen(nl + 1) + 1), bhave = strlen(bbuf);
				}
				if (bhave >= sizeof(bbuf) - 1) bhave = 0, bbuf[0] = 0;
			}
		}
	}
}
