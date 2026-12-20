/*
 * awake.c — idle sleep owner and awake-hold logger.
 *
 * Decides when the Kindle sleeps automatically: once untouched for config/power.conf `sleep_min` (2|5|10|30, default
 * 10; re-read on change), with nothing playing and no active hold. The idle timer counts from the last input (touch,
 * key, power button, wake) or when audio last stopped, whichever is later, across all screens and both Button modes
 * (powermenu.c holds the power button in both modes so powerd's own idle timer never runs while our app is up).
 *   Sound playing: never a real sleep (Auto Sleep enters the player's pseudo-sleep screen instead).
 *   Job: holds awake for at most JOB_CAP_MS untouched.
 *   SSH: holds awake while sshd runs (it stops itself after 2 h, or 10 min idle if started by a wake). Under Stay on,
 *     it holds awake only while a login is live or was within LOGIN_RECENT_S, and Stay on turns itself off after
 *     STAY_OFF_S without a login (here and in sshd.sh's watchdog).
 *   Lock: keeps its own 10 s timeout (lockscreen.c).
 *   Every sleep request goes through awake_sleep (WHO: WHY: the Kindle sleeps), which closes menus and player sleep
 *   screens, releases the power button, and presses it once. Automatic requests are suppressed for ASK_AGAIN_MS after
 *   any request so two timers firing close together cannot press twice and wake the device back up.
 *   Nothing here wakes the Kindle or switches a radio.
 *
 * HOLDS: what keeps the Kindle awake, or a radio on, besides touch input. Each has a name and the first five have a
 * single-letter code:
 *   P playing      sound is playing: the player (Podcasts, Audiobooks), Read Along's Listen, Pink Noise, read aloud,
 *                  calls, or Python app audio/recording
 *   J job          keep_awake asked by something other than a touch in the last JOB_MS, while nothing plays (a
 *                  download, an upload, an answer streaming, an app that stays up while open), or Podcasts fetching
 *   S SSH          sshd runs (/var/run/kssh.pid is alive and counts as a hold)
 *   D Stay on      /mnt/us/sshd/stay-on is present (prevents sshd from stopping by itself)
 *   L lock         the lock screen is up (its own 10 s; armed from the sleep to the unlock)
 *     Bluetooth    the radio is on (connected or not)
 *     charger      on the charger (the gauge's status: Charging, Full, Not charging)
 *
 * WHAT IT WRITES
 *   logs/apps.txt (logm: the log of whatever of ours is in front):
 *     hold: NAME on (WHY)                    when one starts; "; already as the app starts" for those found on
 *     hold: NAME off (WHY, after DURATION)   when it ends; DURATION "45 s", "12 min", "3 h 05 min" (wall clock: a
 *                                            sleep in between counts); "at least …" when we didn't see it start
 *     awake: N min untouched, nothing playing: held by NAME[, NAME…]     every WATCH_S (10 min) untouched, awake and
 *     awake: N min untouched, nothing playing: sleeps in M min           nothing playing (N: since the last touch, or
 *       since the sound stopped if that was later). NAME: job, SSH, lock (Stay on acts through SSH); "nothing known
 *       (M min past the limit)" when the idle sleep is due (awake_idle_left) and didn't happen. The line is
 *       WATCH_LATE_S late on purpose so a sleep due on the same second fires first.
 *     wake: by WHAT (RAW)                    at each wake. WHAT: the power button, the cover opened, "the RTC,
 *       hibernate_s2h's alarm" (powerd's own: to hibernation after an hour; phd, dem_heartbeat … Amazon's), "the RTC,
 *       an alarm with no name" (powerd's "unknown.": one set by its rtcWakeup property, as our sleep screen's sync
 *       does: logs/sleep.txt says "our alarm" or not at the same second), the charger plugged in …; RAW: what powerd
 *       said. Two sources: outOfScreenSaver's number (shell.c
 *       passes it as `wakesrc N` before `power 0`; seen on the Basic: 1 the power button, 6 the cover) and, out of a
 *       suspend (`resumed N`: powerd's wakeupFromSuspend, N s suspended), powerd's own line in the syslog,
 *       "def:sm:wakeup:from=STATE,reason = [CLIENT.]POWERD_WAKEUP_REASON_…" (there is no lipc property for it; the
 *       tail of /var/log/messages is read WAKE_LOOK_MS after the wake: one file read, no process). A wake that leaves
 *       the sleep screen up (an alarm: powerd's hibernate_s2h after an hour, Amazon's dem_heartbeat, our sleep
 *       screen's sync) gets its line too, "…; still asleep".
 *   /tmp/cyberslate/awake, for battlog.c's child in the watcher (another process): "PID TOUCH_EPOCH HOLD BT", one line,
 *     rewritten (whole, atomically; RAM) when HOLD or BT change and at most every PUB_MS when the last touch did: so
 *     nothing while it lies untouched. TOUCH_EPOCH is the last input our app saw (a touch, a key, the power button, a
 *     wake's `power 0`) as wall-clock seconds; time suspended since doesn't count (the loop's clock stands still).
 *   logs/battery.tsv's four columns after ASLEEP (awake_cols, asked by battlog.c each minute, in the watcher):
 *     BT     0 off, 1 on with nothing connected, 2 connected; -1 not known (our app isn't up, or hasn't heard yet)
 *     LIGHT  the front light's level 0-24: what our app last set or read (/tmp/cyberslate/light, light.c's), but 0 when
 *            the light's own sysfs number (/sys/class/backlight/…/brightness, raw 0-2047) is 0, and a level worked out
 *            from that number when it is lit and our app says off or nothing (an estimate: 7 is level 1, 2047 level
 *            24, even steps of the logarithm between); -1 neither known
 *     IDLE_s whole seconds since TOUCH_EPOCH; -1 our app isn't up
 *     HOLD   the letters above that are on, in that order, no separator; "-" none. Our app not up: S and D only
 *            (their files are looked at here)
 * Tests (tools/awake-test.py): CYBERSLATE_AWAKE_WATCH_S (the watch's seconds), CYBERSLATE_SYSLOG (the syslog's file),
 * CYBERSLATE_SSH_PID (sshd's pid file, power_tick's look too), CYBERSLATE_STAY_FILE (cyberslate.c: Stay on's file),
 * CYBERSLATE_BACKLIGHT (the light's sysfs file), CYBERSLATE_LIGHT_FILE (light.c's level), CYBERSLATE_AWAKE_FILE (the file
 * above), CYBERSLATE_BATT (sys.c: the gauge's folder); `rossini battlog-line [SINCE]` prints battery.tsv's names and line.
 */
#include <dirent.h>
#include <math.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include "abook.h"
#include "apps.h"
#include "cfg.h"
#include "player_ui.h"
#include "call.h"
#include "cyberslate.h"
#include "shell.h"
#include "speak.h"

#define PUB env_or("CYBERSLATE_AWAKE_FILE", run_path("awake"))
#define PUB_MS 5000.0
#define LIGHT_LAST env_or("CYBERSLATE_LIGHT_FILE", run_path("light"))   /* (light.c's: "LEVEL MAX"; the variable: tests) */
#define JOB_MS 30000.0        /* a job: keep_awake asked this recently */
static double job_at = -1e9;   /* a job was last seen asking (keep_awake, Podcasts fetching) */
static double job_since_ms;     /* … since (0: no job now) */
static char job_why[80];
static double job_cap_ms(void) {   /* a job holds this long untouched at most (CYBERSLATE_JOB_CAP_S: tests) */
	static double v = -1;
	if (v < 0) v = atoi(env_or("CYBERSLATE_JOB_CAP_S", "1800")) * 1000.0, v = v > 0 ? v : 1800000.0;
	return v;
}
#define WATCH_LATE_S 3        /* the watch line this long after its minute: a sleep due then comes first */
#define WAKE_LOOK_MS 1200.0   /* the syslog read this long after `power 0`: powerd's reason is in it by then */
#define STILL_MS 4000.0       /* out of a suspend and no `power 0` in this long: the sleep screen stayed up */
#define SYSLOG_TAIL (384L * 1024)
#define ASK_AGAIN_MS 15000.0          /* an automatic ask not this soon after any ask (a press after the sleep took is a wake) */
#define LOGIN_RECENT_S (30 * 60)      /* Stay on holds while a login was this recent */
#define STAY_OFF_S (24 * 3600L)       /* Stay on off by itself after this long with no login */

enum { H_PLAY, H_JOB, H_SSH, H_STAY, H_LOCK, H_BT, H_CHARGER, H_N };
#define NLETTERS 5   /* the first five keep the Kindle awake: HOLD's letters, in this order (power-report also accepts K in older logs) */
static const char LETTERS[] = "PJSDL";
static const char *const NAMES[H_N] = {"playing", "job", "SSH", "Stay on", "lock", "Bluetooth", "charger"};
typedef struct { int on, early; time_t since; } Hold;
static Hold hd[H_N];
static int looked;   /* the first look is over: from here a hold found on has started, not "was already" */
void (*awake_charger_hook)(int plugged);   /* (cyberslate.h) the charger came or went (seen awake; not as the app starts) */

/* ---- the one setting (cyberslate.h): config/power.conf, read again when its time changes ------------------------------- */
static const int SLEEP_MINS[] = {2, 5, 10, 30};
static long conf_mt = -2;
static int conf_sleep_min = 10, conf_listen_doze = 1;
static void conf_file(char *p, size_t n) { cfg_path(p, n, "power.conf"); }
static void conf_read(void) {
	char p[600];
	struct stat st;
	conf_file(p, sizeof(p));
	long mt = stat(p, &st) == 0 ? (long)st.st_mtime : -1;
	if (mt == conf_mt) return;
	conf_mt = mt;
	long m = cfg_int(p, "sleep_min", 10);
	conf_sleep_min = 10;
	conf_listen_doze = cfg_int(p, "listen_doze", 1) != 0;
	for (size_t i = 0; i < sizeof(SLEEP_MINS) / sizeof(*SLEEP_MINS); i++)
		if (m == SLEEP_MINS[i]) conf_sleep_min = (int)m;
}
int awake_sleep_min(void) { conf_read(); return conf_sleep_min; }
void awake_set_sleep_min(int m) {
	char p[600];
	conf_file(p, sizeof(p));
	cfg_seti(p, "sleep_min", m);
	conf_mt = -2;
	logm("power: sleep after %d min untouched", awake_sleep_min());
}
int awake_listen_doze(void) { conf_read(); return conf_listen_doze; }   /* (apps.h) Auto Sleep: the players' toggle */
void awake_set_listen_doze(int on) {
	char p[600];
	conf_file(p, sizeof(p));
	cfg_seti(p, "listen_doze", on != 0);
	conf_mt = -2;
	logm("power: while listening, the sleep screen by itself %s", awake_listen_doze() ? "on" : "off");
}
int awake_limit_s(void) {   /* the one setting in seconds (CYBERSLATE_IDLE_SLEEP_S: tests) */
	static int env = -1;
	if (env < 0) env = atoi(env_or("CYBERSLATE_IDLE_SLEEP_S", "0"));
	return env > 0 ? env : awake_sleep_min() * 60;
}

const char *awake_ssh_pidfile(void) { return env_or("CYBERSLATE_SSH_PID", "/var/run/kssh.pid"); }   /* (cyberslate.h) */
static int pid_file_alive(const char *path) {
	char b[32];
	if (read_file(path, b, sizeof(b)) <= 0) return 0;
	int pid = atoi(b);
	return pid > 0 && kill(pid, 0) == 0;
}
int ssh_is_running(void) { return pid_file_alive(awake_ssh_pidfile()); }   /* (apps.h) */
const char *ssh_ctl_script(void) { return ssh_script ? ssh_script : "/mnt/us/sshd/sshd.sh"; }   /* (apps.h) */
static void dur(char *o, size_t n, long s) {
	if (s < 0) s = 0;
	if (s < 90) snprintf(o, n, "%ld s", s);
	else if (s < 3600) snprintf(o, n, "%ld min", (s + 30) / 60);
	else snprintf(o, n, "%ld h %02ld min", s / 3600, s % 3600 / 60);
}
/* hold H is ON now (WHY: what started it, or what ended it); SINCE: when it started if that is known (a file's time), 0 now */
static void hold(int h, int on, const char *why, time_t since) {
	if (hd[h].on == on) return;
	time_t now = time(NULL);
	hd[h].on = on;
	if (on) {
		hd[h].since = since > 0 ? since : now, hd[h].early = !looked && since <= 0;
		logm("hold: %s on (%s%s)", NAMES[h], why, looked ? "" : "; already as the app starts");
		return;
	}
	char d[40];
	dur(d, sizeof(d), (long)(now - hd[h].since));
	logm("hold: %s off (%s, after %s%s)", NAMES[h], why, hd[h].early ? "at least " : "", d);
}

/* ---- what is looked at -------------------------------------------------------------------------------------------- */
static const char *sounding(void) {   /* what plays; NULL: nothing */
	if (ab_state() == 1) return "the player";
	if (reader_listen_state() == 1) return "Read Along's Listen";
	if (pinknoise_playing()) return "Pink Noise";
	if (pyapp_sound_busy() & 1) return "a voice memo";
	if (pyapp_sound_busy() & 2) return "an app's player";   /* (app.play: Music, a memo played back) */
	if (call_busy()) return "a call";
	if (speak_busy()) return "read aloud";
	return NULL;
}
static int ssh_on, ssh_alive, ssh_counts, stay_on, plugged, batt_pct;   /* the files' answers, every FILES_EVERY ticks */
static time_t ssh_since, stay_since, login_at;
static int stay_expired;   /* Stay on went by itself: the SSH still running holds nothing (it is being stopped) */
static char plug_word[16], ssh_why[120];
/* sshd.sh's record of the last login (an epoch in sshd/last-login, beside stay-on: on the storage, so the 24 h outlive
 * a restart): its watchdog writes it every 30 s while a connection is live or one ended since (the listener's reaped
 * children's CPU moved). 0: none known */
static time_t last_login(void) {
	char p[300], b[32];
	if (!ssh_stay_file) return 0;
	snprintf(p, sizeof(p), "%s", ssh_stay_file);
	char *sl = strrchr(p, '/');
	snprintf(sl ? sl + 1 : p, sizeof(p) - (size_t)(sl ? sl + 1 - p : 0), "last-login");
	if (read_file(p, b, sizeof(b)) > 0) return (time_t)atol(b);
	/* no login record yet: start the expiry clock now rather than from Stay on's mtime, so an existing Stay on
	 * file without a last-login record isn't expired immediately */
	if (!ssh_stay_on()) return 0;
	snprintf(b, sizeof(b), "%ld\n", (long)time(NULL));
	write_file(p, b);
	return time(NULL);
}
#define FILES_EVERY 5
static void look_files(void) {
	char b[64] = "", p[240];
	struct stat st;
	const char *pf = awake_ssh_pidfile();
	ssh_on = exists(pf);
	ssh_alive = ssh_on && pid_file_alive(pf);   /* a stale pid file left by a dead sshd holds nothing */
	ssh_since = ssh_on && stat(pf, &st) == 0 ? st.st_mtime : 0;
	stay_on = ssh_stay_on();
	stay_since = stay_on && ssh_stay_file && stat(ssh_stay_file, &st) == 0 ? st.st_mtime : 0;
	login_at = last_login();
	time_t now = time(NULL), seen = login_at > stay_since ? login_at : stay_since;
	if (stay_on && now - seen > STAY_OFF_S && unlink(ssh_stay_file) == 0) {   /* (24 h with no login: off by itself, and SSH
		with it: nobody has used it for a day; sshd.sh's watchdog does the same when our app isn't up) */
		logm("ssh: Stay on switched off by itself: no SSH login for %ld h; SSH stopped", (long)((now - seen) / 3600));
		stay_on = 0, stay_since = 0, stay_expired = 1;
		char scmd[600];
		const char *sc = ssh_ctl_script();
		snprintf(scmd, sizeof(scmd), "[ -f '%s' ] && sh '%s' stop >/dev/null 2>&1", sc, sc);
		run_bg(env_or("CYBERSLATE_SSH_STOP_CMD", scmd));
	}
	if (!ssh_alive) stay_expired = 0;
	long ago = login_at > 0 ? (long)(now - login_at) : -1;
	ssh_counts = ssh_alive && !stay_expired && (!stay_on || (ago >= 0 && ago < LOGIN_RECENT_S));
	if (ssh_on) {
		int idle = read_file("/var/run/kssh.idle", b, sizeof(b)) > 0 ? atoi(b) : 0;
		if (!ssh_alive) snprintf(ssh_why, sizeof(ssh_why), "its pid file is there, no sshd runs: left behind");
		else if (stay_on && ssh_counts) snprintf(ssh_why, sizeof(ssh_why), "Stay on: a login %ld min ago (holds %ld min more)", ago / 60,
							 (LOGIN_RECENT_S - ago + 59) / 60);
		else if (stay_on) snprintf(ssh_why, sizeof(ssh_why), "Stay on, but no login in %d min: it runs on, holding nothing", LOGIN_RECENT_S / 60);
		else if (idle > 0) snprintf(ssh_why, sizeof(ssh_why), "it stops after %d min with no login, and after 2 h", idle / 60);
		else snprintf(ssh_why, sizeof(ssh_why), "it stops by itself after 2 h");
	}
	snprintf(p, sizeof(p), "%s/status", batt_dir());
	if (read_file(p, b, sizeof(b)) <= 0) b[0] = 0;
	plugged = !strncmp(b, "Charging", 8) || !strncmp(b, "Full", 4) || !strncmp(b, "Not charging", 12);
	b[strcspn(b, "\r\n")] = 0;
	if (plugged) snprintf(plug_word, sizeof(plug_word), "%s", b);
	int was = plugged != hd[H_CHARGER].on;
	if (was) batt_pct = (int)batt_read("capacity");   /* (only when it changes: for the line) */
}
static int bt_now(void) {   /* 0 off, 1 on with nothing connected, 2 connected; -1 not known yet */
	int s = bt_state();
	/* only Bluetooth screens poll btfd, and btfd events fire only on change, so starting in another app would
	 * leave BT unknown (-1); poll at most once a minute while unknown and awake, then let events keep it current */
	if (s < 0 && cyberslate_awake()) bt_tick(60000);
	return s < 0 ? -1 : s == 2 ? 2 : s == 1 || s == 4 ? 1 : 0;   /* (3 turning on: still off; 4 turning off: still on) */
}

/* ---- for battlog's child: the app's state in a file, and the four columns ------------------------------------------ */
static void publish(void) {
	static char said[32];
	static long said_touch;
	static double said_at = -1e9;
	char holds[NLETTERS + 2], now_s[32], b[96];
	int k = 0;
	for (int i = 0; i < NLETTERS; i++)
		if (hd[i].on) holds[k++] = LETTERS[i];
	if (!k) holds[k++] = '-';
	holds[k] = 0;
	long touch = (long)time(NULL) - (long)((now_ms() - ui_last_input()) / 1000);
	snprintf(now_s, sizeof(now_s), "%s %d", holds, bt_now());
	if (!strcmp(now_s, said) && (labs(touch - said_touch) < 2 || now_ms() - said_at < PUB_MS)) return;
	snprintf(b, sizeof(b), "%d %ld %s\n", (int)getpid(), touch, now_s);
	if (write_file(PUB, b) != 0) return;
	snprintf(said, sizeof(said), "%s", now_s), said_touch = touch, said_at = now_ms();
}
static int backlight_raw(void) {   /* the front light's own number (the Basic: sgm3756, 0-2047); -1: none to read */
	static char path[300];
	static int tried;
	char b[32];
	if (!tried) {
		tried = 1;
		const char *e = getenv("CYBERSLATE_BACKLIGHT");
		DIR *d = e ? NULL : opendir("/sys/class/backlight");
		struct dirent *de;
		if (e) snprintf(path, sizeof(path), "%s", e);
		while (d && !path[0] && (de = readdir(d)))
			if (de->d_name[0] != '.') snprintf(path, sizeof(path), "/sys/class/backlight/%s/brightness", de->d_name);
		if (d) closedir(d);
	}
	return path[0] && read_file(path, b, sizeof(b)) > 0 ? atoi(b) : -1;
}
static void awake_cols(char *o, size_t n) {   /* (battlog_more: in the watcher's child, once a minute; files only) */
	char b[96], holds[16] = "-";
	int pid = 0, bt = -1, lv = -1, mx = 24;
	long touch = 0, idle = -1;
	if (read_file(PUB, b, sizeof(b)) > 0 && sscanf(b, "%d %ld %15s %d", &pid, &touch, holds, &bt) == 4 && pid > 0 && kill(pid, 0) == 0) {
		idle = (long)time(NULL) - touch;
		if (idle < 0) idle = 0;
	} else {   /* (our app isn't up: what the files say, the rest not known) */
		int k = 0;
		bt = -1;
		if (exists(awake_ssh_pidfile())) holds[k++] = 'S';
		if (ssh_stay_on()) holds[k++] = 'D';
		if (!k) holds[k++] = '-';
		holds[k] = 0;
	}
	int raw = backlight_raw();
	if (read_file(LIGHT_LAST, b, sizeof(b)) > 0 && sscanf(b, "%d %d", &lv, &mx) < 1) lv = -1;
	if (lv > 0 && mx > 0 && mx != 24) lv = (lv * 24 + mx / 2) / mx, lv = lv < 1 ? 1 : lv;   /* (another Kindle's scale: as 0-24) */
	if (raw == 0) lv = 0;   /* (out, whatever was last set: powerd's own fade at the sleep) */
	else if (raw > 0 && lv <= 0) {   /* (lit, and not by us: the level by the number, an estimate) */
		lv = 1 + (int)lround(23 * log(raw / 7.0) / log(2047 / 7.0));
		lv = lv < 1 ? 1 : lv > 24 ? 24 : lv;
	}
	snprintf(o, n, " %d %d %ld %s", bt, lv, idle, holds);
}

/* ---- what woke it --------------------------------------------------------------------------------------------------- */
static time_t slept_wall;   /* `power 1`'s time (0: none yet) */
static int res_pending, res_secs, out_pending, out_src;   /* `resumed N` came; `power 0` came, and its `wakesrc` */
static double res_at, out_at;
static time_t res_wall;
static char said_stamp[24];   /* the syslog stamp of powerd's reason line last said: not said for a second wake */
/* powerd's last "def:sm:wakeup:from=STATE,reason = REASON" not older than SINCE in the syslog's tail; 1: found */
static int syslog_reason(time_t since, char *state, size_t sn, char *reason, size_t rn, char *stamp, size_t tn) {
	FILE *f = fopen(env_or("CYBERSLATE_SYSLOG", "/var/log/messages"), "r");
	if (!f) return 0;
	fseek(f, 0, SEEK_END);
	long size = ftell(f), from = size > SYSLOG_TAIL ? size - SYSLOG_TAIL : 0;
	char *buf = size > 0 ? malloc((size_t)(size - from) + 1) : NULL, want[24];
	if (!buf) { fclose(f); return 0; }
	fseek(f, from, SEEK_SET);
	size_t got = fread(buf, 1, (size_t)(size - from), f);
	fclose(f);
	buf[got] = 0;
	struct tm tm;
	localtime_r(&since, &tm);
	strftime(want, sizeof(want), "%y%m%d:%H%M%S", &tm);   /* syslog timestamps: local time, YYMMDD:HHMMSS.mmm */
	int found = 0;
	static const char KEY[] = "def:sm:wakeup:from=";
	for (char *p = buf; (p = strstr(p, KEY)); p += sizeof(KEY) - 1) {
		char *ls = p, st[24], rs[80];
		while (ls > buf && ls[-1] != '\n') ls--;
		if (strncmp(ls, want, 13) < 0) continue;
		if (sscanf(p + sizeof(KEY) - 1, "%23[^,],reason = %79[A-Za-z0-9_.-]", st, rs) != 2) continue;
		snprintf(state, sn, "%s", st), snprintf(reason, rn, "%s", rs);
		snprintf(stamp, tn, "%.17s", ls);
		found = 1;
	}
	free(buf);
	return found;
}
static void wake_say(int out) {   /* OUT: the sleep screen went (`power 0`); 0: out of a suspend, still asleep */
	char state[24] = "", reason[80] = "", stamp[24] = "", what[120] = "", raw[260];
	time_t since = res_pending ? res_wall - 10 : slept_wall;
	int found = since > 0 && syslog_reason(since, state, sizeof(state), reason, sizeof(reason), stamp, sizeof(stamp)) &&
		    strcmp(stamp, said_stamp);
	if (found) snprintf(said_stamp, sizeof(said_stamp), "%s", stamp);
	else reason[0] = 0;
	const char *code = strstr(reason, "POWERD_WAKEUP_REASON_");
	code = code ? code + 21 : "";
	if (out && out_src == 1) snprintf(what, sizeof(what), "the power button");
	else if (out && out_src == 6) snprintf(what, sizeof(what), "the cover opened");
	else if (!strcmp(code, "POWER_BUTTON")) snprintf(what, sizeof(what), "the power button");
	else if (!strcmp(code, "RTC")) {
		const char *dot = strchr(reason, '.');   /* ("hibernate_s2h.POWERD_WAKEUP_REASON_RTC": whose alarm) */
		if (dot && dot > reason && strncmp(reason, "unknown.", 8))
			snprintf(what, sizeof(what), "the RTC, %.*s's alarm", (int)(dot - reason), reason);
		else snprintf(what, sizeof(what), "the RTC, an alarm with no name");   /* ("unknown.": set by powerd's rtcWakeup) */
	} else if (!strcmp(code, "USB_PLUG_IN")) snprintf(what, sizeof(what), "the charger plugged in");
	else if (!strcmp(code, "MAG_OPEN")) snprintf(what, sizeof(what), "the cover opened");
	else if (!strcmp(code, "MAG_CLOSE")) snprintf(what, sizeof(what), "the cover closed");
	else if (!strcmp(code, "SOC_HIGH") || !strcmp(code, "SOC_LOW")) snprintf(what, sizeof(what), "the battery's level");
	else if (!strcmp(code, "SODA_DOCK") || !strcmp(code, "SODA_UNDOCK")) snprintf(what, sizeof(what), "the dock");
	else if (out && out_src >= 0) snprintf(what, sizeof(what), "powerd's source %d", out_src);
	else snprintf(what, sizeof(what), "something powerd doesn't name");
	int k = 0;
	if (out && out_src >= 0) k = snprintf(raw, sizeof(raw), "outOfScreenSaver %d; ", out_src);
	else if (out) k = snprintf(raw, sizeof(raw), "no outOfScreenSaver heard; ");
	if (found) k += snprintf(raw + k, sizeof(raw) - (size_t)k, "%s from %s", reason, state);
	else k += snprintf(raw + k, sizeof(raw) - (size_t)k, "%s", res_pending ? "no reason in the syslog" : "not suspended");
	if (res_pending) k += snprintf(raw + k, sizeof(raw) - (size_t)k, " after %d s", res_secs);
	if (!out) snprintf(raw + k, sizeof(raw) - (size_t)k, "; still asleep");
	logm("wake: by %s (%s)", what, raw);
}
static void wake_tick(void) {
	double now = now_ms();
	if (out_pending && now - out_at >= WAKE_LOOK_MS) wake_say(1), out_pending = res_pending = 0;
	else if (!out_pending && res_pending && now - res_at >= STILL_MS) wake_say(0), res_pending = 0;
}
static void resumed(int secs) { res_pending = 1, res_secs = secs, res_at = now_ms(), res_wall = time(NULL); }   /* (prog_resumed) */
static long watch_said;   /* the watch's last line of this untouched stretch: its multiple of the interval */
static int sleeping;      /* from `power 1` to `power 0`: nothing to decide */
static double asked_at = -1e9, start_ms, wake_ms;
void awake_sleeping(void) { slept_wall = time(NULL), watch_said = 0, sleeping = 1; }   /* (prog_sleeping, `power 1`) */
void awake_woke(void) {   /* (prog_woke, `power 0`) */
	out_pending = 1, out_src = shell_wake_src, shell_wake_src = -1, out_at = now_ms();
	sleeping = 0, wake_ms = now_ms(), asked_at = -1e9;
}

/* ---- the sleep: every one the CyberSlate asks for (cyberslate.h) ---------------------------------------------------------- */
static int sleep_ask(const char *who, const char *why, int automatic) {
	double now = now_ms();
	if (automatic && now - asked_at < ASK_AGAIN_MS) {   /* manual requests always go through (power button, Sleep) */
		logm("%s: %s: a sleep was asked %.0f s ago: not again", who, why, (now - asked_at) / 1000);
		return 0;
	}
	asked_at = now;
	light_sleep_coming();   /* (light.c: the sleep screens' light back up waits for the wake, no fade racing powerd's off) */
	power_menu_close();
	ab_sleep_prep(), reader_sleep_prep(), pinknoise_sleep_prep();   /* (their sleep screens closed, the button given back) */
	logm("%s: %s: the Kindle sleeps", who, why);
	player_sleep_kindle();
	return 1;
}
void awake_sleep(const char *who, const char *why) { sleep_ask(who, why, 0); }
static double last_touch(void) {   /* the last touch, key, button or wake (or our start) */
	double t = start_ms;
	if (ui_last_input() > t) t = ui_last_input();
	if (wake_ms > t) t = wake_ms;
	return t;
}

/* ---- the watch: every 10 min untouched, awake and nothing playing ---------------------------------------------------- */
static double played_at = -1e9;   /* when something was last seen playing (now_ms) */
double awake_idle_left(void) {   /* (cyberslate.h) seconds until the sleep by the setting alone; 0 or less: due */
	double from = last_touch() > played_at ? last_touch() : played_at;
	return awake_limit_s() - (now_ms() - from) / 1000;
}
static void watch(int playing) {
	static int every;
	if (!every) every = atoi(env_or("CYBERSLATE_AWAKE_WATCH_S", "600")), every = every > 0 ? every : 600;
	/* untouched and nothing playing since: the last touch (a key, a button, the wake), or the sound's end if later */
	double idle = (now_ms() - (ui_last_input() > played_at ? ui_last_input() : played_at)) / 1000;
	long k = (long)((idle - (every > WATCH_LATE_S ? WATCH_LATE_S : 0)) / every);
	if (idle < every) { watch_said = 0; return; }
	if (playing || !cyberslate_awake() || k <= watch_said) return;
	watch_said = k;
	char by[200] = "";
	static const int AWAKE[] = {H_JOB, H_SSH, H_LOCK};   /* (what holds it; Stay on through SSH's) */
	for (size_t i = 0; i < sizeof(AWAKE) / sizeof(*AWAKE); i++)
		if (hd[AWAKE[i]].on) snprintf(by + strlen(by), sizeof(by) - strlen(by), "%s%s", by[0] ? ", " : "", NAMES[AWAKE[i]]);
	long min = (long)(idle / 60);
	double left = awake_idle_left();
	if (by[0]) logm("awake: %ld min untouched, nothing playing: held by %s", min, by);
	else if (left > 0) logm("awake: %ld min untouched, nothing playing: sleeps in %ld min", min, (long)ceil(left / 60));
	else logm("awake: %ld min untouched, nothing playing: held by nothing known (%ld min past the limit)", min, (long)(-left / 60));
}

/* ---- the live holds, in words (cyberslate.h: Settings › Display's "Keeping it awake now") ------------------------------ */
int awake_holds_text(char (*o)[120], int max) {
	int n = 0;
	const char *snd = sounding();
	if (snd && n < max)
		snprintf(o[n++], 120, "%s is playing \xc2\xb7 %s", snd, awake_listen_doze() ? "the sleep screen after the setting's time untouched"
										   : "awake to its end");
	if (hd[H_JOB].on && n < max) {
		double t = last_touch(), since = job_since_ms > t ? job_since_ms : t;
		long left = (long)((job_cap_ms() - (now_ms() - since)) / 60000) + 1;
		snprintf(o[n++], 120, "A job: %s \xc2\xb7 %ld min more at most", job_why, left < 1 ? 1 : left);
	}
	if (hd[H_SSH].on && n < max) snprintf(o[n++], 120, "SSH \xc2\xb7 %s", ssh_why);
	else if (ssh_alive && stay_on && n < max) snprintf(o[n++], 120, "SSH runs (Stay on), holding nothing: no login in 30 min");
	if (lock_showing() && n < max) snprintf(o[n++], 120, "The lock screen \xc2\xb7 back to sleep in 10 s");
	return n;
}

/* ---- the decision, once a second ----------------------------------------------------------------------------------------- */
static void decide(int playing, double touch) {
	if (sleeping || !cyberslate_awake() || lock_showing()) return;   /* (the lock: its own 10 s) */
	if (playing) {   /* never do a real sleep while audio plays: after the idle timeout, enter the player's
		pseudo-sleep screen instead (Auto Sleep) */
		if (awake_listen_doze() && power_player_wants() && !player_dozing() && now_ms() - touch >= awake_limit_s() * 1000.0) {
			char d[32];
			dur(d, sizeof(d), (long)((now_ms() - touch) / 1000));
			logm("awake: playing, untouched %s: the player's sleep screen (Auto Sleep)", d);
			power_player_tap();
		}
		return;
	}
	if (hd[H_SSH].on) return;
	double from = touch > played_at ? touch : played_at;
	if (hd[H_JOB].on && job_at > from) from = job_at;   /* (a job counts as a touch while it asks, to its cap) */
	int limit = awake_limit_s();
	if (now_ms() - from < limit * 1000.0) return;
	char why[64], d[32];
	dur(d, sizeof(d), (long)((now_ms() - from) / 1000));
	snprintf(why, sizeof(why), "untouched %s, nothing holding it", d);
	sleep_ask("awake", why, 1);
}

/* ---- once a second (prog_tick), asleep under the sleep screen too ---------------------------------------------------- */
void awake_tick(void) {
	static int n;
	double now = now_ms();
	if (!(n++ % FILES_EVERY)) look_files();
	const char *snd = sounding();
	if (snd) played_at = now;
	/* a job: keep_awake asked later than any touch could explain (ui.c asks it at each touch), and not by a player's
	 * own tick (they ask it each second while they play) */
	double k = keep_awake_at(), touch = last_touch();
	if (!start_ms) start_ms = now;
	if (podcasts_net_busy()) job_at = now, snprintf(job_why, sizeof(job_why), "Podcasts is fetching");
	else if (!snd && now - k < 2000 && k - ui_last_input() > 2000 && k - played_at > 2000) {
		const char *f = cyberslate_front_now();
		job_at = now, snprintf(job_why, sizeof(job_why), "keep_awake asked, %s in front", f && *f ? f : "apps");
	}
	/* a job holds at most JOB_CAP_MS from its start or the last touch, whichever is later: then it holds nothing until
	 * a touch (White Noise, Web Config, and Bitchat ask keep_awake for as long as they stay open) */
	static double capped_at;
	static int capped;
	double job_since = job_since_ms;
	int job = now - job_at < JOB_MS;
	if (!job) job_since = 0, capped = 0;
	else if (!job_since) job_since = now;
	if (capped && touch > capped_at) capped = 0, job_since = now;
	if (job && !capped && now - (job_since > touch ? job_since : touch) >= job_cap_ms()) {
		capped = 1, capped_at = now;
		logm("hold: job capped (%s: %.0f min untouched): it holds nothing now", job_why, job_cap_ms() / 60000);
	}
	job_since_ms = job_since;
	job = job && !capped;
	int lock = lock_showing(), bt = bt_now();
	hold(H_PLAY, snd != NULL, snd ? snd : ab_state() == 2 || reader_listen_state() == 2 ? "paused" : "stopped", 0);
	hold(H_JOB, job, job ? job_why : capped ? "capped" : "not asked for 30 s", 0);
	hold(H_SSH, ssh_counts, ssh_counts || ssh_alive ? ssh_why : cyberslate_awake() ? "sshd stopped" : "sshd stopped: asleep",
	     stay_on ? 0 : ssh_since);
	hold(H_STAY, stay_on, stay_on ? "sshd/stay-on is there: SSH never stops by itself; it holds the Kindle awake only while "
					"a login is live or was in the last 30 min, and goes by itself after 24 h with none"
				      : "sshd/stay-on is gone", stay_since);
	hold(H_LOCK, lock, lock ? (cyberslate_awake() ? "the lock screen is up" : "armed for the sleep") : "unlocked or closed", 0);
	if (bt >= 0) {
		char why[96];
		if (bt == 2) snprintf(why, sizeof(why), "connected: %s", bt_name());
		else snprintf(why, sizeof(why), "%s", bt ? "nothing connected" : cyberslate_awake() ? "turned off" : "off: asleep");
		hold(H_BT, bt > 0, why, 0);
	}
	if (plugged != hd[H_CHARGER].on) {
		if (looked && awake_charger_hook) awake_charger_hook(plugged);   /* (cyberslate.c: Wi-Fi and a sync while it charges) */
		char why[64];
		if (plugged) snprintf(why, sizeof(why), "%s at %d%%", plug_word, batt_pct);
		else snprintf(why, sizeof(why), "unplugged at %d%%", batt_pct);
		hold(H_CHARGER, plugged, why, 0);
	}
	looked = 1;
	publish();
	wake_tick();
	watch(snd != NULL);
	decide(snd != NULL, touch);
}
void awake_init(void) {   /* (prog_init: every process; the watcher's battlog child asks the columns) */
	battlog_more_names = "BT LIGHT IDLE_s HOLD";
	battlog_more = awake_cols;
	prog_resumed = resumed;
}
