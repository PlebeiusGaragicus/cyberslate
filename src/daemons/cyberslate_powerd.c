/*
 * cyberslate_powerd.c — the power daemon: the slate's own, in place of the stock one.
 *
 *   - The light is this daemon's alone: the level the user set (kept in light.conf), every change of it faded and
 *     never snapped (the daemon's start, a set, a sleep, a wake; a critical battery alone cuts it, the slate about
 *     to power off), a set made while the slate sleeps held for the wake; the warmth
 *     beside it, and none of it lit while an app shows colour (`warmth ref on|off`, the shell's to ask and dropped
 *     when the shell goes). In the night's hours (`night on [WARMTH]` | `night off`, the shell's clock) the light is
 *     never under 1, awake and in standby, and the warmth is the night's. It is off only in a sleep. In standby
 *     the slate moved, its screen touched or a front button pressed (`stir`, the shell's to say: the screen, the
 *     buttons and the accelerometer are its) lights it for STIR_MS if it is at 0: at 1, to see the screen by.
 *   - Frontlight control via /dev/frontlight ioctls (FL_IOCTL_SET_INTENSITY / GET_INTENSITY / GET_RANGE_MAX,
 *     25-entry perceptual LUTs 0..24 -> 0..100 on the Kobo, 0..2047 on an e-reader) with sysfs fallback and non-blocking smooth fades.
 *   - Power button via BD71828 PMIC uevents (bd7182x_short_push KOBJ_ONLINE, bd7182x_mid_push KOBJ_OFFLINE)
 *     and /dev/input/event* KEY_POWER (deduplicated; hardware ~20-40 s long-press reset stays PMIC-level).
 *   - Hall cover sensor via NETLINK_KOBJECT_UEVENT (HALLSENSOR=opened|closed) + sysfs hall_detect,
 *     respecting config/startup.conf cover=off.
 *   - Battery & charger monitoring via /sys/class/power_supply/bd71827_bat + bd71827_ac/online, with
 *     critical-battery safety shutdown (discharging AND (capacity <= 2% OR voltage_now <= 3460 mV)
 *     for 2 consecutive readings -> crit hook, sync(), poweroff).
 *   - The slate's state (docs/device-contract.md): awake ("active"), standby, and sleep (preparing, screenSaver,
 *     readyToSuspend, suspended: a sleep's own steps). Standby is asked for (`standby`) and left by `wake` or, with
 *     no shell listening, by the power button. In standby nothing suspends and the radios are nobody's to switch
 *     here; the light stays as it is; and once nothing has stayed it
 *     (`stay NAME` / `unstay NAME`, or the whole list by `stay-set NAMES`: a headset, audio, a recording, a job,
 *     SSH) for 2 minutes, the slate sleeps.
 *     The stays are the shell's to report: they go when the last shell stops listening.
 *   - Named wake holds (hold / hold-conn / unhold: what keeps a sleep from suspending), RTC wakealarm
 *     (/sys/class/rtc/rtc0/wakealarm), and kernel RAM suspend (/sys/power/state "mem").
 *   - Asleep, the power button alone wakes the slate (and the cover, where it is switched on). The Kobo's kernel
 *     has two kinds of suspend, told apart by /sys/power/state-extended: 0 is a nap, which the touchscreen, the
 *     accelerometer and every key end; 1 is the sleep the stock software uses, which they do not (the keys by
 *     their deepslp_wake_en). Every suspend here is the second kind. And whatever the kernel resumes for, a resume
 *     that is no alarm, charger or cover is a wake only if the power button's press follows it within
 *     WAKE_PRESS_MS; with none, the slate suspends again, nobody told and nothing lit. What resumed it is in the
 *     log (/sys/power/pm_wakeup_irq, named by /proc/interrupts).
 *   - A battery watch: every suspend on the battery arms the RTC (6 h, 2 h at 20% or less, 30 min at 10% or less;
 *     sooner if a client asked) so the critical-battery check also runs in a long sleep. Such a wake tells nobody,
 *     lights nothing and suspends again once the gauge has been read twice.
 *   - Turning the slate off and restarting it (`poweroff`, `reboot`: the shell's power pop-up asks): whoever listens
 *     is told, the light fades out, what is written is synced, and the slate's own way down is run: the script the
 *     shell runs itself when no daemon answers it (kobo-startup.sh poweroff|reboot; with no script, the kernel's
 *     command), in a session of its own, since it stops this daemon too.
 *   - Line-oriented UNIX control & event socket (/var/run/cyberslate/powerd.sock).
 *
 * Built as a zero-dependency static musl ARM binary (bin/cyberslate-powerd) and as a macOS host binary
 * (cyberslate-powerd-host) for automated testing against mock sysfs/evdev/uevent fixtures.
 */
#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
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
#include <sys/un.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#ifdef __linux__
#include <linux/input.h>
#include <linux/netlink.h>
typedef struct input_event KeyEv;
#define FL_IOCTL_SET_INTENSITY _IOW('L', 0x01, int)
#define FL_IOCTL_GET_INTENSITY _IOR('L', 0x02, int)
#define FL_IOCTL_GET_RANGE_MAX _IOR('L', 0x03, int)
#else
typedef struct {
	struct {
		uint32_t tv_sec;
		uint32_t tv_usec;
	} time;
	uint16_t type;
	uint16_t code;
	int32_t value;
} KeyEv;
#define EV_KEY    0x01
#define KEY_POWER 116
#endif

/* Exact 25-level frontlight LUTs:
 *   FL_LUT:      0..24 -> 0..2047 (legacy / mock 2047-range backlight)
 *   KOBO_FL_LUT: 0..24 -> 0..100  (perceptual curve for Kobo mxc_msp430.0: level 1 = genuinely dim 1%) */
static const int FL_LUT[25] = {
	0, 7, 10, 13, 16, 19, 37, 54, 72, 90, 108, 135, 170,
	212, 252, 302, 366, 447, 549, 677, 840, 1046, 1305, 1633, 2047
};
static const int KOBO_FL_LUT[25] = {
	0, 1, 2, 3, 4, 5, 7, 9, 11, 14, 17, 21, 25,
	30, 35, 41, 48, 55, 63, 71, 80, 89, 95, 98, 100
};
#define FL_MAX_LEVEL 24

enum { ST_ACTIVE = 0, ST_SCREENSAVER = 1, ST_READY_TO_SUSPEND = 2, ST_SUSPENDED = 3, ST_PREPARING = 4, ST_STANDBY = 5 };
static const char *const STATE_NAMES[] = {"active", "screenSaver", "readyToSuspend", "suspended", "preparing", "standby"};
static const char *mode_name(int st) {
	return st == ST_ACTIVE ? "awake" : st == ST_STANDBY ? "standby" : "sleep";
}

#define MAX_CLIENTS 16
#define MAX_HOLDS   32

typedef struct {
	int fd;
	int subscribed;
	int shell_sub;
	char buf[512];
	size_t len;
} Client;

typedef struct {
	char name[48];
	int owner_fd;   /* >= 0 for connection-scoped hold (auto-released on disconnect), -1 for persistent */
} Hold;

/* ---- Configuration paths & tuning (env-overridable for host tests) ----------------------------------------------- */
static char cfg_sock[256];
static char cfg_pwrkey[256];
static char cfg_fl_dev[256];
static char cfg_fl_sysfs[256];
static char cfg_warm_sysfs[256];
static char cfg_bat_dir[256];
static char cfg_ac_online[256];
static char cfg_hall_file[256];
static char cfg_uevent_pipe[256];
static char cfg_rtc_dir[256];
static char cfg_power_state[256];
static char cfg_state_ext[256];    /* the kernel's word that a suspend is a sleep (1) and no nap (0); "": none */
static char cfg_wake_irq[256];     /* the interrupt that ended the last suspend; "": not known */
static char cfg_interrupts[256];   /* … and the table that names it */
static char cfg_sleep_hook[512];
static char cfg_crit_hook[512];
static char cfg_poweroff_cmd[512];   /* the kernel's poweroff: a critical battery's, and `poweroff`'s with no script */
static char cfg_reboot_cmd[512];     /* … and its reboot: `reboot`'s with no script */
static char cfg_startup_sh[512];     /* the slate's own way down: `sh THIS poweroff|reboot` (kobo-startup.sh) */
static char cfg_cover_conf[256];
static char cfg_light_conf[256];
static char cfg_gpio_wake_dir[256];
static char cfg_led_dir[256];
static char cfg_battlog_path[256];

static int cfg_poll_ms = 5000;
static int cfg_hold_ms = 1200;
static int cfg_suspend_delay_ms = 10000;
static int cfg_rts_grace_ms = 4000;   /* grace window after readyToSuspend so radios & hwtcon finish before mem */
static int cfg_sleep_prep_ms = 2500;  /* max wait for Shell sleep_ready ACK after sleep_prepare */
static int cfg_ebusy_retry_ms = 2000;
static int cfg_crit_pct = 2;
static int cfg_crit_uv = 3460000;   /* 3460 mV = CONF_CRITBATTLEVEL */
static int cfg_no_netlink = 0;
static int cfg_batt_watch_s = -1;   /* the battery watch's interval; -1: by the gauge (batt_watch_s), 0: none */
static int cfg_wake_press_ms = 2000;   /* a resume is the power button's if its press comes this soon after it */
static int cfg_stir_ms = 30000;        /* in standby, moved or touched: the light is never under 1 for this long */
#define AGAIN_S 15                     /* the power chip resuming it again this soon: the button, its press read or not */
static int cfg_warm_inv = -1;          /* 1 if raw 0 is warmest (Kobo lm3630a_led/color); -1 = auto */
static int cfg_battlog_s = 60;
static int cfg_standby_sleep_ms = 120000;   /* standby with nothing staying it this long: the slate sleeps */
static int cfg_fade_ms = 400;               /* every change of the light: the start, a set, a sleep, a wake (it never snaps) */

/* ---- Runtime state ----------------------------------------------------------------------------------------------- */
static volatile sig_atomic_t g_stop = 0;
static int g_state = ST_ACTIVE;
static int g_srv_fd = -1;
static int g_key_fd = -1;
static int g_hall_key_fd = -1;
static int g_nl_fd = -1;
static int g_upipe_fd = -1;
static int g_fl_fd = -1;
static int g_fl_is_chr = 0;

static Client g_clients[MAX_CLIENTS];
static Hold g_holds[MAX_HOLDS];
static int g_nholds = 0;
static Hold g_stays[MAX_HOLDS];   /* what stays a standby (never a sleep's suspend: that is g_holds) */
static int g_nstays = 0;

/* Frontlight state */
static int g_fl_max_raw = 2047;
static int g_fl_raw = 0;
static int g_fl_level = 0;
static int g_fl_saved = -1;         /* level to restore on wake */
static int g_fade_active = 0;
static int g_fade_from_raw = 0;
static int g_fade_to_raw = 0;
static int g_fade_to_level = 0;
static double g_fade_t0 = 0;
static double g_fade_dur = 0;
static int g_led_blinking = 0;      /* front bezel indicator LED blinking (hot mic tally; never touches frontlight) */

/* Warmth (color temperature) state: -1 / max 0 when hardware has single-color frontlight */
static int g_warm_level = -1;
static int g_warm_max = 0;
static int g_warm_inv = 0;
static int g_warm_ref = 0;          /* an app shows colour: no warmth lit, the user's level kept (the shell's to ask) */
static int g_night = 0;             /* the night's hours (the shell's to say): awake, the light never under 1 */
static int g_night_warm = -1;       /* … and this warmth in them (-1: the user's) */

/* Power button state */
static int g_key_down = 0;
static double g_key_down_ms = 0;
static int g_key_hold_fired = 0;
static int g_key_eaten = 0;            /* the press down now is the one that woke it: its hold and its release are nothing */
static int g_seen_pmic_uevent = 0;
static double g_last_pmic_pwr_ms = -1e9;
static double g_last_evdev_pwr_ms = -1e9;
static unsigned char g_key_buf[sizeof(KeyEv) * 32];
static size_t g_key_carry = 0;

/* Uevent pipe accumulator */
static char g_upipe_buf[2048];
static size_t g_upipe_len = 0;

/* Cover state */
static int g_cover_closed = 0;

/* Battery state */
static int g_bat_valid = 0;
static int g_bat_pct = -1;
static int g_bat_uv = 0;
static int g_bat_ua = 0;
static int g_chg_online = -1;
static char g_bat_status[32] = "Unknown";
static int g_crit_hits = 0;
static int g_crit_triggered = 0;
static double g_last_bat_ms = -1e9;

/* Sleep & RTC state */
static double g_suspend_at = 0;
static long long g_rtc_target = 0;     /* a client's wake (wall epoch; 0: none): told as rtc_wake; forgotten at a wake */
static long long g_rtc_armed = 0;      /* what the RTC's alarm holds for this suspend (the RTC's own epoch; 0: none) */
static int g_batt_watch = 0;           /* the suspend's resume was the battery watch: asleep again after one more reading */
static double g_wake_press_until = 0;  /* a power press before this is still the one that woke it (told by another of its sources) */
static int g_resume_wait = 0;          /* resumed by nothing known: awake if the power button's press follows, asleep again if not */
static long long g_resumed_s = 0;      /* … and how long that suspend was: told (`resumed N`) only if it becomes a wake */
static int g_strays = 0;               /* resumes in a row that no press followed (for the log) */
static long long g_pmic_stray_at = 0;  /* when (wall) the power chip last resumed it and no press was read (0: not since a wake) */
static int g_deep = -1;                /* what the kernel was last told of the suspend to come: 1 a sleep, 0 a nap (-1: nothing yet) */
static int g_put_off = 0;              /* times in a row the suspend was put off for input waiting unread */
static double g_stir_until = 0;        /* a standby's light is never under 1 until then (0: not stirred) */
static double g_unstayed_at = 0;       /* since when nothing has stayed the standby (0: something does) */
static double g_prep_deadline = 0;     /* ST_PREPARING timeout */
static char g_prep_reason[32] = "";
static double g_last_battlog_ms = -1e9;
static int g_bat_charge_uah = 0;

/* Turned off, restarted */
static int g_down = 0;                 /* `poweroff` (1) or `reboot` (2) was asked: since, nothing lights the slate or suspends it */
static double g_down_at = 0;           /* … its command is run then, the light out (0: it was) */
static pid_t g_down_pid = 0;           /* … and runs still (0: not started, or ended) */

/* ---- Time & file helpers ----------------------------------------------------------------------------------------- */
static double now_ms(void) {
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (double)ts.tv_sec * 1000.0 + (double)ts.tv_nsec / 1e6;
}

static long long wall_s(void) {
	return (long long)time(NULL);
}

static void on_sig(int s) {
	(void)s;
	g_stop = 1;
}

static void logf(const char *fmt, ...) {
	va_list ap;
	struct timespec ts;
	clock_gettime(CLOCK_REALTIME, &ts);
	struct tm tm;
	localtime_r(&ts.tv_sec, &tm);
	char tb[32];
	strftime(tb, sizeof(tb), "%Y-%m-%d %H:%M:%S", &tm);
	fprintf(stderr, "%s powerd: ", tb);
	va_start(ap, fmt);
	vfprintf(stderr, fmt, ap);
	va_end(ap);
	fputc('\n', stderr);
	fflush(stderr);
}

static const char *env_or(const char *k, const char *def) {
	const char *v = getenv(k);
	return v && *v ? v : def;
}

static int env_int(const char *k, int def) {
	const char *v = getenv(k);
	return v && *v ? atoi(v) : def;
}

static int read_str(const char *path, char *out, size_t n) {
	int fd = open(path, O_RDONLY);
	if (fd < 0) return -1;
	ssize_t r = read(fd, out, n - 1);
	close(fd);
	if (r < 0) return -1;
	out[r] = 0;
	while (r > 0 && (out[r - 1] == '\n' || out[r - 1] == '\r' || out[r - 1] == ' '))
		out[--r] = 0;
	return (int)r;
}

static int read_int(const char *path, int *val) {
	char b[64];
	if (read_str(path, b, sizeof(b)) <= 0) return -1;
	char *end = NULL;
	long v = strtol(b, &end, 10);
	if (end == b) return -1;
	*val = (int)v;
	return 0;
}

static int write_str(const char *path, const char *s, int create_ok) {
	int flags = O_WRONLY | (create_ok ? (O_CREAT | O_TRUNC) : 0);
	int fd = open(path, flags, 0644);
	if (fd < 0) return -1;
	size_t len = strlen(s);
	ssize_t w = write(fd, s, len);
	int err = errno;
	close(fd);
	errno = err;
	return w == (ssize_t)len ? 0 : -1;
}

static void run_hook(const char *cmd, int sync_wait) {
	if (!cmd || !*cmd) return;
	pid_t p = fork();
	if (p == 0) {
		signal(SIGPIPE, SIG_DFL);
		execl("/bin/sh", "sh", "-c", cmd, (char *)NULL);
		_exit(127);
	}
	if (p > 0 && sync_wait) {
		int st = 0;
		waitpid(p, &st, 0);
	}
}

/* CMD in a session of its own, with none of the daemon's files: what it stops, this daemon among them, does not
 * stop it. Its pid (the loop reaps it, should the daemon outlive it). */
static pid_t run_detached(const char *cmd) {
	pid_t p = fork();
	if (p == 0) {
		setsid();
		signal(SIGPIPE, SIG_DFL);
		for (int fd = 3; fd < 256; fd++) close(fd);
		execl("/bin/sh", "sh", "-c", cmd, (char *)NULL);
		_exit(127);
	}
	return p;
}

/* ---- Client & event broadcast ------------------------------------------------------------------------------------ */
static void send_all(int fd, const char *s) {
	size_t n = strlen(s), off = 0;
	while (off < n) {
		ssize_t w = write(fd, s + off, n - off);
		if (w < 0) {
			if (errno == EINTR) continue;
			return;
		}
		off += (size_t)w;
	}
}

static void broadcast(const char *fmt, ...) {
	char line[320];
	va_list ap;
	int k = snprintf(line, sizeof(line), "event ");
	va_start(ap, fmt);
	k += vsnprintf(line + k, sizeof(line) - (size_t)k - 2, fmt, ap);
	va_end(ap);
	if (k < (int)sizeof(line) - 1) line[k++] = '\n', line[k] = 0;
	for (int i = 0; i < MAX_CLIENTS; i++) {
		if (g_clients[i].fd >= 0 && g_clients[i].subscribed)
			send_all(g_clients[i].fd, line);
	}
}

/* ---- Wake holds -------------------------------------------------------------------------------------------------- */
static int hold_find(const char *name) {
	for (int i = 0; i < g_nholds; i++)
		if (!strcmp(g_holds[i].name, name)) return i;
	return -1;
}

static int hold_add(const char *name, int owner_fd) {
	if (!name || !*name) return -1;
	int idx = hold_find(name);
	if (idx >= 0) {
		g_holds[idx].owner_fd = owner_fd;
		return 0;
	}
	if (g_nholds >= MAX_HOLDS) return -1;
	snprintf(g_holds[g_nholds].name, sizeof(g_holds[g_nholds].name), "%s", name);
	g_holds[g_nholds].owner_fd = owner_fd;
	g_nholds++;
	return 0;
}

static int hold_del(const char *name) {
	int idx = hold_find(name);
	if (idx < 0) return -1;
	memmove(&g_holds[idx], &g_holds[idx + 1], (size_t)(g_nholds - idx - 1) * sizeof(Hold));
	g_nholds--;
	return 0;
}

static void hold_drop_owner(int fd) {
	for (int i = 0; i < g_nholds; ) {
		if (g_holds[i].owner_fd == fd) {
			logf("auto-released connection hold '%s'", g_holds[i].name);
			memmove(&g_holds[i], &g_holds[i + 1], (size_t)(g_nholds - i - 1) * sizeof(Hold));
			g_nholds--;
		} else {
			i++;
		}
	}
}

/* ---- Standby's stays --------------------------------------------------------------------------------------------- */
static int stay_find(const char *name) {
	for (int i = 0; i < g_nstays; i++)
		if (!strcmp(g_stays[i].name, name)) return i;
	return -1;
}

static int stay_add(const char *name) {
	if (!name || !*name) return -1;
	if (stay_find(name) >= 0) return 0;
	if (g_nstays >= MAX_HOLDS) return -1;
	snprintf(g_stays[g_nstays].name, sizeof(g_stays[g_nstays].name), "%s", name);
	g_stays[g_nstays].owner_fd = -1;
	g_nstays++;
	g_unstayed_at = 0;
	return 0;
}

static int stay_del(const char *name) {
	int idx = stay_find(name);
	if (idx < 0) return -1;
	memmove(&g_stays[idx], &g_stays[idx + 1], (size_t)(g_nstays - idx - 1) * sizeof(Hold));
	g_nstays--;
	return 0;
}

static int suspend_holds_count(void) { return g_nholds; }

/* ---- Frontlight control ------------------------------------------------------------------------------------------ */
static int fl_level_to_raw(int level) {
	if (level <= 0) return 0;
	if (level > FL_MAX_LEVEL) level = FL_MAX_LEVEL;
	if (g_fl_max_raw == 2047) return FL_LUT[level];
	if (g_fl_max_raw == 100) return KOBO_FL_LUT[level];
	int raw = (level * g_fl_max_raw + FL_MAX_LEVEL / 2) / FL_MAX_LEVEL;
	return raw < 1 ? 1 : raw > g_fl_max_raw ? g_fl_max_raw : raw;
}

static int fl_raw_to_level(int raw) {
	if (raw <= 0) return 0;
	if (g_fl_max_raw == 2047 || g_fl_max_raw == 100) {
		const int *lut = g_fl_max_raw == 2047 ? FL_LUT : KOBO_FL_LUT;
		int best = 0, best_d = 999999;
		for (int i = 0; i <= FL_MAX_LEVEL; i++) {
			int d = abs(lut[i] - raw);
			if (d < best_d) best_d = d, best = i;
		}
		return best;
	}
	int lv = (raw * FL_MAX_LEVEL + g_fl_max_raw / 2) / g_fl_max_raw;
	return lv < 1 ? 1 : lv > FL_MAX_LEVEL ? FL_MAX_LEVEL : lv;
}

static void light_conf_save(void) {
	if (!cfg_light_conf[0]) return;
	char tmp[300], body[128];
	snprintf(tmp, sizeof(tmp), "%s.tmp.%d", cfg_light_conf, (int)getpid());
	int k = snprintf(body, sizeof(body), "light=%d\n", g_fl_level);
	if (g_warm_max > 0 && g_warm_level >= 0)
		snprintf(body + k, sizeof(body) - (size_t)k, "warmth=%d\n", g_warm_level);
	if (write_str(tmp, body, 1) == 0) {
		if (rename(tmp, cfg_light_conf) != 0) unlink(tmp);
	}
}

static int light_conf_load(int *out_light, int *out_warmth) {
	*out_light = -1;
	*out_warmth = -1;
	if (!cfg_light_conf[0]) return 0;
	FILE *f = fopen(cfg_light_conf, "r");
	if (!f) return 0;
	char line[64];
	int found = 0;
	while (fgets(line, sizeof(line), f)) {
		line[strcspn(line, "\r\n")] = 0;
		if (!strncmp(line, "light=", 6)) {
			int v = atoi(line + 6);
			if (v >= 0 && v <= FL_MAX_LEVEL) *out_light = v, found = 1;
		} else if (!strncmp(line, "warmth=", 7)) {
			int v = atoi(line + 7);
			if (v >= 0 && v <= 20) *out_warmth = v, found = 1;
		}
	}
	fclose(f);
	return found;
}

static void fl_write_raw(int raw) {
	if (raw < 0) raw = 0;
	if (raw > g_fl_max_raw) raw = g_fl_max_raw;
	g_fl_raw = raw;

#ifdef __linux__
	if (g_fl_is_chr && g_fl_fd >= 0) {
		int v = raw;
		if (ioctl(g_fl_fd, FL_IOCTL_SET_INTENSITY, &v) == 0) return;
		logf("FL_IOCTL_SET_INTENSITY(%d) failed: %s", v, strerror(errno));
	}
#endif
	if (cfg_fl_sysfs[0]) {
		char b[24];
		snprintf(b, sizeof(b), "%d\n", raw);
		if (write_str(cfg_fl_sysfs, b, 1) != 0)
			logf("frontlight write %s (%d) failed: %s", cfg_fl_sysfs, raw, strerror(errno));
	}
}

static void fl_discover_sysfs(void) {
	if (cfg_fl_sysfs[0]) return;
	/* Prefer unified controllers (dual-color LUT drivers) over raw per-channel LEDs */
	static const char *const PREF[] = {
		"/sys/class/backlight/mxc_msp430.0/brightness",
		"/sys/class/backlight/lm3630a_led/brightness",
	};
	for (size_t i = 0; i < sizeof(PREF) / sizeof(PREF[0]); i++) {
		if (access(PREF[i], W_OK) == 0) {
			snprintf(cfg_fl_sysfs, sizeof(cfg_fl_sysfs), "%s", PREF[i]);
			return;
		}
	}
	DIR *d = opendir("/sys/class/backlight");
	if (!d) return;
	struct dirent *de;
	while ((de = readdir(d))) {
		if (de->d_name[0] == '.') continue;
		char p[256];
		snprintf(p, sizeof(p), "/sys/class/backlight/%s/brightness", de->d_name);
		if (access(p, R_OK) == 0) {
			snprintf(cfg_fl_sysfs, sizeof(cfg_fl_sysfs), "%s", p);
			break;
		}
	}
	closedir(d);
}

static void fl_fade_raw(int target_raw, int ms);

static void fl_init(void) {
	g_fl_max_raw = 2047;
	g_fl_raw = 0;
	g_fl_level = 0;

	/* Prefer explicit sysfs override when provided (tests); else try /dev/frontlight ioctl on Linux */
	const char *sysfs_env = getenv("CYBERSLATE_POWERD_FL_SYSFS");
	if (sysfs_env && *sysfs_env) {
		snprintf(cfg_fl_sysfs, sizeof(cfg_fl_sysfs), "%s", sysfs_env);
	} else {
		struct stat st;
		if (cfg_fl_dev[0] && stat(cfg_fl_dev, &st) == 0 && S_ISCHR(st.st_mode)) {
			g_fl_fd = open(cfg_fl_dev, O_RDWR | O_CLOEXEC);
			if (g_fl_fd >= 0) g_fl_is_chr = 1;
		}
		fl_discover_sysfs();
	}

	int got = 0;
#ifdef __linux__
	if (g_fl_is_chr && g_fl_fd >= 0) {
		int mx = 0, cur = 0;
		if (ioctl(g_fl_fd, FL_IOCTL_GET_RANGE_MAX, &mx) == 0 && mx > 0) g_fl_max_raw = mx;
		if (ioctl(g_fl_fd, FL_IOCTL_GET_INTENSITY, &cur) == 0 && cur >= 0) g_fl_raw = cur;
		g_fl_level = fl_raw_to_level(g_fl_raw);
		got = 1;
	}
#endif
	if (!got && cfg_fl_sysfs[0]) {
		/* Read sibling max_brightness when available (e.g. Kobo lm3630a/mxc_msp430: 100) */
		const char *sl = strrchr(cfg_fl_sysfs, '/');
		if (sl) {
			char mp[300];
			snprintf(mp, sizeof(mp), "%.*s/max_brightness", (int)(sl - cfg_fl_sysfs), cfg_fl_sysfs);
			int mx = 0;
			if (read_int(mp, &mx) == 0 && mx > 0) g_fl_max_raw = mx;
			char ap[300];
			snprintf(ap, sizeof(ap), "%.*s/actual_brightness", (int)(sl - cfg_fl_sysfs), cfg_fl_sysfs);
			int cur = -1;
			if (read_int(ap, &cur) == 0 && cur >= 0) g_fl_raw = cur;
			else if (read_int(cfg_fl_sysfs, &cur) == 0 && cur >= 0) g_fl_raw = cur;
		} else {
			int cur = 0;
			if (read_int(cfg_fl_sysfs, &cur) == 0 && cur >= 0) g_fl_raw = cur;
		}
		g_fl_level = fl_raw_to_level(g_fl_raw);
	}
	int saved_light = -1, saved_warmth = -1;
	int have_conf = light_conf_load(&saved_light, &saved_warmth);
	/* the kept level, faded to from what the panel has (the loop's first turns: fl_tick_fade) */
	if (have_conf && saved_light >= 0) {
		g_fl_level = saved_light;
		logf("restored persisted light=%d (raw=%d, from %d) from %s", g_fl_level, fl_level_to_raw(saved_light), g_fl_raw, cfg_light_conf);
		fl_fade_raw(fl_level_to_raw(saved_light), cfg_fade_ms);
	} else {
		const char *init_env = getenv("CYBERSLATE_POWERD_INIT_LIGHT");
		if (init_env && *init_env && g_fl_raw == 0) {
			int lv = atoi(init_env);
			if (lv > 0 && lv <= FL_MAX_LEVEL) {
				g_fl_level = lv;
				fl_fade_raw(fl_level_to_raw(lv), cfg_fade_ms);
			}
		}
	}

	/* Warmth (color temperature) sysfs auto-discovery (e.g. Kobo lm3630a_led/color: 0=warmest .. max_color=coolest) */
	g_warm_level = -1;
	g_warm_max = 0;
	g_warm_inv = 0;
	if (!cfg_warm_sysfs[0]) {
		static const char *const WPREF[] = {"/sys/class/backlight/lm3630a_led/color"};
		for (size_t i = 0; i < sizeof(WPREF) / sizeof(WPREF[0]); i++) {
			if (access(WPREF[i], W_OK) == 0) {
				snprintf(cfg_warm_sysfs, sizeof(cfg_warm_sysfs), "%s", WPREF[i]);
				break;
			}
		}
	}
	if (cfg_warm_sysfs[0] && access(cfg_warm_sysfs, R_OK) == 0) {
		g_warm_max = 10;
		const char *sl = strrchr(cfg_warm_sysfs, '/');
		if (sl) {
			char mp[300];
			snprintf(mp, sizeof(mp), "%.*s/max_color", (int)(sl - cfg_warm_sysfs), cfg_warm_sysfs);
			int mx = 0;
			if (read_int(mp, &mx) == 0 && mx > 0) g_warm_max = mx;
		}
		if (cfg_warm_inv >= 0) g_warm_inv = cfg_warm_inv != 0;
		else g_warm_inv = strstr(cfg_warm_sysfs, "lm3630a_led") != NULL;
		int raw = 0;
		if (read_int(cfg_warm_sysfs, &raw) == 0) {
			if (raw < 0) raw = 0;
			if (raw > g_warm_max) raw = g_warm_max;
			g_warm_level = g_warm_inv ? (g_warm_max - raw) : raw;
		} else {
			g_warm_level = 0;
		}
		if (have_conf && saved_warmth >= 0) {
			int lv = saved_warmth > g_warm_max ? g_warm_max : saved_warmth;
			int wraw = g_warm_inv ? (g_warm_max - lv) : lv;
			char wb[24];
			snprintf(wb, sizeof(wb), "%d\n", wraw);
			if (write_str(cfg_warm_sysfs, wb, 1) == 0) g_warm_level = lv;
		} else {
			const char *iw = getenv("CYBERSLATE_POWERD_INIT_WARMTH");
			if (iw && *iw) {
				int lv = atoi(iw);
				if (lv >= 0 && lv <= g_warm_max) {
					int wraw = g_warm_inv ? (g_warm_max - lv) : lv;
					char wb[24];
					snprintf(wb, sizeof(wb), "%d\n", wraw);
					if (write_str(cfg_warm_sysfs, wb, 1) == 0) g_warm_level = lv;
				}
			}
		}
		logf("warmth: %s (level=%d/%d, inv=%d)", cfg_warm_sysfs, g_warm_level, g_warm_max, g_warm_inv);
	}
}

/* what is lit: the user's warmth, or none while an app shows colour */
static int warm_apply(void) {
	if (g_warm_max <= 0 || !cfg_warm_sysfs[0] || g_warm_level < 0) return -1;
	int level = g_warm_ref ? 0 : g_night && g_night_warm >= 0 ? g_night_warm : g_warm_level;
	if (level > g_warm_max) level = g_warm_max;
	int raw = g_warm_inv ? (g_warm_max - level) : level;
	char b[24];
	snprintf(b, sizeof(b), "%d\n", raw);
	if (write_str(cfg_warm_sysfs, b, 1) != 0) {
		logf("warmth write %s (%d) failed: %s", cfg_warm_sysfs, raw, strerror(errno));
		return -1;
	}
	return 0;
}
static int warm_set_level(int level) {
	if (g_warm_max <= 0 || !cfg_warm_sysfs[0]) return -1;
	if (level < 0) level = 0;
	if (level > g_warm_max) level = g_warm_max;
	int was = g_warm_level;
	g_warm_level = level;
	if (warm_apply() != 0) { g_warm_level = was; return -1; }
	light_conf_save();
	return 0;
}

/* what is lit for LEVEL while the light is on: never under 1 at night, nor in a standby the slate was just moved or
 * touched in; nothing once the slate is being turned off or restarted */
static int stirred(void) { return g_state == ST_STANDBY && g_stir_until > 0; }
static int fl_lit_raw(int level) { return g_down ? 0 : fl_level_to_raw((g_night || stirred()) && level < 1 ? 1 : level); }

/* the light answers a set: awake and in standby (in a sleep it waits for the wake) */
static int light_live(void) { return g_state == ST_ACTIVE || g_state == ST_STANDBY; }

static void fl_set_level(int level, int allow_while_asleep) {
	if (level < 0) level = 0;
	if (level > FL_MAX_LEVEL) level = FL_MAX_LEVEL;
	g_fade_active = 0;
	if (!light_live() && !allow_while_asleep) {
		g_fl_saved = level;
		g_fl_level = level;
		light_conf_save();
		logf("light set %d deferred until wake (state=%s)", level, STATE_NAMES[g_state]);
		return;
	}
	g_fl_level = level;
	fl_write_raw(fl_lit_raw(level));
	light_conf_save();
}

static void fl_start_fade(int level, int ms) {
	if (level < 0) level = 0;
	if (level > FL_MAX_LEVEL) level = FL_MAX_LEVEL;
	if (!light_live()) {
		g_fade_active = 0;
		g_fl_saved = level;
		g_fl_level = level;
		light_conf_save();
		logf("light fade %d deferred until wake", level);
		return;
	}
	int target_raw = fl_lit_raw(level);
	if (ms <= 0 || target_raw == g_fl_raw) {
		fl_set_level(level, 0);
		return;
	}
	g_fade_active = 1;
	g_fade_from_raw = g_fl_raw;
	g_fade_to_raw = target_raw;
	g_fade_to_level = level;
	g_fade_t0 = now_ms();
	g_fade_dur = (double)ms;
	g_fl_level = level;
	light_conf_save();
}

/* the light itself to RAW over MS, the level (what the user set, what `light get` answers) left as it is */
static void fl_fade_raw(int target_raw, int ms) {
	if (ms <= 0 || target_raw == g_fl_raw) {
		g_fade_active = 0;
		fl_write_raw(target_raw);
		return;
	}
	g_fade_active = 1;
	g_fade_from_raw = g_fl_raw;
	g_fade_to_raw = target_raw;
	g_fade_to_level = g_fl_level;
	g_fade_t0 = now_ms();
	g_fade_dur = (double)ms;
}

static void fl_tick_fade(void) {
	if (!g_fade_active) return;
	double frac = (now_ms() - g_fade_t0) / g_fade_dur;
	if (frac >= 1.0) {
		g_fade_active = 0;
		g_fl_level = g_fade_to_level;
		fl_write_raw(g_fade_to_raw);
		return;
	}
	int raw = g_fade_from_raw + (int)((g_fade_to_raw - g_fade_from_raw) * frac + 0.5);
	if (raw != g_fl_raw) fl_write_raw(raw);
}

/* ---- Cover config & hall state ----------------------------------------------------------------------------------- */
static int cover_enabled(void) {
	FILE *f = fopen(cfg_cover_conf, "r");
	if (!f) return 0;
	char line[128];
	int on = 0;
	while (fgets(line, sizeof(line), f)) {
		line[strcspn(line, "\r\n")] = 0;
		if (!strcmp(line, "cover=off") || !strcmp(line, "cover=0")) on = 0;
		else if (!strcmp(line, "cover=on") || !strcmp(line, "cover=1")) on = 1;
	}
	fclose(f);
	return on;
}

static int read_hall_closed(void) {
	int v = 0;
	if (cfg_hall_file[0] && read_int(cfg_hall_file, &v) == 0) return v != 0;
	return g_cover_closed;
}

/* ---- Kobo gpio-keys deep-sleep wake gating, bezel LED, and built-in battery log ---------------------------------- */
static void sync_gpio_wake_en(void) {
	if (!cfg_gpio_wake_dir[0]) return;
	char p[320];
	/* Always disable PageUp/PageDown deep-sleep wake so bag bumps never wake Kobo from mem suspend */
	snprintf(p, sizeof(p), "%s/PageUp.deepslp_wake_en", cfg_gpio_wake_dir);
	if (access(p, W_OK) == 0) write_str(p, "0\n", 0);
	snprintf(p, sizeof(p), "%s/PageDown.deepslp_wake_en", cfg_gpio_wake_dir);
	if (access(p, W_OK) == 0) write_str(p, "0\n", 0);
	/* Gate Hall magnetic cover deep-sleep wake strictly by cover=on|off */
	snprintf(p, sizeof(p), "%s/Hall.deepslp_wake_en", cfg_gpio_wake_dir);
	if (access(p, W_OK) == 0) write_str(p, cover_enabled() ? "1\n" : "0\n", 0);
}

static int g_led_mode = 0;   /* 0 off, 1 on, 2 blink */
static int led_set(const char *mode) {
	if (!cfg_led_dir[0] || !mode || !*mode) return -1;
	char tp[320], bp[320], mp[320], dop[320], dfp[320], on_val[16];
	snprintf(tp, sizeof(tp), "%s/trigger", cfg_led_dir);
	snprintf(bp, sizeof(bp), "%s/brightness", cfg_led_dir);
	snprintf(mp, sizeof(mp), "%s/max_brightness", cfg_led_dir);
	snprintf(dop, sizeof(dop), "%s/delay_on", cfg_led_dir);
	snprintf(dfp, sizeof(dfp), "%s/delay_off", cfg_led_dir);
	int max_b = 1;
	if (read_int(mp, &max_b) != 0 || max_b < 1) max_b = 1;
	snprintf(on_val, sizeof(on_val), "%d\n", max_b);
	int ok = 0;
	if (!strcmp(mode, "off")) {
		g_led_blinking = 0;
		if (access(tp, W_OK) == 0) write_str(tp, "none\n", 0);
		ok = (write_str(bp, "0\n", 1) == 0);
		if (ok) g_led_mode = 0;
	} else if (!strcmp(mode, "on")) {
		g_led_blinking = 0;
		if (access(tp, W_OK) == 0) write_str(tp, "none\n", 0);
		ok = (write_str(bp, on_val, 1) == 0);
		if (ok) g_led_mode = 1;
	} else if (!strcmp(mode, "blink")) {
		/* Kernel `timer` trigger sets blink_brightness = max_brightness automatically on real sysfs;
		 * avoid overwriting `brightness` with 1/255 when `delay_on` is exposed by the kernel trigger. */
		if (access(tp, W_OK) == 0) ok = (write_str(tp, "timer\n", 0) == 0);
		if (access(dop, W_OK) == 0 && access(dfp, W_OK) == 0) {
			write_str(dop, "350\n", 0);
			write_str(dfp, "350\n", 0);
		} else {
			write_str(bp, on_val, 1);
		}
		g_led_blinking = ok ? 1 : 0;
		if (ok) g_led_mode = 2;
	} else {
		return -1;
	}
	return ok ? 0 : -1;
}
static int accel_read_g(double *gx, double *gy, double *gz) {
	static char xyz_path[128];
	static int probed;
	if (!probed) {
		probed = 1;
		for (int i = 0; i < 16; i++) {
			char p[128];
			snprintf(p, sizeof(p), "/sys/class/input/input%d/xyz", i);
			if (access(p, R_OK) == 0) { snprintf(xyz_path, sizeof(xyz_path), "%s", p); break; }
		}
	}
	if (!xyz_path[0]) return -1;
	char b[96] = "";
	int fd = open(xyz_path, O_RDONLY);
	if (fd < 0) return -1;
	ssize_t n = read(fd, b, sizeof(b) - 1);
	close(fd);
	if (n <= 0) return -1;
	b[n] = 0;
	const char *px = strstr(b, "x:"), *py = strstr(b, "y:"), *pz = strstr(b, "z:");
	if (!px || !py || !pz) return -1;
	*gx = atoi(px + 2) / 16384.0;
	*gy = atoi(py + 2) / 16384.0;
	*gz = atoi(pz + 2) / 16384.0;
	return 0;
}
static int batt_diag_read(long *full, long *design, long *cyc, long *temp) {
	if (!cfg_bat_dir[0]) return -1;
	char p[320];
	int v = 0;
	*full = *design = *cyc = *temp = 0;
	snprintf(p, sizeof(p), "%s/charge_full", cfg_bat_dir);
	if (read_int(p, &v) == 0) *full = v;
	snprintf(p, sizeof(p), "%s/charge_full_design", cfg_bat_dir);
	if (read_int(p, &v) == 0) *design = v;
	snprintf(p, sizeof(p), "%s/battery_cycle", cfg_bat_dir);
	if (read_int(p, &v) == 0) *cyc = v;
	snprintf(p, sizeof(p), "%s/temp", cfg_bat_dir);
	if (read_int(p, &v) == 0) *temp = v;
	return 0;
}

/* A file the shell keeps in the run's folder (CYBERSLATE_RUN_DIR, as the shell's cs_run_dir) */
static const char *run_file(const char *name, char *o, size_t n) {
	const char *d = getenv("CYBERSLATE_RUN_DIR");
	snprintf(o, n, "%s/%s", d && *d ? d : "/tmp/cyberslate", name);
	return o;
}
static void write_battlog(void) {
	if (!cfg_battlog_path[0] || !g_bat_valid) return;
	g_last_battlog_ms = now_ms();
	struct stat st;
	int need_hdr = (stat(cfg_battlog_path, &st) != 0 || st.st_size == 0);
	FILE *f = fopen(cfg_battlog_path, "a");
	if (!f) return;
	if (need_hdr)
		fprintf(f, "# EPOCH CAP%% CHARGE_mAh mA STATUS APP WIFI AUDIO ASLEEP BT LIGHT IDLE_s HOLD (battlog.c)\n");
	char front[32] = "-", awake_b[96] = "", holds[16] = "-", rf[200];
	if (read_str(run_file("front", rf, sizeof(rf)), front, sizeof(front)) <= 0 || !front[0]) snprintf(front, sizeof(front), "-");
	int pid = 0, bt = -1, wifi = 0, audio = 0;
	long touch = 0, idle = -1;
	/* what the shell says of itself (awake.c, publish), while it lives: with no shell, the radio and the players are not known */
	if (read_str(run_file("awake", rf, sizeof(rf)), awake_b, sizeof(awake_b)) > 0 &&
	    sscanf(awake_b, "%d %ld %15s %d %d %d", &pid, &touch, holds, &bt, &wifi, &audio) >= 4 && pid > 0 && kill(pid, 0) == 0) {
		idle = (long)time(NULL) - touch;
		if (idle < 0) idle = 0;
	} else {
		bt = -1, wifi = audio = 0, snprintf(holds, sizeof(holds), "-");
	}
	int ch_c = (!strcmp(g_bat_status, "Charging")) ? 'C' : (!strcmp(g_bat_status, "Full")) ? 'F' : 'D';
	int asleep = (g_state != ST_ACTIVE && g_state != ST_STANDBY) ? 1 : 0;   /* (asleep the radios are off, whatever the shell last said) */
	fprintf(f, "%lld %d %d %d %c %s %d %d %d %d %d %ld %s\n",
	        wall_s(), g_bat_pct, g_bat_charge_uah / 1000, g_bat_ua / 1000,
	        ch_c, front, asleep ? 0 : wifi, audio, asleep, bt, g_fl_raw > 0 ? g_fl_level : 0, idle, holds);
	fclose(f);
}

/* ---- Sleep, wake, suspend & RTC ---------------------------------------------------------------------------------- */
static void enter_wake(const char *reason);
static void deep_sleep(int on);

static int has_shell_subscriber(void) {
	for (int i = 0; i < MAX_CLIENTS; i++)
		if (g_clients[i].fd >= 0 && g_clients[i].shell_sub) return 1;
	return 0;
}

static void finish_enter_sleep(const char *reason) {
	g_prep_deadline = 0;
	/* Save target level (if mid-fade, restore where fade was heading) and cut frontlight immediately */
	g_fl_saved = g_fade_active ? g_fade_to_level : g_fl_level;
	g_fade_active = 0;
	led_set("off");   /* (off in a sleep, blinking or steady: the shell says it again at the wake) */
	fl_fade_raw(0, cfg_fade_ms);

	g_state = ST_SCREENSAVER;
	g_suspend_at = now_ms() + (double)cfg_suspend_delay_ms;
	logf("sleep (%s); saved light=%d, suspend in %d ms (holds=%d)",
	     reason, g_fl_saved, cfg_suspend_delay_ms, suspend_holds_count());
	broadcast("sleep %s", reason);
	if (cfg_sleep_hook[0]) {
		int sync_hook = env_int("CYBERSLATE_POWERD_SLEEP_HOOK_SYNC", 0);
		run_hook(cfg_sleep_hook, sync_hook);
	}
}

static void enter_sleep(const char *reason) {
	if (g_state != ST_ACTIVE && g_state != ST_STANDBY) return;
	if (has_shell_subscriber() && cfg_sleep_prep_ms > 0) {
		g_state = ST_PREPARING;
		snprintf(g_prep_reason, sizeof(g_prep_reason), "%s", reason && *reason ? reason : "cmd");
		g_prep_deadline = now_ms() + (double)cfg_sleep_prep_ms;
		logf("sleep_prepare (%s); waiting up to %d ms for shell sleep_ready", g_prep_reason, cfg_sleep_prep_ms);
		broadcast("sleep_prepare %s", g_prep_reason);
		return;
	}
	finish_enter_sleep(reason);
}

/* ---- Standby ------------------------------------------------------------------------------------------------- */
static void enter_standby(const char *reason) {
	if (g_state != ST_ACTIVE) return;
	g_state = ST_STANDBY;
	g_unstayed_at = g_nstays ? 0 : now_ms();
	logf("standby (%s); stays=%d", reason, g_nstays);
	broadcast("standby %s", reason);
}

static void leave_standby(const char *reason) {
	g_state = ST_ACTIVE;
	if (g_stir_until > 0) g_stir_until = 0, fl_fade_raw(fl_lit_raw(g_fl_level), cfg_fade_ms);   /* (awake: the owner's level) */
	logf("awake (%s) from standby; light=%d", reason, g_fl_level);
	broadcast("awake %s", reason);
}

/* `stir`: in standby the slate was moved, its screen touched or a front button pressed. The light is the owner's
 * level there as awake; at 0 it is lit at 1 for STIR_MS from the last of them, to see the screen by. 1: it is lit
 * for it now. */
static int stir(void) {
	if (g_state != ST_STANDBY) return 0;
	int was = stirred();
	g_stir_until = now_ms() + (double)cfg_stir_ms;
	if (was) return 1;
	if (g_fl_level < 1 && !g_night) logf("stir: moved or touched in standby: the light, at 0, lit at 1 for %d s", cfg_stir_ms / 1000);
	fl_fade_raw(fl_lit_raw(g_fl_level), cfg_fade_ms);
	return 1;
}
static void tick_stir(void) {
	if (g_stir_until <= 0 || (g_state == ST_STANDBY && now_ms() < g_stir_until)) return;
	g_stir_until = 0;
	if (g_state != ST_STANDBY) return;   /* (a sleep has the light already; a wake put it back: leave_standby, enter_wake) */
	if (g_fl_level < 1 && !g_night) logf("stir: still for %d s: the light at the owner's 0 again", cfg_stir_ms / 1000);
	fl_fade_raw(fl_lit_raw(g_fl_level), cfg_fade_ms);
}

static void tick_standby(void) {
	if (g_state != ST_STANDBY) return;
	double t = now_ms();
	if (g_nstays) { g_unstayed_at = 0; return; }
	if (g_unstayed_at <= 0) g_unstayed_at = t;
	if (t - g_unstayed_at >= (double)cfg_standby_sleep_ms) enter_sleep("standby");
}

static void enter_wake(const char *reason) {
	if (g_state == ST_ACTIVE) return;
	if (g_state == ST_STANDBY) { leave_standby(reason); return; }
	if (g_state == ST_PREPARING) {
		g_state = ST_ACTIVE;
		g_prep_deadline = 0;
		g_stir_until = 0;
		fl_fade_raw(fl_lit_raw(g_fl_level), cfg_fade_ms);   /* (a standby's light lit for a move: the owner's level again) */
		logf("wake (%s) cancelled sleep_prepare", reason);
		broadcast("wake %s", reason);
		return;
	}
	if (g_resume_wait) broadcast("resumed %lld", g_resumed_s);   /* (the suspend this wake ends: told now that it is one) */
	g_resume_wait = 0, g_strays = 0, g_pmic_stray_at = 0, g_put_off = 0;
	deep_sleep(0);
	g_state = ST_ACTIVE;
	g_suspend_at = 0;
	g_rtc_target = 0;   /* (a client sets its wake at each readyToSuspend: an old one must not outlive this sleep) */
	g_batt_watch = 0;
	int restore = g_fl_saved >= 0 ? g_fl_saved : g_fl_level;
	g_fl_saved = -1;
	g_fl_level = restore;
	int rraw = fl_lit_raw(restore);
	fl_fade_raw(rraw, cfg_fade_ms);
	logf("wake (%s); restored light=%d (raw=%d)", reason, restore, rraw);
	broadcast("wake %s", reason);
}

/* The RTC's clock (the alarm is compared with it, not with the system's, which NTP may have stepped since) */
static long long rtc_now(long long wall) {   /* (wall: the system's now, the answer when the RTC can't be read) */
	char p[300], b[32];
	snprintf(p, sizeof(p), "%s/since_epoch", cfg_rtc_dir);
	if (cfg_rtc_dir[0] && read_str(p, b, sizeof(b)) > 0) {
		long long v = atoll(b);
		if (v > 0) return v;
	}
	return wall;
}

/* Seconds to the battery's next look while suspended (0: none: on the charger, or switched off) */
static int batt_watch_s(void) {
	if (cfg_batt_watch_s >= 0) return cfg_batt_watch_s;
	if (g_chg_online == 1 || !g_bat_valid) return 0;
	if (g_bat_pct <= 10) return 30 * 60;
	if (g_bat_pct <= 20) return 2 * 3600;
	return 6 * 3600;
}

/* The suspend's alarm: the client's wake or the battery watch, whichever is first */
static void arm_rtc_wakealarm(void) {
	g_rtc_armed = 0;
	if (!cfg_rtc_dir[0]) return;
	long long wall = wall_s(), rtc = rtc_now(wall), at = 0;
	if (g_rtc_target > 0 && g_rtc_target <= wall) {
		logf("rtc target %lld is %lld s past: dropped", g_rtc_target, wall - g_rtc_target);
		g_rtc_target = 0;
	}
	if (g_rtc_target > 0) at = g_rtc_target - wall + rtc;
	int watch = batt_watch_s();
	if (watch > 0 && (at == 0 || rtc + watch < at)) at = rtc + watch;
	char p[300], val[48];
	snprintf(p, sizeof(p), "%s/wakealarm", cfg_rtc_dir);
	/* Kernel RTC interface requires clearing existing alarm with "0" before programming the next epoch */
	write_str(p, "0\n", 1);
	if (at <= 0) return;
	snprintf(val, sizeof(val), "%lld\n", at);
	if (write_str(p, val, 1) == 0) {
		g_rtc_armed = at;
		logf("armed rtc wakealarm=%lld (in %lld s%s)", at, at - rtc, g_rtc_target > 0 && at == g_rtc_target - wall + rtc ? "" : ", battery watch");
	} else {
		logf("failed to arm rtc wakealarm %s: %s", p, strerror(errno));
	}
}

/* Did the alarm armed for this suspend go off? The kernel shows a pending alarm's time and nothing once it fired. */
static int rtc_alarm_fired(void) {
	if (g_rtc_armed <= 0) return 0;
	char p[300], b[32] = "";
	snprintf(p, sizeof(p), "%s/wakealarm", cfg_rtc_dir);
	if (read_str(p, b, sizeof(b)) <= 0) return 1;
	long long v = atoll(b);
	return v <= 0 || v <= rtc_now(wall_s()) + 1;
}

static void poll_battery(void);

/* The suspend to come is a sleep (ON) or the kernel is as it runs (0): /sys/power/state-extended, the Kobo kernel's
 * gSleep_Mode_Suspend, which its drivers read as they suspend. Set, the touchscreen and the accelerometer are no
 * wake sources and the keys are by their deepslp_wake_en (sync_gpio_wake_en); unset, all of them end the suspend.
 * The stock software sets it some seconds before the suspend and clears it after: so here, at readyToSuspend and
 * at every way out of one. */
static void deep_sleep(int on) {
	if (!cfg_state_ext[0] || on == g_deep) return;
	if (write_str(cfg_state_ext, on ? "1\n" : "0\n", strncmp(cfg_state_ext, "/sys/", 5) != 0) == 0) g_deep = on;
	else if (g_deep != -2) g_deep = -2, logf("can't write %s: %s: a suspend is a nap, which a touch ends", cfg_state_ext, strerror(errno));
}

/* The interrupt that ended the suspend, and its name in the kernel's table ("": not known); -1: not said */
static int wake_irq(char *name, size_t n) {
	char b[32] = "", line[320];
	name[0] = 0;
	if (!cfg_wake_irq[0] || read_str(cfg_wake_irq, b, sizeof(b)) <= 0) return -1;
	int irq = atoi(b);
	FILE *f = irq > 0 && cfg_interrupts[0] ? fopen(cfg_interrupts, "r") : NULL;
	while (f && fgets(line, sizeof(line), f)) {
		char *c = strchr(line, ':'), *end;
		if (!c || strtol(line, &end, 10) != irq || end != c) continue;
		line[strcspn(line, "\r\n")] = 0;
		char *w = strrchr(line, ' ');
		snprintf(name, n, "%s", w ? w + 1 : "");
		break;
	}
	if (f) fclose(f);
	return irq > 0 ? irq : -1;
}

/* An event of the power button, the cover or the kernel waits unread: it is read before the slate suspends, so that
 * a press made in the suspend's last moments is the wake and not a press found stale at the next resume */
static int input_waits(void) {
	fd_set r;
	int max = -1, fds[4] = {g_key_fd, g_hall_key_fd, g_nl_fd, g_upipe_fd};
	FD_ZERO(&r);
	for (int i = 0; i < 4; i++)
		if (fds[i] >= 0) { FD_SET(fds[i], &r); if (fds[i] > max) max = fds[i]; }
	struct timeval tv = {0, 0};
	return max >= 0 && select(max + 1, &r, NULL, NULL, &tv) > 0;
}

static void begin_ready_to_suspend(void) {
	if (g_state != ST_SCREENSAVER || suspend_holds_count() > 0) return;
	deep_sleep(1);
	g_state = ST_READY_TO_SUSPEND;
	g_suspend_at = now_ms() + (double)cfg_rts_grace_ms;
	logf("readyToSuspend (grace %d ms before mem)", cfg_rts_grace_ms);
	broadcast("readyToSuspend");
}

static void do_suspend(void) {
	if (g_state != ST_READY_TO_SUSPEND) return;
	if (suspend_holds_count() > 0) {   /* (held in the countdown: back a step, and the countdown again when the hold goes) */
		deep_sleep(0);
		g_state = ST_SCREENSAVER;
		g_suspend_at = 0;
		g_resume_wait = 0;
		return;
	}
	/* the power button is down: its release, or its hold, is the wake (a few seconds at most, should a release
	 * ever go unread) */
	if (g_key_down && !g_key_eaten && now_ms() - g_key_down_ms < 3000.0) return;

	/* (the loop reads it, and is here again if it was no wake; a few times at most, so that nothing that keeps
	 * saying something to the daemon can keep the slate from suspending) */
	if (input_waits() && g_put_off < 4) { g_put_off++; return; }
	/* a client's alarm come due while a resume waited for a press, or the battery was looked at: it is that wake */
	long long late = (g_resume_wait || g_batt_watch) && g_rtc_target > 0 ? wall_s() - g_rtc_target : -100;
	if (late >= -2 && late <= 10) {   /* (… or is due within seconds: too soon for the RTC to be set to) */
		logf("the client's alarm is due (%lld s ago), in the wait after a resume: staying in screenSaver", late);
		if (g_resume_wait) broadcast("resumed %lld", g_resumed_s);
		g_rtc_target = 0, g_resume_wait = 0, g_batt_watch = 0;
		deep_sleep(0);
		g_state = ST_SCREENSAVER;
		g_suspend_at = now_ms() + (double)cfg_suspend_delay_ms;
		broadcast("rtc_wake");
		return;
	}
	deep_sleep(1);
	sync_gpio_wake_en();
	write_battlog();
	arm_rtc_wakealarm();
	sync();
	if (input_waits() && g_put_off < 4) { g_put_off++; return; }   /* (… and what came while that was written) */
	g_put_off = 0;
	if (g_resume_wait) {
		g_strays++;
		logf("no press of the power button in the %d ms after the resume: something else woke it (the screen touched, "
		     "the slate lifted); asleep again (%d in a row)", cfg_wake_press_ms, g_strays);
	}

	int chg_before = g_chg_online, was_closed = g_cover_closed;
	long long t0 = wall_s();
	g_state = ST_SUSPENDED;
	logf("entering suspend (%s, rtc=%lld)", cfg_power_state, g_rtc_target);
	/* (the battery watch's way back, and the way back from a resume that was no wake: told once, at the sleep) */
	if (!g_batt_watch && !g_resume_wait) broadcast("suspending mem");
	g_batt_watch = 0, g_resume_wait = 0;

	/* Real /sys/power/state blocks until resume; test mock file returns immediately */
	int create_ok = strncmp(cfg_power_state, "/sys/", 5) != 0;
	int rc = write_str(cfg_power_state, "mem\n", create_ok);
	int err = errno;
	long long slept_s = wall_s() - t0;
	if (slept_s < 0) slept_s = 0;
	deep_sleep(0);
	errno = err;

	if (rc != 0) {
		int retry = (errno == EBUSY) ? cfg_ebusy_retry_ms : cfg_suspend_delay_ms;
		logf("suspend write to %s failed: %s (retrying in %d ms)", cfg_power_state, strerror(errno), retry);
		g_state = ST_READY_TO_SUSPEND;
		g_suspend_at = now_ms() + (double)retry;
		return;
	}

	/* Refresh hardware state right after resume before broadcasting so subscribers see fresh battery/charger */
	g_cover_closed = read_hall_closed();
	poll_battery();

	long long now_w = wall_s();
	int alarm = rtc_alarm_fired();
	int client_due = alarm && g_rtc_target > 0 && now_w >= g_rtc_target - 2;
	g_rtc_armed = 0;
	if (alarm && !client_due) {
		/* The battery watch: nobody is told and nothing is lit. poll_battery above was the first reading; the
		 * loop takes the second (two in a row shut down), then do_suspend again. A press meanwhile wakes. */
		logf("resumed after %lld s: battery watch (%d%%, %d mV); asleep again after one more reading",
		     slept_s, g_bat_pct, g_bat_uv / 1000);
		g_batt_watch = 1;
		g_state = ST_READY_TO_SUSPEND;
		g_suspend_at = now_ms() + (double)cfg_poll_ms + 500.0;
		return;
	}

	int charger = chg_before >= 0 && g_chg_online >= 0 && chg_before != g_chg_online;
	int cover = g_cover_closed && cover_enabled();
	char by[64] = "", irqn[40];
	int irq = wake_irq(irqn, sizeof(irqn));
	if (irq > 0) snprintf(by, sizeof(by), " (interrupt %d%s%s)", irq, irqn[0] ? " " : "", irqn);
	if (cover_enabled() && was_closed && !g_cover_closed && !client_due) {
		/* (the cover opened while it was suspended, where the cover is switched on: its event, if one follows, finds
		 * the cover as it is and says nothing, so the wake is here) */
		logf("resumed from suspend after %lld s%s: the cover opened", slept_s, by);
		broadcast("resumed %lld", slept_s);
		broadcast("cover opened");
		enter_wake("cover");
		return;
	}
	if (!client_due && !charger && !cover && !env_int("CYBERSLATE_POWERD_STAY_SS_ON_RESUME", 0)) {
		/* Nothing known woke it. Asleep, the power button alone wakes the slate (docs/device-contract.md), and its
		 * press's event comes after the resume: that is the wake (handle_powerkey_short). With none in WAKE_PRESS_MS
		 * it was something else the kernel resumes for (the screen touched, the slate lifted), and the slate
		 * suspends again: nobody is told and nothing is lit. */
		g_resume_wait = 1, g_resumed_s = slept_s;
		g_state = ST_READY_TO_SUSPEND;
		g_suspend_at = now_ms() + (double)cfg_wake_press_ms;
		/* The button's interrupt is the power chip's. Resumed by it twice within AGAIN_S with no press read, the
		 * second is taken for the button all the same: a press whose event is lost must not leave the slate
		 * unable to wake. (The chip's other interrupts, the alarm and the charger, are told apart above.) */
		int pmic = strstr(irqn, "bd71828") != NULL;
		if (pmic && g_pmic_stray_at > 0 && now_w >= g_pmic_stray_at && now_w - g_pmic_stray_at <= AGAIN_S) {
			logf("resumed after %lld s%s: by the power chip again within %d s, no press read the first time: taken for the power button",
			     slept_s, by, AGAIN_S);
			g_wake_press_until = now_ms() + (double)cfg_wake_press_ms;
			enter_wake("powerkey");
			return;
		}
		g_pmic_stray_at = pmic ? now_w : 0;
		logf("resumed after %lld s%s by no alarm, charger or cover: a wake if the power button's press follows within %d ms",
		     slept_s, by, cfg_wake_press_ms);
		return;
	}

	logf("resumed from suspend after %lld s%s", slept_s, by);
	broadcast("resumed %lld", slept_s);

	if (client_due) {
		logf("resume source: rtc alarm (target=%lld now=%lld); staying in screenSaver", g_rtc_target, now_w);
		g_rtc_target = 0;
		g_state = ST_SCREENSAVER;
		g_suspend_at = now_ms() + (double)cfg_suspend_delay_ms;
		broadcast("rtc_wake");
		return;
	}

	if (charger) {
		logf("resume source: charger %s; staying in screenSaver", g_chg_online ? "connected" : "disconnected");
		g_state = ST_SCREENSAVER;
		g_suspend_at = now_ms() + (double)cfg_suspend_delay_ms;
		if (g_chg_online) broadcast("charger_wake");
		return;
	}

	if (cover) logf("resume while cover still closed; staying in screenSaver");
	g_state = ST_SCREENSAVER;   /* (the cover still closed, or a test's CYBERSLATE_POWERD_STAY_SS_ON_RESUME) */
	g_suspend_at = now_ms() + (double)cfg_suspend_delay_ms;
}

/* ---- Battery & critical shutdown --------------------------------------------------------------------------------- */
static void poll_battery(void) {
	g_last_bat_ms = now_ms();
	char p[320], st[32] = "Unknown";
	int pct = -1, uv = 0, ua = 0, chg = -1;

	snprintf(p, sizeof(p), "%s/capacity", cfg_bat_dir);
	int got_pct = (read_int(p, &pct) == 0);
	snprintf(p, sizeof(p), "%s/voltage_now", cfg_bat_dir);
	int got_uv = (read_int(p, &uv) == 0);
	if (got_uv && uv > 0 && uv < 10000) uv *= 1000;   /* normalize mV -> uV if mock uses mV */
	snprintf(p, sizeof(p), "%s/current_now", cfg_bat_dir);
	read_int(p, &ua);
	snprintf(p, sizeof(p), "%s/charge_now", cfg_bat_dir);
	read_int(p, &g_bat_charge_uah);
	snprintf(p, sizeof(p), "%s/status", cfg_bat_dir);
	read_str(p, st, sizeof(st));
	if (cfg_ac_online[0] && read_int(cfg_ac_online, &chg) == 0) chg = chg ? 1 : 0;
	else chg = (!strcmp(st, "Charging") || !strcmp(st, "Full")) ? 1 : 0;

	if (!got_pct && !got_uv) return;
	g_bat_valid = 1;

	int chg_changed = (g_chg_online >= 0 && chg != g_chg_online);
	int bat_changed = (pct != g_bat_pct || chg != g_chg_online || strcmp(st, g_bat_status) != 0);

	g_bat_pct = pct;
	g_bat_uv = uv;
	g_bat_ua = ua;
	g_chg_online = chg;
	snprintf(g_bat_status, sizeof(g_bat_status), "%s", st);

	if (chg_changed) {
		g_pmic_stray_at = 0;   /* (the power chip's interrupts around a plug are the charger's, not the button's) */
		logf("charger %s", chg ? "plugged" : "unplugged");
		broadcast("charger %d", chg);
	}
	if (bat_changed) {
		broadcast("battery %d %d %d %d %s", g_bat_pct, g_bat_uv / 1000, g_bat_ua / 1000, g_chg_online, g_bat_status);
	}

	/* Critical-battery protection: discharging AND (capacity <= crit_pct OR voltage <= crit_uv) twice in a row */
	int is_crit = (g_chg_online == 0) &&
	              ((got_pct && g_bat_pct <= cfg_crit_pct) || (got_uv && g_bat_uv > 0 && g_bat_uv <= cfg_crit_uv));
	if (is_crit) {
		g_crit_hits++;
		logf("CRITICAL BATTERY reading %d/2: %d%% %d mV (discharging)", g_crit_hits, g_bat_pct, g_bat_uv / 1000);
		if (g_crit_hits >= 2 && !g_crit_triggered) {
			g_crit_triggered = 1;
			logf("CRITICAL BATTERY confirmed (%d%%, %d mV): shutting down", g_bat_pct, g_bat_uv / 1000);
			broadcast("critbatt %d %d", g_bat_pct, g_bat_uv / 1000);
			g_fade_active = 0;
			fl_write_raw(0);   /* (the one change of the light that is no fade: the slate is about to power off) */
			if (cfg_crit_hook[0]) run_hook(cfg_crit_hook, 1);
			sync();
			if (cfg_poweroff_cmd[0]) run_hook(cfg_poweroff_cmd, 1);
		}
	} else {
		if (g_crit_hits > 0) logf("battery recovered or charging (%d%%, %d mV, chg=%d): cleared critical counter",
		                          g_bat_pct, g_bat_uv / 1000, g_chg_online);
		g_crit_hits = 0;
	}
}

/* ---- Turned off, restarted --------------------------------------------------------------------------------------- */
static const char *down_name(void) { return g_down == 1 ? "poweroff" : "reboot"; }

/* `poweroff`, `reboot`: whoever listens is told, and the light fades out; its command is tick_down's, after that.
 * Asked again meanwhile, it is the one already under way. */
static void power_down(int off) {
	if (g_down) return;
	g_down = off ? 1 : 2;
	g_down_at = now_ms() + (double)(g_fl_raw > 0 && cfg_fade_ms > 0 ? cfg_fade_ms : 0);
	logf("%s asked (state=%s): told, the light out", down_name(), STATE_NAMES[g_state]);
	broadcast("%s", down_name());
	fl_fade_raw(0, cfg_fade_ms);
}

/* The light is out: what is written is synced and the slate's own way down is run, the script the shell runs when
 * there is no daemon to ask (src/boot/startup.c: it stops the shell and the daemons, this one too, and then powers
 * off or restarts); with no script, the kernel's command. */
static void tick_down(void) {
	if (!g_down || g_down_at <= 0 || now_ms() < g_down_at) return;
	g_down_at = 0;
	g_fade_active = 0;
	if (g_fl_raw != 0) fl_write_raw(0);
	sync();
	char cmd[640];
	if (access(cfg_startup_sh, R_OK) == 0) snprintf(cmd, sizeof(cmd), "sh '%s' %s", cfg_startup_sh, down_name());
	else snprintf(cmd, sizeof(cmd), "%s", g_down == 1 ? cfg_poweroff_cmd : cfg_reboot_cmd);
	g_down_pid = run_detached(cmd);
	if (g_down_pid > 0) {
		logf("%s: %s (pid %d)", down_name(), cmd, (int)g_down_pid);
		return;
	}
	logf("%s: can't run %s: %s", down_name(), cmd, strerror(errno));
	g_down_pid = 0, g_down = 0;
	if (light_live()) fl_fade_raw(fl_lit_raw(g_fl_level), cfg_fade_ms);
}

/* Its command ended and this daemon still runs. Ended well, the kernel is taking the slate down: nothing more. Failed,
 * the slate is up: lit again, and it can be asked again. */
static void down_ended(int st) {
	g_down_pid = 0;
	if (WIFEXITED(st) && WEXITSTATUS(st) == 0) return;
	logf("%s: its command failed (%s %d): the slate is still up", down_name(),
	     WIFEXITED(st) ? "exit" : "signal", WIFEXITED(st) ? WEXITSTATUS(st) : WTERMSIG(st));
	g_down = 0;
	if (light_live()) fl_fade_raw(fl_lit_raw(g_fl_level), cfg_fade_ms);
}

/* ---- Power button & cover event handlers ------------------------------------------------------------------------- */
static void handle_powerkey_short(const char *src) {
	if (g_state == ST_ACTIVE && (g_key_eaten || now_ms() < g_wake_press_until)) {   /* (one press, told by more than one of its sources) */
		g_wake_press_until = 0;
		logf("powerkey short (%s): the press that woke it, nothing more", src);
		return;
	}
	logf("powerkey short (%s, state=%s%s)", src, STATE_NAMES[g_state], g_resume_wait ? ", after a resume: the wake" : "");
	broadcast("powerkey");
	/* Asleep, the press is the wake. Awake or in standby, what it means is the shell's to say; with no shell
	 * listening the daemon is the way back: awake to a sleep, standby to awake. */
	if (g_state != ST_ACTIVE && g_state != ST_STANDBY) {
		if (g_resume_wait) g_wake_press_until = now_ms() + (double)cfg_wake_press_ms;
		enter_wake("powerkey");
	}
	else if (has_shell_subscriber()) return;
	else if (g_state == ST_STANDBY) enter_wake("powerkey");
	else enter_sleep("powerkey");
}

/* held: asleep it is the wake, as a press is; awake or in standby the shell is told (its power pop-up) */
static void handle_powerkey_hold(const char *src) {
	if (g_state == ST_ACTIVE && g_key_eaten) {   /* (the press that woke it, still down: no pop-up) */
		logf("powerkey hold (%s): the press that woke it, held on: nothing more", src);
		return;
	}
	logf("powerkey hold (%s, state=%s)", src, STATE_NAMES[g_state]);
	if (g_state != ST_ACTIVE && g_state != ST_STANDBY) { enter_wake("powerkey"); return; }
	broadcast("powerhold");
}

static void handle_cover(int closed) {
	if (closed == g_cover_closed) return;
	g_cover_closed = closed;
	logf("cover %s (enabled=%d)", closed ? "closed" : "opened", cover_enabled());
	broadcast("cover %s", closed ? "closed" : "opened");
	if (!cover_enabled()) return;
	if (closed && (g_state == ST_ACTIVE || g_state == ST_STANDBY)) enter_sleep("cover");
	else if (!closed && g_state != ST_ACTIVE && g_state != ST_STANDBY) enter_wake("cover");
}

/* ---- Power key evdev reader -------------------------------------------------------------------------------------- */
static void handle_key_fd(void) {
	ssize_t n = read(g_key_fd, g_key_buf + g_key_carry, sizeof(g_key_buf) - g_key_carry);
	if (n <= 0) {
		if (n == 0 || (errno != EINTR && errno != EAGAIN)) {
			close(g_key_fd);
			g_key_fd = -1;
		}
		return;
	}
	size_t total = g_key_carry + (size_t)n;
	size_t cnt = total / sizeof(KeyEv);
	size_t rem = total % sizeof(KeyEv);
	double t = now_ms();

	for (size_t i = 0; i < cnt; i++) {
		KeyEv ev;
		memcpy(&ev, g_key_buf + i * sizeof(KeyEv), sizeof(KeyEv));
		if (ev.type != EV_KEY || ev.code != KEY_POWER) continue;
		if (g_resume_wait && (ev.value == 1 || ev.value == 0)) {
			/* the press that resumed it: the wake at once, at whichever of its two events is the first to be read
			 * (the press itself may have gone by while the slate was suspended); what is left of it is nothing */
			g_key_down = g_key_eaten = ev.value == 1;
			handle_powerkey_short("evdev");
			continue;
		}
		if (ev.value == 1) {
			g_key_down = 1, g_key_eaten = 0;
			g_key_down_ms = t;
			g_key_hold_fired = 0;
		} else if (ev.value == 0 && g_key_down && g_key_eaten) {
			g_key_down = g_key_eaten = 0;
			/* (the power chip's own word of that press comes at its release; with no such word here, the next
			 * press is a press at once) */
			g_wake_press_until = g_seen_pmic_uevent ? t + 400.0 : 0;
		} else if (ev.value == 0 && g_key_down) {
			g_key_down = 0;
			if (g_key_hold_fired) broadcast("powerup");   /* (let go after a hold: the shell's pop-up stops counting) */
			else {
				/* Deduplicate against BD71828 PMIC uevents (which own short vs mid push on Rossini) */
				if (!g_seen_pmic_uevent || (t - g_last_pmic_pwr_ms > 400.0)) {
					g_last_evdev_pwr_ms = t;
					handle_powerkey_short("evdev");
				}
			}
		}
	}
	if (rem > 0) memmove(g_key_buf, g_key_buf + cnt * sizeof(KeyEv), rem);
	g_key_carry = rem;
}

static void handle_hall_key_fd(void) {
	KeyEv ev[16];
	ssize_t n = read(g_hall_key_fd, ev, sizeof(ev));
	if (n <= 0) return;
	size_t cnt = (size_t)n / sizeof(KeyEv);
	for (size_t i = 0; i < cnt; i++) {
		/* Kobo gpio-keys magnetic cover: EV_KEY code 35 (KEY_H), value 1 = closed, 0 = opened */
		if (ev[i].type == EV_KEY && ev[i].code == 35) handle_cover(ev[i].value != 0);
	}
}

static void tick_key_hold(void) {
	if (!g_key_down || g_key_hold_fired || g_key_eaten) return;
	if (g_seen_pmic_uevent) return;   /* BD71828 reports real hold via mid_push uevent */
	if (now_ms() - g_key_down_ms >= (double)cfg_hold_ms) {
		g_key_hold_fired = 1;
		g_last_evdev_pwr_ms = now_ms();
		handle_powerkey_hold("evdev");
	}
}

/* ---- Uevent parser (Linux NETLINK_KOBJECT_UEVENT + test pipe) ---------------------------------------------------- */
static void dispatch_uevent(const char *action, const char *devpath, const char *subsys,
                            const char *driver, const char *hallsensor, const char *pwron) {
	if (hallsensor && *hallsensor) {
		if (!strcmp(hallsensor, "closed")) handle_cover(1);
		else if (!strcmp(hallsensor, "opened")) handle_cover(0);
		return;
	}
	if (pwron && *pwron) {
		g_seen_pmic_uevent = 1;
		g_last_pmic_pwr_ms = now_ms();
		if (!strcmp(pwron, "short")) handle_powerkey_short("pmic-uevent");
		else if (!strcmp(pwron, "mid") || !strcmp(pwron, "hold")) handle_powerkey_hold("pmic-uevent");
		return;
	}
	int is_pmic = (devpath && (strstr(devpath, "1-004b") || strstr(devpath, "bd71828"))) ||
	              (driver && strstr(driver, "bd71828"));
	int is_hall_dev = (devpath && strstr(devpath, "hall")) || (driver && strstr(driver, "hall"));
	if (is_pmic && !is_hall_dev && action && *action) {
		if (!strcmp(action, "online")) {
			g_seen_pmic_uevent = 1;
			double t = now_ms();
			if (t - g_last_evdev_pwr_ms > 400.0) {
				g_last_pmic_pwr_ms = t;
				handle_powerkey_short("bd71828-short");
			}
			return;
		}
		if (!strcmp(action, "offline")) {
			g_seen_pmic_uevent = 1;
			g_last_pmic_pwr_ms = now_ms();
			handle_powerkey_hold("bd71828-mid");
			return;
		}
	}
	if ((subsys && !strcmp(subsys, "power_supply")) ||
	    (devpath && strstr(devpath, "bd71827-power"))) {
		poll_battery();
	}
}

#ifdef __linux__
static void handle_netlink(void) {
	char buf[4096];
	ssize_t n = recv(g_nl_fd, buf, sizeof(buf) - 1, 0);
	if (n <= 0) return;
	buf[n] = 0;

	const char *action = NULL, *devpath = NULL, *subsys = NULL, *driver = NULL, *hall = NULL;
	ssize_t pos = 0;
	while (pos < n) {
		const char *s = buf + pos;
		size_t l = strlen(s);
		if (!strncmp(s, "ACTION=", 7)) action = s + 7;
		else if (!strncmp(s, "DEVPATH=", 8)) devpath = s + 8;
		else if (!strncmp(s, "SUBSYSTEM=", 10)) subsys = s + 10;
		else if (!strncmp(s, "DRIVER=", 7)) driver = s + 7;
		else if (!strncmp(s, "HALLSENSOR=", 11)) hall = s + 11;
		pos += (ssize_t)l + 1;
	}
	dispatch_uevent(action, devpath, subsys, driver, hall, NULL);
}
#endif

static void handle_uevent_pipe(void) {
	ssize_t n = read(g_upipe_fd, g_upipe_buf + g_upipe_len, sizeof(g_upipe_buf) - 1 - g_upipe_len);
	if (n <= 0) {
		if (n == 0 || (errno != EINTR && errno != EAGAIN)) {
			close(g_upipe_fd);
			g_upipe_fd = -1;
		}
		return;
	}
	g_upipe_len += (size_t)n;
	g_upipe_buf[g_upipe_len] = 0;

	char *start = g_upipe_buf, *nl;
	while ((nl = strchr(start, '\n')) != NULL) {
		*nl = 0;
		if (nl > start && nl[-1] == '\r') nl[-1] = 0;
		/* Single-line event format for tests: "KEY=VAL KEY2=VAL2 ..." */
		char action[32] = "", devpath[128] = "", subsys[64] = "", driver[64] = "", hall[32] = "", pwron[32] = "";
		char *save = NULL;
		for (char *tok = strtok_r(start, " \t", &save); tok; tok = strtok_r(NULL, " \t", &save)) {
			if (!strncmp(tok, "ACTION=", 7)) snprintf(action, sizeof(action), "%s", tok + 7);
			else if (!strncmp(tok, "DEVPATH=", 8)) snprintf(devpath, sizeof(devpath), "%s", tok + 8);
			else if (!strncmp(tok, "SUBSYSTEM=", 10)) snprintf(subsys, sizeof(subsys), "%s", tok + 10);
			else if (!strncmp(tok, "DRIVER=", 7)) snprintf(driver, sizeof(driver), "%s", tok + 7);
			else if (!strncmp(tok, "HALLSENSOR=", 11)) snprintf(hall, sizeof(hall), "%s", tok + 11);
			else if (!strncmp(tok, "PWRON=", 6)) snprintf(pwron, sizeof(pwron), "%s", tok + 6);
		}
		dispatch_uevent(action[0] ? action : NULL, devpath[0] ? devpath : NULL,
		                subsys[0] ? subsys : NULL, driver[0] ? driver : NULL,
		                hall[0] ? hall : NULL, pwron[0] ? pwron : NULL);
		start = nl + 1;
	}
	size_t rem = strlen(start);
	if (rem > 0) memmove(g_upipe_buf, start, rem);
	g_upipe_len = rem;
}

/* ---- Control socket command handler ------------------------------------------------------------------------------ */
static void handle_cmd(Client *c, char *line) {
	while (*line && isspace((unsigned char)*line)) line++;
	size_t l = strlen(line);
	while (l > 0 && isspace((unsigned char)line[l - 1])) line[--l] = 0;
	if (!*line) return;

	char out[512];
	if (!strcmp(line, "ping")) {
		send_all(c->fd, "ok pong\n");
	} else if (!strcmp(line, "state")) {
		snprintf(out, sizeof(out), "ok %s\n", STATE_NAMES[g_state]);
		send_all(c->fd, out);
	} else if (!strcmp(line, "status")) {
		snprintf(out, sizeof(out),
		         "ok state=%s light=%d raw=%d max=%d bat=%d mv=%d ma=%d chg=%d status=%s cover=%s holds=%d rtc=%lld stays=%d mode=%s\n",
		         STATE_NAMES[g_state], g_fl_level, g_fl_raw, FL_MAX_LEVEL,
		         g_bat_pct, g_bat_uv / 1000, g_bat_ua / 1000, g_chg_online < 0 ? 0 : g_chg_online,
		         g_bat_status, g_cover_closed ? "closed" : "open", g_nholds, g_rtc_target, g_nstays, mode_name(g_state));
		send_all(c->fd, out);
	} else if (!strcmp(line, "light get")) {
		snprintf(out, sizeof(out), "ok %d %d %d\n", g_fl_level, FL_MAX_LEVEL, g_fl_raw);
		send_all(c->fd, out);
	} else if (!strncmp(line, "light set ", 10)) {
		int lv = atoi(line + 10);
		if (cfg_fade_ms > 0) fl_start_fade(lv, cfg_fade_ms);
		else fl_set_level(lv, 0);
		snprintf(out, sizeof(out), "ok %d %d\n", g_fl_level, g_fl_raw);
		send_all(c->fd, out);
	} else if (!strncmp(line, "light fade ", 11)) {
		int lv = 0, ms = 1000;
		if (sscanf(line + 11, "%d %d", &lv, &ms) >= 1) {
			if (ms <= 0) ms = cfg_fade_ms;   /* (no time of its own: the daemon's, never a snap) */
			fl_start_fade(lv, ms);
			snprintf(out, sizeof(out), "ok fading %d %d\n", g_fl_level, ms);
			send_all(c->fd, out);
		} else {
			send_all(c->fd, "err usage: light fade LEVEL [MS]\n");
		}
	} else if (!strncmp(line, "light pulse ", 12)) {
		const char *arg = line + 12;
		int on = (!strcmp(arg, "1") || !strcmp(arg, "on"));
		led_set(on ? "blink" : "off");
		snprintf(out, sizeof(out), "ok pulse %d\n", g_led_blinking);
		send_all(c->fd, out);
	} else if (!strcmp(line, "stir")) {   /* the shell: in standby the slate was moved, touched, a front button pressed */
		send_all(c->fd, stir() ? "ok lit\n" : "ok\n");
	} else if (!strcmp(line, "warmth get")) {
		snprintf(out, sizeof(out), "ok %d %d %d\n", g_warm_level, g_warm_max, g_warm_ref);
		send_all(c->fd, out);
	} else if (!strncmp(line, "night ", 6)) {   /* `night on [WARMTH]` | `night off`: the shell's clock says */
		int on = !strncmp(line + 6, "on", 2), w = -1;
		if (on && line[8] == ' ') w = atoi(line + 9);
		if (on != g_night || w != g_night_warm) {
			g_night = on, g_night_warm = on ? w : -1;
			logf("night %s%s", on ? "on" : "off", on && w >= 0 ? ", its own warmth" : "");
			warm_apply();
			if (light_live()) fl_fade_raw(fl_lit_raw(g_fl_level), cfg_fade_ms);
		}
		send_all(c->fd, "ok\n");
	} else if (!strcmp(line, "warmth ref on") || !strcmp(line, "warmth ref off")) {
		g_warm_ref = !strcmp(line + 11, "on");
		send_all(c->fd, warm_apply() == 0 ? "ok\n" : "err unsupported\n");
	} else if (!strncmp(line, "warmth set ", 11)) {
		int lv = atoi(line + 11);
		if (warm_set_level(lv) == 0) {
			snprintf(out, sizeof(out), "ok %d %d\n", g_warm_level, g_warm_max);
			send_all(c->fd, out);
		} else {
			send_all(c->fd, "err unsupported\n");
		}
	} else if (!strncmp(line, "hold-conn ", 10)) {
		if (hold_add(line + 10, c->fd) == 0) send_all(c->fd, "ok held\n");
		else send_all(c->fd, "err holds full\n");
	} else if (!strncmp(line, "hold ", 5)) {
		if (hold_add(line + 5, -1) == 0) send_all(c->fd, "ok held\n");
		else send_all(c->fd, "err holds full\n");
	} else if (!strncmp(line, "unhold ", 7)) {
		if (hold_del(line + 7) == 0) {
			send_all(c->fd, "ok unheld\n");
			if (g_state == ST_SCREENSAVER && suspend_holds_count() == 0)
				g_suspend_at = now_ms() + (double)cfg_suspend_delay_ms;
		} else {
			send_all(c->fd, "ok not-held\n");
		}
	} else if (!strcmp(line, "holds")) {
		int k = snprintf(out, sizeof(out), "ok");
		for (int i = 0; i < g_nholds && k < (int)sizeof(out) - 64; i++)
			k += snprintf(out + k, sizeof(out) - (size_t)k, " %s", g_holds[i].name);
		snprintf(out + k, sizeof(out) - (size_t)k, "\n");
		send_all(c->fd, out);
	} else if (!strncmp(line, "stay-set", 8) && (line[8] == 0 || line[8] == ' ')) {   /* the whole list, as the shell sees it now */
		g_nstays = 0;
		char *save = NULL;
		for (char *tok = strtok_r(line + 8, " \t", &save); tok; tok = strtok_r(NULL, " \t", &save)) stay_add(tok);
		snprintf(out, sizeof(out), "ok %d\n", g_nstays);
		send_all(c->fd, out);
	} else if (!strncmp(line, "stay ", 5)) {
		if (stay_add(line + 5) == 0) send_all(c->fd, "ok stayed\n");
		else send_all(c->fd, "err stays full\n");
	} else if (!strncmp(line, "unstay ", 7)) {
		send_all(c->fd, stay_del(line + 7) == 0 ? "ok unstayed\n" : "ok not-stayed\n");
	} else if (!strcmp(line, "stays")) {
		int k = snprintf(out, sizeof(out), "ok");
		for (int i = 0; i < g_nstays && k < (int)sizeof(out) - 64; i++)
			k += snprintf(out + k, sizeof(out) - (size_t)k, " %s", g_stays[i].name);
		snprintf(out + k, sizeof(out) - (size_t)k, "\n");
		send_all(c->fd, out);
	} else if (!strncmp(line, "standby", 7) && (line[7] == 0 || line[7] == ' ')) {
		if (g_state == ST_ACTIVE) {
			enter_standby(line[7] == ' ' && line[8] ? line + 8 : "cmd");
			send_all(c->fd, "ok standby\n");
		} else {
			snprintf(out, sizeof(out), "err %s\n", STATE_NAMES[g_state]);
			send_all(c->fd, out);
		}
	} else if (!strncmp(line, "rtc ", 4)) {
		const char *arg = line + 4;
		if (*arg == '+') g_rtc_target = wall_s() + atoll(arg + 1);
		else g_rtc_target = atoll(arg);
		if (g_rtc_target < 0) g_rtc_target = 0;
		snprintf(out, sizeof(out), "ok %lld\n", g_rtc_target);
		send_all(c->fd, out);
	} else if (!strcmp(line, "sleep")) {
		enter_sleep("cmd");
		send_all(c->fd, "ok sleeping\n");
	} else if (!strcmp(line, "sleep_ready")) {
		if (g_state == ST_PREPARING) finish_enter_sleep(g_prep_reason);
		send_all(c->fd, "ok\n");
	} else if (!strcmp(line, "cover-sync")) {
		sync_gpio_wake_en();
		send_all(c->fd, "ok\n");
	} else if (!strcmp(line, "led get")) {
		snprintf(out, sizeof(out), "ok %s\n", g_led_mode == 2 ? "blink" : g_led_mode == 1 ? "on" : "off");
		send_all(c->fd, out);
	} else if (!strncmp(line, "led ", 4)) {
		if (led_set(line + 4) == 0) send_all(c->fd, "ok\n");
		else send_all(c->fd, "err led failed\n");
	} else if (!strcmp(line, "accel")) {
		double gx = 0, gy = 0, gz = 0;
		if (accel_read_g(&gx, &gy, &gz) == 0) {
			snprintf(out, sizeof(out), "ok %.5f %.5f %.5f\n", gx, gy, gz);
			send_all(c->fd, out);
		} else {
			send_all(c->fd, "err no accel\n");
		}
	} else if (!strcmp(line, "battdiag")) {
		long full = 0, design = 0, cyc = 0, temp = 0;
		if (batt_diag_read(&full, &design, &cyc, &temp) == 0) {
			snprintf(out, sizeof(out), "ok %ld %ld %ld %ld\n", full, design, cyc, temp);
			send_all(c->fd, out);
		} else {
			send_all(c->fd, "err no battery\n");
		}
	} else if (!strncmp(line, "wake", 4) && (line[4] == 0 || line[4] == ' ')) {
		const char *why = line[4] == ' ' && line[5] ? line + 5 : "cmd";
		enter_wake(why);
		send_all(c->fd, "ok awake\n");
	} else if (!strcmp(line, "poweroff") || !strcmp(line, "reboot")) {   /* the shell's Power off, Restart */
		power_down(line[0] == 'p');
		snprintf(out, sizeof(out), "ok %s\n", down_name());
		send_all(c->fd, out);
	} else if (!strcmp(line, "poll")) {
		poll_battery();
		send_all(c->fd, "ok polled\n");
	} else if (!strcmp(line, "subscribe shell")) {
		c->subscribed = 1;
		c->shell_sub = 1;
		send_all(c->fd, "ok subscribed\n");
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
	int fd = c->fd, was_shell = c->shell_sub;
	close(fd);
	c->fd = -1;
	c->subscribed = 0;
	c->shell_sub = 0;
	c->len = 0;
	hold_drop_owner(fd);
	if (was_shell && !has_shell_subscriber()) led_set("off");   /* (what it lit was the shell's to say: gone with it) */
	if (was_shell && (g_warm_ref || g_night) && !has_shell_subscriber()) {   /* (its app's colour, its clock: gone with it) */
		g_warm_ref = 0, g_night = 0, g_night_warm = -1;
		warm_apply();
	}
	if (was_shell && g_nstays && !has_shell_subscriber()) {
		logf("the shell stopped listening: its %d stay%s dropped", g_nstays, g_nstays == 1 ? "" : "s");
		g_nstays = 0;
	}
	/* (its hold for the sleep face's fetch: a shell that goes in the middle of one never lets go of it, and the slate
	 * would suspend no more and leave its radios on) */
	if (was_shell && !has_shell_subscriber() && hold_del("sleep-sync") == 0) logf("the shell stopped listening: its hold for the sleep face's fetch dropped");
	if (g_state == ST_PREPARING && !has_shell_subscriber())
		finish_enter_sleep(g_prep_reason);
	if (g_state == ST_SCREENSAVER && suspend_holds_count() == 0 && g_suspend_at <= 0)
		g_suspend_at = now_ms() + (double)cfg_suspend_delay_ms;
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

/* ---- Initialization ---------------------------------------------------------------------------------------------- */
#ifdef __linux__
static int discover_hall_key(void) {
	if (access("/sys/devices/platform/gpio-keys/Hall.deepslp_wake_en", F_OK) != 0) return -1;
	for (int i = 0; i < 16; i++) {
		char p[64], name[128] = "";
		snprintf(p, sizeof(p), "/dev/input/event%d", i);
		int fd = open(p, O_RDONLY | O_NONBLOCK | O_CLOEXEC);
		if (fd < 0) continue;
		if (ioctl(fd, EVIOCGNAME(sizeof(name) - 1), name) >= 0 && strstr(name, "gpio-keys"))
			return fd;
		close(fd);
	}
	return -1;
}

static void discover_pwrkey(void) {
	if (cfg_pwrkey[0]) return;
	for (int i = 0; i < 16; i++) {
		char p[64], name[128] = "";
		snprintf(p, sizeof(p), "/dev/input/event%d", i);
		int fd = open(p, O_RDONLY | O_NONBLOCK | O_CLOEXEC);
		if (fd < 0) continue;
		if (ioctl(fd, EVIOCGNAME(sizeof(name) - 1), name) >= 0) {
			if (strstr(name, "bd71828-pwrkey") || strstr(name, "bd71827-power") ||
			    strstr(name, "max77796-key") || strstr(name, "pwrkey")) {
				snprintf(cfg_pwrkey, sizeof(cfg_pwrkey), "%s", p);
				close(fd);
				return;
			}
		}
		close(fd);
	}
	snprintf(cfg_pwrkey, sizeof(cfg_pwrkey), "/dev/input/event0");
}
#endif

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
	/* A daemon already answers there: this one is a second, and taking the path would leave the slate with two (each
	 * with the power button, one with the socket) and, when this one goes, with a socket nobody listens on. */
	if (connect(fd, (struct sockaddr *)&sa, sizeof(sa)) == 0) {
		close(fd);
		errno = EADDRINUSE;
		return -1;
	}
	unlink(path);
	if (bind(fd, (struct sockaddr *)&sa, sizeof(sa)) < 0 || listen(fd, 8) < 0) {
		close(fd);
		return -1;
	}
	chmod(path, 0660);
	return fd;
}

static void load_config(void) {
	snprintf(cfg_sock, sizeof(cfg_sock), "%s", env_or("CYBERSLATE_POWERD_SOCK", "/var/run/cyberslate/powerd.sock"));
	snprintf(cfg_pwrkey, sizeof(cfg_pwrkey), "%s", env_or("CYBERSLATE_POWERD_PWRKEY", ""));
	snprintf(cfg_fl_dev, sizeof(cfg_fl_dev), "%s", env_or("CYBERSLATE_POWERD_FL_DEV", "/dev/frontlight"));
	snprintf(cfg_fl_sysfs, sizeof(cfg_fl_sysfs), "%s", env_or("CYBERSLATE_POWERD_FL_SYSFS", ""));
	snprintf(cfg_warm_sysfs, sizeof(cfg_warm_sysfs), "%s", env_or("CYBERSLATE_POWERD_WARM_SYSFS", ""));
	cfg_warm_inv = env_int("CYBERSLATE_POWERD_WARM_INV", -1);
	snprintf(cfg_bat_dir, sizeof(cfg_bat_dir), "%s", env_or("CYBERSLATE_POWERD_BAT_DIR", "/sys/class/power_supply/bd71827_bat"));
	snprintf(cfg_ac_online, sizeof(cfg_ac_online), "%s", env_or("CYBERSLATE_POWERD_AC_ONLINE", "/sys/class/power_supply/bd71827_ac/online"));
	snprintf(cfg_hall_file, sizeof(cfg_hall_file), "%s",
	         env_or("CYBERSLATE_POWERD_HALL_FILE", "/sys/devices/platform/10019000.i2c/i2c-1/1-004b/bd71828-lid.6.auto/hall_detect"));
	snprintf(cfg_uevent_pipe, sizeof(cfg_uevent_pipe), "%s", env_or("CYBERSLATE_POWERD_UEVENT_PIPE", ""));
	snprintf(cfg_rtc_dir, sizeof(cfg_rtc_dir), "%s", env_or("CYBERSLATE_POWERD_RTC_DIR", "/sys/class/rtc/rtc0"));
	snprintf(cfg_power_state, sizeof(cfg_power_state), "%s", env_or("CYBERSLATE_POWERD_POWER_STATE", "/sys/power/state"));
	snprintf(cfg_sleep_hook, sizeof(cfg_sleep_hook), "%s", env_or("CYBERSLATE_POWERD_SLEEP_HOOK", ""));
	snprintf(cfg_crit_hook, sizeof(cfg_crit_hook), "%s", env_or("CYBERSLATE_POWERD_CRIT_HOOK", ""));
	snprintf(cfg_poweroff_cmd, sizeof(cfg_poweroff_cmd), "%s", env_or("CYBERSLATE_POWERD_POWEROFF_CMD", "/sbin/poweroff"));
	snprintf(cfg_reboot_cmd, sizeof(cfg_reboot_cmd), "%s", env_or("CYBERSLATE_POWERD_REBOOT_CMD", "/sbin/reboot"));
	const char *sh = env_or("CYBERSLATE_STARTUP_SH", "");   /* (the script as the shell finds it: startup_script, src/boot/startup.c) */
	if (*sh) snprintf(cfg_startup_sh, sizeof(cfg_startup_sh), "%s", sh);
	else snprintf(cfg_startup_sh, sizeof(cfg_startup_sh), "%s/kobo-startup.sh", env_or("CYBERSLATE_DIR", "/opt/cyberslate"));
	snprintf(cfg_cover_conf, sizeof(cfg_cover_conf), "%s", env_or("CYBERSLATE_POWERD_COVER_CONF", "/mnt/onboard/cyberslate/config/startup.conf"));
#ifdef __linux__
	snprintf(cfg_state_ext, sizeof(cfg_state_ext), "%s", env_or("CYBERSLATE_POWERD_STATE_EXT", "/sys/power/state-extended"));
	snprintf(cfg_wake_irq, sizeof(cfg_wake_irq), "%s", env_or("CYBERSLATE_POWERD_WAKE_IRQ", "/sys/power/pm_wakeup_irq"));
	snprintf(cfg_interrupts, sizeof(cfg_interrupts), "%s", env_or("CYBERSLATE_POWERD_INTERRUPTS", "/proc/interrupts"));
	snprintf(cfg_light_conf, sizeof(cfg_light_conf), "%s", env_or("CYBERSLATE_POWERD_LIGHT_CONF", "/mnt/onboard/cyberslate/config/light.conf"));
	snprintf(cfg_gpio_wake_dir, sizeof(cfg_gpio_wake_dir), "%s", env_or("CYBERSLATE_POWERD_GPIO_WAKE_DIR", "/sys/devices/platform/gpio-keys"));
	snprintf(cfg_led_dir, sizeof(cfg_led_dir), "%s", env_or("CYBERSLATE_POWERD_LED_DIR", "/sys/class/leds/LED"));
	snprintf(cfg_battlog_path, sizeof(cfg_battlog_path), "%s", env_or("CYBERSLATE_POWERD_BATTLOG", "/mnt/onboard/cyberslate/logs/battery.tsv"));
#else
	snprintf(cfg_state_ext, sizeof(cfg_state_ext), "%s", env_or("CYBERSLATE_POWERD_STATE_EXT", ""));
	snprintf(cfg_wake_irq, sizeof(cfg_wake_irq), "%s", env_or("CYBERSLATE_POWERD_WAKE_IRQ", ""));
	snprintf(cfg_interrupts, sizeof(cfg_interrupts), "%s", env_or("CYBERSLATE_POWERD_INTERRUPTS", ""));
	snprintf(cfg_light_conf, sizeof(cfg_light_conf), "%s", env_or("CYBERSLATE_POWERD_LIGHT_CONF", ""));
	snprintf(cfg_gpio_wake_dir, sizeof(cfg_gpio_wake_dir), "%s", env_or("CYBERSLATE_POWERD_GPIO_WAKE_DIR", ""));
	snprintf(cfg_led_dir, sizeof(cfg_led_dir), "%s", env_or("CYBERSLATE_POWERD_LED_DIR", ""));
	snprintf(cfg_battlog_path, sizeof(cfg_battlog_path), "%s", env_or("CYBERSLATE_POWERD_BATTLOG", ""));
#endif

	cfg_poll_ms = env_int("CYBERSLATE_POWERD_POLL_MS", 5000);
	if (cfg_poll_ms < 50) cfg_poll_ms = 50;
	cfg_hold_ms = env_int("CYBERSLATE_POWERD_HOLD_MS", 1200);
	if (cfg_hold_ms < 50) cfg_hold_ms = 50;
	cfg_suspend_delay_ms = env_int("CYBERSLATE_POWERD_SUSPEND_DELAY_MS", 10000);
	if (cfg_suspend_delay_ms < 50) cfg_suspend_delay_ms = 50;
	cfg_rts_grace_ms = env_int("CYBERSLATE_POWERD_RTS_GRACE_MS", 4000);
	if (cfg_rts_grace_ms < 20) cfg_rts_grace_ms = 20;
	cfg_sleep_prep_ms = env_int("CYBERSLATE_POWERD_SLEEP_PREP_MS", 2500);
	if (cfg_sleep_prep_ms < 0) cfg_sleep_prep_ms = 0;
	cfg_battlog_s = env_int("CYBERSLATE_POWERD_BATTLOG_S", 60);
	if (cfg_battlog_s < 5) cfg_battlog_s = 5;
	cfg_ebusy_retry_ms = env_int("CYBERSLATE_POWERD_EBUSY_RETRY_MS", 2000);
	if (cfg_ebusy_retry_ms < 50) cfg_ebusy_retry_ms = 50;
	cfg_crit_pct = env_int("CYBERSLATE_POWERD_CRIT_PCT", 2);
	cfg_crit_uv = env_int("CYBERSLATE_POWERD_CRIT_UV", 3460000);
	cfg_no_netlink = env_int("CYBERSLATE_POWERD_NO_NETLINK", 0);
	cfg_batt_watch_s = env_int("CYBERSLATE_POWERD_BATT_WATCH_S", -1);
	cfg_wake_press_ms = env_int("CYBERSLATE_POWERD_WAKE_PRESS_MS", 2000);
	if (cfg_wake_press_ms < 50) cfg_wake_press_ms = 50;
	cfg_stir_ms = env_int("CYBERSLATE_POWERD_STIR_MS", 30000);
	if (cfg_stir_ms < 50) cfg_stir_ms = 50;
	cfg_standby_sleep_ms = env_int("CYBERSLATE_POWERD_STANDBY_SLEEP_MS", 120000);
	if (cfg_standby_sleep_ms < 50) cfg_standby_sleep_ms = 50;
	cfg_fade_ms = env_int("CYBERSLATE_POWERD_FADE_MS", 400);
}

static int run_client_cmd(int argc, char **argv) {
	const char *sock = env_or("CYBERSLATE_POWERD_SOCK", "/var/run/cyberslate/powerd.sock");
	char cmd[256] = "";
	size_t off = 0;
	for (int i = 0; i < argc && off + 2 < sizeof(cmd); i++)
		off += (size_t)snprintf(cmd + off, sizeof(cmd) - off, "%s%s", i ? " " : "", argv[i]);
	if (!cmd[0]) return 2;

	int want_state = !strcmp(cmd, "state");
	int fd = socket(AF_UNIX, SOCK_STREAM, 0);
	if (fd < 0) return 1;
	struct timeval tv = {1, 0};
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
	char rep[512];
	size_t rlen = 0;
	while (rlen + 1 < sizeof(rep)) {
		char c;
		ssize_t r = read(fd, &c, 1);
		if (r <= 0) break;
		if (c == '\n') break;
		if (c != '\r') rep[rlen++] = c;
	}
	rep[rlen] = 0;
	close(fd);
	if (strncmp(rep, "ok", 2) != 0) {
		if (rep[0]) fprintf(stderr, "%s\n", rep);
		return 1;
	}
	if (want_state && !strncmp(rep, "ok ", 3)) printf("%s\n", rep + 3);
	else printf("%s\n", rep);
	return 0;
}

int main(int argc, char **argv) {
	if (argc > 1 && (!strcmp(argv[1], "-h") || !strcmp(argv[1], "--help"))) {
		printf("usage: cyberslate-powerd [--cmd CMD [ARGS...]]   (configure via CYBERSLATE_POWERD_* env vars)\n");
		return 0;
	}
	if (argc > 2 && !strcmp(argv[1], "--cmd")) return run_client_cmd(argc - 2, argv + 2);
	if (argc > 1) {   /* (a word after its name is not a command to the daemon: run so, it would be a second daemon) */
		fprintf(stderr, "cyberslate-powerd: to ask the daemon something: cyberslate-powerd --cmd %s\n", argv[1]);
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

	fl_init();
	sync_gpio_wake_en();
	if (cfg_state_ext[0] && access(cfg_state_ext, W_OK) != 0) cfg_state_ext[0] = 0;   /* (a kernel with one kind of suspend) */
	deep_sleep(0);   /* (a daemon that went in the middle of a sleep may have left it set) */
	if (cfg_led_dir[0]) led_set("off");

#ifdef __linux__
	discover_pwrkey();
	g_hall_key_fd = discover_hall_key();
	if (!cfg_no_netlink) {
		g_nl_fd = socket(PF_NETLINK, SOCK_DGRAM, NETLINK_KOBJECT_UEVENT);
		if (g_nl_fd >= 0) {
			struct sockaddr_nl nla;
			memset(&nla, 0, sizeof(nla));
			nla.nl_family = AF_NETLINK;
			nla.nl_pid = (uint32_t)getpid();
			nla.nl_groups = 1;
			if (bind(g_nl_fd, (struct sockaddr *)&nla, sizeof(nla)) < 0) {
				close(g_nl_fd);
				g_nl_fd = -1;
			}
		}
	}
#else
	(void)cfg_no_netlink;
#endif
	if (cfg_pwrkey[0]) {
		struct stat kst;
		int kflags = (stat(cfg_pwrkey, &kst) == 0 && S_ISFIFO(kst.st_mode)) ? (O_RDWR | O_NONBLOCK) : (O_RDONLY | O_NONBLOCK);
		g_key_fd = open(cfg_pwrkey, kflags);
		if (g_key_fd < 0) logf("note: can't open powerkey %s: %s", cfg_pwrkey, strerror(errno));
	}
	if (cfg_uevent_pipe[0]) {
		g_upipe_fd = open(cfg_uevent_pipe, O_RDWR | O_NONBLOCK);
		if (g_upipe_fd < 0) logf("note: can't open uevent pipe %s: %s", cfg_uevent_pipe, strerror(errno));
	}

	g_cover_closed = read_hall_closed();
	poll_battery();

	logf("started (sock=%s fl=%s level=%d/%d raw=%d bat=%d%% %dmV key=%s nl=%s)",
	     cfg_sock, g_fl_is_chr ? cfg_fl_dev : (cfg_fl_sysfs[0] ? cfg_fl_sysfs : "none"),
	     g_fl_level, FL_MAX_LEVEL, g_fl_raw, g_bat_pct, g_bat_uv / 1000,
	     g_key_fd >= 0 ? cfg_pwrkey : "none", g_nl_fd >= 0 ? "on" : "off");

	while (!g_stop) {
		/* Reap any background hooks */
		int cst = 0;
		for (pid_t r; (r = waitpid(-1, &cst, WNOHANG)) > 0;)
			if (r == g_down_pid) down_ended(cst);

		fd_set rfds;
		FD_ZERO(&rfds);
		int maxfd = g_srv_fd;
		FD_SET(g_srv_fd, &rfds);
		if (g_key_fd >= 0) { FD_SET(g_key_fd, &rfds); if (g_key_fd > maxfd) maxfd = g_key_fd; }
		if (g_hall_key_fd >= 0) { FD_SET(g_hall_key_fd, &rfds); if (g_hall_key_fd > maxfd) maxfd = g_hall_key_fd; }
		if (g_nl_fd >= 0) { FD_SET(g_nl_fd, &rfds); if (g_nl_fd > maxfd) maxfd = g_nl_fd; }
		if (g_upipe_fd >= 0) { FD_SET(g_upipe_fd, &rfds); if (g_upipe_fd > maxfd) maxfd = g_upipe_fd; }
		for (int i = 0; i < MAX_CLIENTS; i++) {
			if (g_clients[i].fd >= 0) {
				FD_SET(g_clients[i].fd, &rfds);
				if (g_clients[i].fd > maxfd) maxfd = g_clients[i].fd;
			}
		}

		/* Compute next wakeup timeout (ms) */
		double t = now_ms();
		int wait_ms = cfg_poll_ms;
		double bat_left = (g_last_bat_ms + (double)cfg_poll_ms) - t;
		if (bat_left < (double)wait_ms) wait_ms = (int)bat_left;
		if (g_fade_active && wait_ms > 35) wait_ms = 35;
		if (g_key_down && !g_key_hold_fired && !g_seen_pmic_uevent) {
			double hl = (g_key_down_ms + (double)cfg_hold_ms) - t;
			if (hl < (double)wait_ms) wait_ms = (int)hl;
		}
		if (g_state == ST_PREPARING && g_prep_deadline > 0) {
			double pl = g_prep_deadline - t;
			if (pl < (double)wait_ms) wait_ms = (int)pl;
		}
		if (!g_down && (g_state == ST_SCREENSAVER || g_state == ST_READY_TO_SUSPEND) && suspend_holds_count() == 0 && g_suspend_at > 0) {
			double sl = g_suspend_at - t;
			if (sl < (double)wait_ms) wait_ms = (int)sl;
		}
		if (g_state == ST_STANDBY) {
			if (!g_nstays && g_unstayed_at > 0) {
				double sl = g_unstayed_at + (double)cfg_standby_sleep_ms - t;
				if (sl < (double)wait_ms) wait_ms = (int)sl;
			}
			if (g_stir_until > 0 && g_stir_until - t < (double)wait_ms) wait_ms = (int)(g_stir_until - t);
		}
		if (g_down_at > 0 && g_down_at - t < (double)wait_ms) wait_ms = (int)(g_down_at - t);
		if (g_down_pid > 0 && wait_ms > 200) wait_ms = 200;   /* (its command's end is looked for) */
		if (wait_ms < 10) wait_ms = 10;

		struct timeval tv = {wait_ms / 1000, (wait_ms % 1000) * 1000};
		int sr = select(maxfd + 1, &rfds, NULL, NULL, &tv);
		if (sr < 0) {
			if (errno == EINTR) continue;
			break;
		}

		if (sr > 0) {
			if (FD_ISSET(g_srv_fd, &rfds)) {
				int cfd = accept(g_srv_fd, NULL, NULL);
				if (cfd >= 0) {
					/* (a client that stopped reading loses lines: the power button never waits for one) */
					fcntl(cfd, F_SETFL, fcntl(cfd, F_GETFL, 0) | O_NONBLOCK);
					fcntl(cfd, F_SETFD, FD_CLOEXEC);
					int placed = 0;
					for (int i = 0; i < MAX_CLIENTS; i++) {
						if (g_clients[i].fd < 0) {
							g_clients[i].fd = cfd;
							g_clients[i].subscribed = 0;
							g_clients[i].shell_sub = 0;
							g_clients[i].len = 0;
							placed = 1;
							break;
						}
					}
					if (!placed) close(cfd);
				}
			}
			if (g_key_fd >= 0 && FD_ISSET(g_key_fd, &rfds)) handle_key_fd();
			if (g_hall_key_fd >= 0 && FD_ISSET(g_hall_key_fd, &rfds)) handle_hall_key_fd();
#ifdef __linux__
			if (g_nl_fd >= 0 && FD_ISSET(g_nl_fd, &rfds)) handle_netlink();
#endif
			if (g_upipe_fd >= 0 && FD_ISSET(g_upipe_fd, &rfds)) handle_uevent_pipe();
			for (int i = 0; i < MAX_CLIENTS; i++) {
				if (g_clients[i].fd >= 0 && FD_ISSET(g_clients[i].fd, &rfds))
					client_read(&g_clients[i]);
			}
		}

		fl_tick_fade();
		tick_key_hold();
		tick_standby();
		tick_stir();
		tick_down();
		if (now_ms() - g_last_bat_ms >= (double)cfg_poll_ms) poll_battery();
		if (cfg_battlog_path[0] && now_ms() - g_last_battlog_ms >= (double)cfg_battlog_s * 1000.0) write_battlog();
		if (g_state == ST_PREPARING && (now_ms() >= g_prep_deadline || !has_shell_subscriber()))
			finish_enter_sleep(g_prep_reason);
		if (g_down) continue;   /* (being turned off or restarted: no suspend in its way) */
		if (g_state == ST_SCREENSAVER && suspend_holds_count() == 0 && g_suspend_at > 0 && now_ms() >= g_suspend_at)
			begin_ready_to_suspend();
		else if (g_state == ST_READY_TO_SUSPEND && g_suspend_at > 0 && now_ms() >= g_suspend_at)
			do_suspend();   /* (held meanwhile: it steps back to screenSaver) */
	}

	for (int i = 0; i < MAX_CLIENTS; i++) client_close(&g_clients[i]);
	if (g_srv_fd >= 0) close(g_srv_fd);
	if (g_key_fd >= 0) close(g_key_fd);
	if (g_hall_key_fd >= 0) close(g_hall_key_fd);
	if (g_nl_fd >= 0) close(g_nl_fd);
	if (g_upipe_fd >= 0) close(g_upipe_fd);
	if (g_fl_fd >= 0) close(g_fl_fd);
	deep_sleep(0);
	unlink(cfg_sock);
	logf("stopped");
	return 0;
}
