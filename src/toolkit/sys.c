/*
 * sys.c — child processes, the log, files, and the Kindle's lipc properties.
 *
 * lipc-get-prop / lipc-set-prop are separate programs (the lipc library is
 * dynamic and glibc; we are static musl), so each call is a fork + exec.
 * Slow-ish (tens of ms), so screens fetch them in the background (spawn) and
 * redraw when the answer arrives; sets are fire-and-forget.
 */
#include <arpa/inet.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <net/if.h>
#include <netinet/in.h>
#include <signal.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include "ui.h"

const char *cs_dir = "/mnt/us/cyberslate", *cs_home = "/mnt/us/cyberslate";

double now_ms(void) {
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return ts.tv_sec * 1000.0 + ts.tv_nsec / 1e6;
}
long boot_cs(void) {   /* the clock kinput serve stamps its lines with */
	struct timespec ts;
#ifdef CLOCK_BOOTTIME
	if (clock_gettime(CLOCK_BOOTTIME, &ts) != 0)
#endif
		clock_gettime(CLOCK_MONOTONIC, &ts);
	return ts.tv_sec * 100L + ts.tv_nsec / 10000000L;
}

const char *env_or(const char *name, const char *def) {
	const char *v = getenv(name);
	return v && *v ? v : def;
}

/* ---- hardware detection (Kindle Basic 2024 and Oasis 3) --------------------------
 * Found by what the kernel calls things, never by the program's or the model's name: each a NAME env overrides. */
const char *dev_input(const char *env, const char *words, const char *def) {
	const char *v = getenv(env);
	if (v && *v) return v;
	static char got[8][32];
	static int ngot;
	char want[160];
	snprintf(want, sizeof(want), "%s", words);
	for (char *sv = NULL, *w = strtok_r(want, " ", &sv); w; w = strtok_r(NULL, " ", &sv)) {
		FILE *f = fopen("/proc/bus/input/devices", "r");
		if (!f) break;
		char line[256], name[128] = "";
		int hit = 0;
		while (!hit && fgets(line, sizeof(line), f)) {
			if (!strncmp(line, "N: Name=", 8)) {
				snprintf(name, sizeof(name), "%s", line + 8);
				for (char *c = name; *c; c++) *c = (char)(*c >= 'A' && *c <= 'Z' ? *c + 32 : *c);
			} else if (!strncmp(line, "H: Handlers=", 12) && strstr(name, w)) {
				char *e = strstr(line, "event");
				if (!e) continue;
				char *r = got[ngot++ % 8];
				snprintf(r, sizeof(got[0]), "/dev/input/%.*s", (int)strspn(e, "event0123456789"), e);
				fclose(f);
				return r;
			}
		}
		fclose(f);
	}
	return def;
}
/* the screen turns with the Kindle (an accelerometer: the Oasis 3), so no edge is always the bottom; asked once */
int dev_turns(void) {
	static int t = -1;
	if (t < 0) t = dev_input("CYBERSLATE_ACCEL", "bma2x2 accel", NULL) != NULL;
	return t;
}
/* the fuel gauge: CYBERSLATE_BATT, else the Basic's bd71827_bat, else the Oasis 3's max77796-battery */
const char *batt_dir(void) {
	static const char *d;
	if (d) return d;
	const char *c[] = {"/sys/class/power_supply/bd71827_bat", "/sys/class/power_supply/max77796-battery"};
	d = getenv("CYBERSLATE_BATT") && *getenv("CYBERSLATE_BATT") ? getenv("CYBERSLATE_BATT") : c[0];
	for (int i = 0; i < 2 && !getenv("CYBERSLATE_BATT"); i++) {
		char p[200];
		snprintf(p, sizeof(p), "%s/capacity", c[i]);
		if (exists(p)) { d = c[i]; break; }
	}
	return d;
}
/* on the charger: the gauge says Charging, Full or Not charging (plugged in and held) */
int batt_charging(void) {
	char p[240], b[32] = "";
	snprintf(p, sizeof(p), "%s/status", batt_dir());
	if (read_file(p, b, sizeof(b)) <= 0) return 0;
	return !strncmp(b, "Charging", 8) || !strncmp(b, "Full", 4) || !strncmp(b, "Not charging", 12);
}
/* one of its numbers in the Basic's units (µA, µAh, °C): the Oasis 3's max77796 gives mA and mAh (but its
 * charge_full_design in µAh), tenths of a °C, and cycle_count for battery_cycle */
long batt_read(const char *name) {
	const char *d = batt_dir();
	int max = strstr(d, "max77796") != NULL;
	char p[240], b[64];
	snprintf(p, sizeof(p), "%s/%s", d, max && !strcmp(name, "battery_cycle") ? "cycle_count" : name);
	long v = read_file(p, b, sizeof(b)) > 0 ? atol(b) : 0;
	if (max && (!strcmp(name, "current_now") || !strcmp(name, "current_avg") || !strcmp(name, "charge_now") ||
		    !strcmp(name, "charge_full")))
		v *= 1000;
	if (max && !strcmp(name, "temp")) v /= 10;
	return v;
}

/* ---- log -------------------------------------------------------------------------
 * CYBERSLATE_LOG is the log file (on the storage); CYBERSLATE_LOGBUF a RAM buffer used
 * while the storage is exported over USB, appended to the log once it's back.
 * The launcher's shell writes the same buffer (its power watcher). */
static void flush_buf(const char *buf, const char *logf) {
	if (!storage_present()) return;
	char tmp[600];
	snprintf(tmp, sizeof(tmp), "%s.flush", buf);
	if (rename(buf, tmp) != 0) return;   /* nothing buffered */
	FILE *in = fopen(tmp, "r"), *out = fopen(logf, "a");
	if (in && out) {
		char b[4096];
		size_t n;
		while ((n = fread(b, 1, sizeof(b), in)) > 0) fwrite(b, 1, n, out);
	}
	if (in) fclose(in);
	if (out) fclose(out);
	unlink(tmp);
}
void logm(const char *fmt, ...) {
	char ts[32], line[1024];
	time_t t = time(NULL);
	struct tm tm;
	localtime_r(&t, &tm);
	strftime(ts, sizeof(ts), "%F %T", &tm);
	va_list ap;
	va_start(ap, fmt);
	int n = snprintf(line, sizeof(line), "%s ", ts);
	vsnprintf(line + n, sizeof(line) - n - 1, fmt, ap);
	va_end(ap);
	strcat(line, "\n");
	const char *buf = getenv("CYBERSLATE_LOGBUF");
	char deflog[512];
	snprintf(deflog, sizeof(deflog), "%s/logs/cyberslate.txt", cs_home);
	const char *logf = env_or("CYBERSLATE_LOG", deflog);
	if (storage_present()) {
		if (buf && *buf && access(buf, F_OK) == 0) flush_buf(buf, logf);
		logs_month();   /* (kept by month: last month's moved away before this month's first line) */
		int fd = open(logf, O_WRONLY | O_CREAT | O_APPEND | O_CLOEXEC, 0644);
		if (fd >= 0) {
			if (write(fd, line, strlen(line)) < 0) {}
			close(fd);
		}
	} else if (buf && *buf) {
		int fd = open(buf, O_WRONLY | O_CREAT | O_APPEND | O_CLOEXEC, 0644);
		if (fd >= 0) {
			if (write(fd, line, strlen(line)) < 0) {}
			close(fd);
		}
	}
	if (getenv("CYBERSLATE_LOG_STDERR")) fputs(line, stderr);
}

/* ---- monthly log archival ------------------------------------------------------------------------------------------
 * While logs_keep is set, nothing in CYBERSLATE_HOME/logs is trimmed or deleted; on the first write of a new month, last
 * month's files (and the wake-syslog folder) move into logs/YYYY-MM/ under their own names. Checked once per month per
 * process by logm, battlog.c and the touch recorder via logs/.month (written without moving anything on first run).
 * Moves only forward (a process with an earlier clock or TZ moves nothing), and only the process that creates
 * logs/YYYY-MM performs the moves. Dotfiles and NAME.1 rotations stay in place so readers still find them; files held
 * open by another process (such as touch.txt) are reopened by their owner. */
int logs_keep;
static int month_now(char *name, size_t n) {   /* year * 12 + month, and "YYYY-MM" */
	time_t t = time(NULL);
	struct tm tm;
	localtime_r(&t, &tm);
	if (name) snprintf(name, n, "%04d-%02d", tm.tm_year + 1900, tm.tm_mon + 1);
	return (tm.tm_year + 1900) * 12 + tm.tm_mon;
}
static int month_name(const char *s) {   /* S is "YYYY-MM" */
	if (strlen(s) != 7 || s[4] != '-') return 0;
	for (int i = 0; i < 7; i++)
		if (i != 4 && (s[i] < '0' || s[i] > '9')) return 0;
	return 1;
}
void logs_month(void) {
	static int at = -1;   /* the month this process last looked in */
	if (!logs_keep || !cs_home) return;
	char cur[16], was[16] = "", mark[600], dir[600];
	int m = month_now(cur, sizeof(cur));
	if (m == at) return;
	at = m;   /* (before any logm below: it comes back here) */
	snprintf(mark, sizeof(mark), "%s/logs/.month", cs_home);
	read_file(mark, was, sizeof(was));
	was[strcspn(was, "\r\n")] = 0;
	if (month_name(was) && strcmp(was, cur) >= 0) return;   /* (this month's already, or a later one's: never back) */
	char line[24];
	snprintf(line, sizeof(line), "%s\n", cur);
	if (!month_name(was)) { write_file(mark, line); return; }   /* (the first run: from now on) */
	snprintf(dir, sizeof(dir), "%s/logs/%s", cs_home, was);
	int mine = mkdir(dir, 0777) == 0;
	write_file(mark, line);
	if (!mine) return;   /* (another process moves them, or did) */
	char logs[600], (*names)[96] = malloc(512 * 96);
	snprintf(logs, sizeof(logs), "%s/logs", cs_home);
	DIR *d = opendir(logs);
	struct dirent *de;
	int n = 0, moved = 0;
	while (d && names && n < 512 && (de = readdir(d))) {   /* (the names first: nothing renamed under readdir) */
		size_t l = strlen(de->d_name);
		if (de->d_name[0] == '.' || l >= 96 || (l > 2 && !strcmp(de->d_name + l - 2, ".1"))) continue;
		snprintf(names[n++], 96, "%s", de->d_name);
	}
	if (d) closedir(d);
	for (int i = 0; i < n; i++) {
		char a[800], b[800];
		struct stat st;
		snprintf(a, sizeof(a), "%s/%s", logs, names[i]), snprintf(b, sizeof(b), "%s/%s", dir, names[i]);
		if (stat(a, &st) != 0 || !(S_ISREG(st.st_mode) || (S_ISDIR(st.st_mode) && !strcmp(names[i], "wake-syslog")))) continue;
		if (access(b, F_OK) != 0 && rename(a, b) == 0) moved++;
	}
	free(names);
	logm("logs: %s's moved to logs/%s (%d of them); nothing is deleted", was, was, moved);
}
static int month_cmp(const void *a, const void *b) { return strcmp(a, b); }
/* a log read back whole (cyberslate.h's battlog_load, About's installs): FN gets each file of NAME there is, oldest
 * first: logs/YYYY-MM/NAME by month (those before FROM, "YYYY-MM", left out; NULL: all), then logs/NAME.1, then
 * logs/NAME */
void logs_each(const char *name, const char *from, void (*fn)(const char *path, void *ctx), void *ctx) {
	char logs[600], p[800], months[240][8];
	int n = 0;
	snprintf(logs, sizeof(logs), "%s/logs", cs_home);
	DIR *d = opendir(logs);
	struct dirent *de;
	while (d && n < 240 && (de = readdir(d)))
		if (month_name(de->d_name) && (!from || strcmp(de->d_name, from) >= 0)) memcpy(months[n++], de->d_name, 8);
	if (d) closedir(d);
	qsort(months, (size_t)n, 8, month_cmp);
	for (int i = 0; i < n; i++) {
		snprintf(p, sizeof(p), "%s/%s/%s", logs, months[i], name);
		if (exists(p)) fn(p, ctx);
	}
	snprintf(p, sizeof(p), "%s/%s.1", logs, name);
	if (exists(p)) fn(p, ctx);
	snprintf(p, sizeof(p), "%s/%s", logs, name);
	if (exists(p)) fn(p, ctx);
}

/* ---- the touch recorder ------------------------------------------------------------------
 * On while CYBERSLATE_HOME/touchlog exists (checked every 2 s): every input line, screen refresh
 * (with duration), and keyboard/editor interpretation — stamped with CLOCK_BOOTTIME in ms
 * (input lines use cs) — goes to CYBERSLATE_HOME/logs/touch.txt for tuning typing and refreshes.
 * Under logs_keep, touch.txt archives to logs/YYYY-MM/ at month boundaries. At 8 MB (~1 day
 * of use) it rotates to touch.txt.1 (replacing any earlier .1) so the latest day is always
 * kept and total size stays ≤ 16 MB. Recording writes to storage on every input line, so
 * remove the flag file when not tuning. Because several processes write to it (rossini, sleep
 * screen renders), a process rotates only if its fd still matches touch.txt's inode. */
int tlog_on;
static int tlog_month;   /* month_now() when touch.txt was opened */
static FILE *tlog_f;
static char tlog_path[512];
static pthread_mutex_t tlog_mu = PTHREAD_MUTEX_INITIALIZER;   /* (ui.c's ink waiter writes from its own thread) */
static double tlog_checked = -1e9;
#define TLOG_CAP (8L * 1024 * 1024)
static double boot_ms(void) {
	struct timespec ts;
#ifdef CLOCK_BOOTTIME
	if (clock_gettime(CLOCK_BOOTTIME, &ts) != 0)
#endif
		clock_gettime(CLOCK_MONOTONIC, &ts);
	return ts.tv_sec * 1000.0 + ts.tv_nsec / 1e6;
}
static void tlog_rotate(void) {   /* touch.txt → touch.txt.1 */
	char old[sizeof(tlog_path) + 4];
	snprintf(old, sizeof(old), "%s.1", tlog_path);
	rename(tlog_path, old);
}
void tlog_check(void) {
	if (now_ms() - tlog_checked < 2000) return;
	tlog_checked = now_ms();
	char flag[512];
	snprintf(flag, sizeof(flag), "%s/touchlog", cs_home);
	int want = storage_present() && exists(flag);
	if (logs_keep && want && tlog_on && month_now(NULL, 0) != tlog_month) {   /* (a new month: touch.txt has moved, or
		is about to: closed, and opened again below) */
		pthread_mutex_lock(&tlog_mu);
		if (tlog_f) fclose(tlog_f);
		tlog_f = NULL, tlog_on = 0;
		pthread_mutex_unlock(&tlog_mu);
	}
	if (want == tlog_on) return;
	if (want) {
		snprintf(tlog_path, sizeof(tlog_path), "%s/logs/touch.txt", cs_home);
		struct stat st;
		logs_month();
		tlog_month = month_now(NULL, 0);
		int rotated = stat(tlog_path, &st) == 0 && st.st_size > TLOG_CAP;
		if (rotated) tlog_rotate();
		FILE *f = fopen(tlog_path, "a");
		if (!f) return;
		pthread_mutex_lock(&tlog_mu);
		tlog_f = f, tlog_on = 1;
		pthread_mutex_unlock(&tlog_mu);
		logm("touch recorder: on (%s)%s", tlog_path, rotated ? "; the full one is touch.txt.1 now" : "");
		tlog("start pid %d", (int)getpid());
	} else {
		tlog("stop");
		pthread_mutex_lock(&tlog_mu);
		if (tlog_f) fclose(tlog_f);
		tlog_f = NULL, tlog_on = 0;
		pthread_mutex_unlock(&tlog_mu);
		logm("touch recorder: off");
	}
}
void tlog(const char *fmt, ...) {
	if (!tlog_on) return;
	pthread_mutex_lock(&tlog_mu);
	if (!tlog_f) { pthread_mutex_unlock(&tlog_mu); return; }
	fprintf(tlog_f, "%.1f ", boot_ms());
	va_list ap;
	va_start(ap, fmt);
	vfprintf(tlog_f, fmt, ap);
	va_end(ap);
	fputc('\n', tlog_f);
	fflush(tlog_f);
	int rotated = 0;
	if (ftell(tlog_f) > TLOG_CAP) {
		struct stat mine, now;
		int same = fstat(fileno(tlog_f), &mine) == 0 && stat(tlog_path, &now) == 0 &&
			   mine.st_ino == now.st_ino && mine.st_dev == now.st_dev;
		fclose(tlog_f);
		if (same) tlog_rotate(), rotated = 1;
		tlog_f = fopen(tlog_path, "a");
		if (!tlog_f) tlog_on = 0;
	}
	pthread_mutex_unlock(&tlog_mu);
	if (rotated) logm("touch recorder: 8 MB, now touch.txt.1; a new touch.txt started");
}

/* ---- files -------------------------------------------------------------------------- */
int read_file(const char *path, char *buf, size_t n) {
	int fd = open(path, O_RDONLY);
	if (fd < 0) { if (n) buf[0] = 0; return -1; }
	size_t got = 0;
	ssize_t r;
	while (got + 1 < n && (r = read(fd, buf + got, n - 1 - got)) > 0) got += r;
	close(fd);
	buf[got] = 0;
	return (int)got;
}
char *slurp_file(const char *path, size_t max_bytes, size_t *len_out) {
	if (len_out) *len_out = 0;
	int fd = open(path, O_RDONLY | O_NONBLOCK | O_CLOEXEC);
	if (fd < 0) return NULL;
	struct stat st;
	if (fstat(fd, &st) != 0 || !S_ISREG(st.st_mode)) { close(fd); return NULL; }
	size_t lim = max_bytes ? max_bytes : (32u << 20);
	size_t cap = st.st_size > 0 && (size_t)st.st_size < lim ? (size_t)st.st_size + 1 : (st.st_size > 0 ? lim + 1 : 1024);
	size_t n = 0;
	char *b = malloc(cap);
	ssize_t r;
	while (b && n < lim && (r = read(fd, b + n, (cap - 1 - n < lim - n ? cap - 1 - n : lim - n))) > 0) {
		n += (size_t)r;
		if (n + 1 >= cap && n < lim) {
			size_t ncap = cap * 2;
			if (ncap > lim + 1) ncap = lim + 1;
			char *nb = realloc(b, ncap);
			if (!nb) { free(b); b = NULL; break; }
			b = nb, cap = ncap;
		}
	}
	close(fd);
	if (!b) return NULL;
	b[n] = 0;
	if (len_out) *len_out = n;
	return b;
}
const char *cs_run_dir(void) { return env_or("CYBERSLATE_RUN_DIR", "/tmp/cyberslate"); }
const char *run_path(const char *name) {
	static char ring[8][256];
	static int idx;
	char *b = ring[idx++ & 7];
	snprintf(b, 256, "%s/%s", cs_run_dir(), name);
	return b;
}
void ensure_runtime_dirs(void) {
	const char *rd = cs_run_dir();
	if (mkdir(rd, 0777) == 0 && !strcmp(rd, "/tmp/cyberslate")) chmod(rd, 01777);
	mkdir("/var/run/cyberslate", 0755);
}
int write_file(const char *path, const char *s) {   /* (a crash or a power cut mid-write leaves the old file, not half) */
	char tmp[1200];
	if (snprintf(tmp, sizeof(tmp), "%s.tmp.%d", path, (int)getpid()) >= (int)sizeof(tmp)) return -1;
	FILE *f = fopen(tmp, "w");
	const char *rd = cs_run_dir();
	size_t rdl = strlen(rd);
	if (!f && errno == ENOENT && ((!strncmp(path, rd, rdl) && path[rdl] == '/') || !strncmp(path, "/tmp/cyberslate/", 16) || !strncmp(path, "/var/run/cyberslate/", 20))) {
		ensure_runtime_dirs();
		f = fopen(tmp, "w");
	}
	if (!f) return -1;
	int ok = fputs(s, f) >= 0;
	ok = fclose(f) == 0 && ok;
	if (!ok || rename(tmp, path) != 0) { unlink(tmp); return -1; }
	return 0;
}
int exists(const char *path) { return access(path, F_OK) == 0; }
int storage_present(void) {
	const char *t = getenv("CYBERSLATE_STORAGE_TEST");   /* previews: pretend it's there */
	if (t) return *t == '1';
	if (exists("/mnt/us/documents")) return 1;
	return cs_home && strncmp(cs_home, "/mnt/us", 7) != 0 && exists(cs_home);
}

/* ---- child processes ------------------------------------------------------------------ */
typedef struct {
	pid_t pid;
	unsigned seq;   /* (spawn_mark: which were started after a point) */
	int fd, done, status, reaped;
	char *out;
	size_t len, cap;
	job_fn fn;
	void *ctx;
} Job;
#define MAXJOBS JOBS_MAX
static Job jobs[MAXJOBS];
static struct { job_fn fn; void *ctx; } failed[MAXJOBS];   /* jobs that couldn't start: their callbacks, still to run */
static int nfailed;
static unsigned job_seq;
unsigned spawn_mark(void) { return job_seq; }
int jobs_running_since(unsigned mark) {   /* (ui.h) jobs started after MARK = spawn_mark() that haven't ended */
	int n = 0;
	for (int i = 0; i < MAXJOBS; i++) n += jobs[i].pid != 0 && jobs[i].seq > mark;
	return n;
}

static pid_t fork_sh(const char *cmd, int *outfd) {
	int p[2] = {-1, -1};
	if (outfd && pipe(p) != 0) return -1;
	pid_t pid = fork();
	if (pid == 0) {
		int nul = open("/dev/null", O_RDWR);
		dup2(nul, 0);
		if (outfd) dup2(p[1], 1);
		else dup2(nul, 1);
		if (!getenv("CYBERSLATE_CHILD_STDERR")) dup2(nul, 2);
		for (int fd = 3; fd < 256; fd++) close(fd);
		signal(SIGPIPE, SIG_DFL);
		execl("/bin/sh", "sh", "-c", cmd, (char *)NULL);
		_exit(127);
	}
	if (outfd) {
		close(p[1]);
		if (pid < 0) { close(p[0]); return -1; }
		fcntl(p[0], F_SETFL, O_NONBLOCK);
		fcntl(p[0], F_SETFD, FD_CLOEXEC);
		*outfd = p[0];
	}
	return pid;
}

pid_t spawn(const char *cmd, job_fn fn, void *ctx) {
	Job *j = NULL;
	for (int i = 0; i < MAXJOBS; i++)
		if (!jobs[i].pid) { j = &jobs[i]; break; }
	if (j) {
		memset(j, 0, sizeof(*j));
		j->pid = fork_sh(cmd, &j->fd);
		if (j->pid > 0) { j->fn = fn, j->ctx = ctx, j->seq = ++job_seq; return j->pid; }
		j->pid = 0;
		logm("spawn: can't start: %.200s", cmd);
	} else logm("spawn: %d jobs running, not started: %.200s", MAXJOBS, cmd);
	if (fn && nfailed < MAXJOBS) failed[nfailed].fn = fn, failed[nfailed].ctx = ctx, nfailed++;
	return -1;
}
void jobs_flush_failed(void) {   /* (those queued while these run wait for the next pass: a retry can't spin here) */
	int n = nfailed;
	if (!n) return;
	struct { job_fn fn; void *ctx; } now[MAXJOBS];
	memcpy(now, failed, sizeof(now[0]) * (size_t)n);
	memmove(failed, failed + n, sizeof(failed[0]) * (size_t)(nfailed - n));
	nfailed -= n;
	for (int i = 0; i < n; i++) now[i].fn(-1, "", now[i].ctx);
}

int run(const char *cmd, char *out, size_t n) {
	int fd;
	pid_t pid = fork_sh(cmd, &fd);
	if (pid < 0) { if (out && n) out[0] = 0; return -1; }
	fcntl(fd, F_SETFL, 0);   /* blocking */
	size_t got = 0;
	char sink[512];
	ssize_t r;
	for (;;) {
		if (out && got + 1 < n) r = read(fd, out + got, n - 1 - got);
		else r = read(fd, sink, sizeof(sink));
		if (r < 0 && errno == EINTR) continue;
		if (r <= 0) break;
		if (out && got + 1 < n) got += r;
	}
	if (out && n) out[got] = 0;
	close(fd);
	int st = 0;
	while (waitpid(pid, &st, 0) < 0 && errno == EINTR) {}
	/* a job's status may have been reaped by waitpid(-1) elsewhere: fine */
	return WIFEXITED(st) ? WEXITSTATUS(st) : -1;
}

void run_bg(const char *cmd) {
	/* double fork: the grandchild is adopted by init, nothing to reap */
	pid_t pid = fork();
	if (pid == 0) {
		if (fork_sh(cmd, NULL) < 0) _exit(1);
		_exit(0);
	}
	if (pid > 0) while (waitpid(pid, NULL, 0) < 0 && errno == EINTR) {}
}

int jobs_running(void) {
	int n = 0;
	for (int i = 0; i < MAXJOBS; i++) n += jobs[i].pid != 0;
	return n;
}

/* the main loop: poll set and completion */
int jobs_fds(int *fds, int max) {
	int n = 0;
	for (int i = 0; i < MAXJOBS && n < max; i++)
		if (jobs[i].pid && jobs[i].fd >= 0) fds[n++] = jobs[i].fd;
	return n;
}
void jobs_read(int fd) {
	for (int i = 0; i < MAXJOBS; i++) {
		Job *j = &jobs[i];
		if (!j->pid || j->fd != fd) continue;
		for (;;) {
			if (j->len + 4096 + 1 > j->cap) {
				size_t nc = j->cap ? j->cap * 2 : 8192;
				if (nc > (1 << 20)) nc = 1 << 20;
				if (nc <= j->cap) {   /* too much output: drain and drop */
					char sink[4096];
					ssize_t r = read(fd, sink, sizeof(sink));
					if (r > 0) continue;
					if (r < 0 && errno == EAGAIN) return;
					break;
				}
				char *b = realloc(j->out, nc);
				if (!b) break;
				j->out = b, j->cap = nc;
			}
			ssize_t r = read(fd, j->out + j->len, j->cap - j->len - 1);
			if (r > 0) { j->len += r; continue; }
			if (r < 0 && errno == EAGAIN) return;
			if (r < 0 && errno == EINTR) continue;
			break;   /* EOF */
		}
		close(fd);
		j->fd = -1;
		int st = 0;
		if (!j->reaped) {
			while (waitpid(j->pid, &st, 0) < 0 && errno == EINTR) {}
			j->status = WIFEXITED(st) ? WEXITSTATUS(st) : -1;
		}
		if (j->out) j->out[j->len] = 0;
		Job done = *j;
		memset(j, 0, sizeof(*j));
		if (done.fn) done.fn(done.status, done.out ? done.out : "", done.ctx);
		free(done.out);
		return;
	}
}
/* reap children that aren't jobs (and note job statuses early) */
void jobs_reap(void) {
	int st;
	pid_t pid;
	while ((pid = waitpid(-1, &st, WNOHANG)) > 0) {
		for (int i = 0; i < MAXJOBS; i++)
			if (jobs[i].pid == pid) {
				jobs[i].reaped = 1;
				jobs[i].status = WIFEXITED(st) ? WEXITSTATUS(st) : -1;
			}
	}
}

/* Stop a non-job child helper (voice, player, upload server, etc.): SIGTERM, wait up to MS, then SIGKILL so a
 * slow-exiting child cannot stall the UI loop. If waitpid(WNOHANG) shows it already ended or is no longer our child
 * (e.g. reaped by jobs_reap), do not signal the PID since it may have been reused. */
void stop_child(pid_t pid, int ms) {
	if (pid <= 0) return;
	int st;
	pid_t r = waitpid(pid, &st, WNOHANG);
	if (r != 0) return;   /* (ended: reaped just now; or -1: not ours any more) */
	kill(pid, SIGTERM);
	double until = now_ms() + ms;
	while ((r = waitpid(pid, &st, WNOHANG)) == 0 && now_ms() < until) usleep(5000);
	if (r != 0) return;
	logm("stop_child: pid %d still there %d ms after SIGTERM: killed", (int)pid, ms);
	kill(pid, SIGKILL);
	while (waitpid(pid, &st, 0) < 0 && errno == EINTR) {}
}

/* kill PID and everything it started (dd, gzip, …), children first */
void kill_tree(pid_t pid, int sig) {
	DIR *d = opendir("/proc");
	if (d) {
		struct dirent *e;
		while ((e = readdir(d))) {
			if (e->d_name[0] < '0' || e->d_name[0] > '9') continue;
			char p[64], b[512];
			snprintf(p, sizeof(p), "/proc/%s/stat", e->d_name);
			if (read_file(p, b, sizeof(b)) <= 0) continue;
			char *rp = strrchr(b, ')');
			int ppid = 0;
			if (rp && sscanf(rp + 2, "%*c %d", &ppid) == 1 && ppid == pid) kill_tree(atoi(e->d_name), sig);
		}
		closedir(d);
	}
	kill(pid, sig);
}

/* ---- lipc ---------------------------------------------------------------------------------- */
/* Pass the type flag (-s/-i): without it, lipc-get-prop tries int first and makes the publisher log two
 * "different type" errors on every string property query (e.g. wifid cmState). */
static int lipc_get(const char *type, const char *svc, const char *prop, char *out, size_t n) {
	char cmd[256];
	snprintf(cmd, sizeof(cmd), "lipc-get-prop %s %s %s 2>/dev/null", type, svc, prop);
	run(cmd, out, n);
	out[strcspn(out, "\n")] = 0;
	return out[0] ? 0 : -1;
}
int lipc_get_str(const char *svc, const char *prop, char *out, size_t n) { return lipc_get("-s", svc, prop, out, n); }
int lipc_get_int(const char *svc, const char *prop, int def) {
	char b[64];
	if (lipc_get("-i", svc, prop, b, sizeof(b)) < 0) return def;
	char *e;
	long v = strtol(b, &e, 10);
	return e == b ? def : (int)v;
}
/* lipc-set-prop tries int first when no type flag is given, logging a "different type" error on string
 * properties (wifid scan, cmd ensureConnection, btfd BTenable/Disconnect/Unbond). Use lipc_set_str_bg for strings. */
void lipc_set_bg(const char *svc, const char *prop, const char *val) {
	char cmd[512], q[300];
	sh_quote(q, sizeof(q), val);
	snprintf(cmd, sizeof(cmd), "lipc-set-prop %s %s %s 2>/dev/null", svc, prop, q);
	run_bg(cmd);
}
void lipc_set_str_bg(const char *svc, const char *prop, const char *val) {
	char cmd[512], q[300];
	sh_quote(q, sizeof(q), val);
	snprintf(cmd, sizeof(cmd), "lipc-set-prop -s %s %s %s 2>/dev/null", svc, prop, q);
	run_bg(cmd);
}

/* System dark mode (winmgr epdcMode Y8 / Y8INV under X11, or direct /dev/fb0 grayscale=2 via ui_dark_direct_*
 * when running without X11). 1 dark, 0 light, -1 unsupported. */
int (*ui_dark_direct_get)(void);
int (*ui_dark_direct_set)(int on);
int ui_dark_get(void) {
	if (ui_dark_direct_get) return ui_dark_direct_get();
	char b[32] = "";
	run("lipc-get-prop -s com.lab126.winmgr epdcMode 2>/dev/null", b, sizeof(b));
	b[strcspn(b, "\n")] = 0;
	return !strcmp(b, "Y8INV") ? 1 : !strcmp(b, "Y8") ? 0 : -1;
}
void ui_dark_set(int on) {   /* (under X11, Amazon's listener refreshes the root; directly, fb0 ioctl + full redraw) */
	if (ui_dark_direct_set && ui_dark_direct_set(on) == 0) return;
	logm("dark mode %s", on ? "on" : "off");
	run_bg(on ? "lipc-set-prop -s com.lab126.winmgr epdcMode Y8INV" : "lipc-set-prop -s com.lab126.winmgr epdcMode Y8");
}

/* Amazon's UI doesn't see our taps (kinput holds the touchscreen), so tell
 * powerd ourselves that the Kindle is in use: it resets its idle timer. */
static double awake_asked = -1e9;
double keep_awake_at(void) { return awake_asked; }   /* the last keep_awake (the CyberSlate's idle sleep, powermenu.c) */
void keep_awake(void) {
	static double last = -1e9;
	awake_asked = now_ms();
	if (now_ms() - last < 20000) return;
	last = now_ms();
	if (access("/var/run/cyberslate/powerd.sock", F_OK) == 0) return;   /* (cyberslate-powerd: CyberSlate's awake.c owns idle sleep) */
	run_bg("lipc-set-prop -i com.lab126.powerd touchScreenSaverTimeout 1");
}

int wifi_ip(char *out, size_t n) {
	out[0] = 0;
	int s = socket(AF_INET, SOCK_DGRAM, 0);
	if (s < 0) return 0;
	struct ifreq ifr;
	memset(&ifr, 0, sizeof(ifr));
	snprintf(ifr.ifr_name, sizeof(ifr.ifr_name), "%s", env_or("CYBERSLATE_WIFI_IF", "wlan0"));
	int ok = ioctl(s, SIOCGIFADDR, &ifr) == 0;
	close(s);
	if (!ok) {
		const char *fake = getenv("CYBERSLATE_FAKE_IP");   /* previews */
		if (fake) { snprintf(out, n, "%s", fake); return 1; }
		return 0;
	}
	struct sockaddr_in *a = (struct sockaddr_in *)&ifr.ifr_addr;
	snprintf(out, n, "%s", inet_ntoa(a->sin_addr));
	return 1;
}

/* ---- strings ------------------------------------------------------------------------------- */
void commas(char *out, size_t n, long v) {
	char t[32];
	snprintf(t, sizeof(t), "%ld", v < 0 ? -v : v);
	int len = (int)strlen(t), k = 0;
	char r[48];
	if (v < 0) r[k++] = '-';
	for (int i = 0; i < len; i++) {
		r[k++] = t[i];
		if ((len - i - 1) % 3 == 0 && i < len - 1) r[k++] = ',';
	}
	r[k] = 0;
	snprintf(out, n, "%s", r);
}
/* generate a 32-hex-char access token from 16 bytes of /dev/urandom (OUT ≥ 33); returns 0 and sets OUT to "" if
 * randomness is unavailable (callers reject short/empty tokens) */
int random_token(char *out) {
	unsigned char r[16];
	int fd = open("/dev/urandom", O_RDONLY), ok = fd >= 0 && read(fd, r, sizeof(r)) == (ssize_t)sizeof(r);
	if (fd >= 0) close(fd);
	out[0] = 0;
	if (!ok) { logm("no /dev/urandom: no token"); return 0; }
	for (int i = 0; i < 16; i++) snprintf(out + 2 * i, 3, "%02x", r[i]);
	return 1;
}
void sh_quote(char *out, size_t n, const char *s) {
	size_t k = 0;
	if (k + 1 < n) out[k++] = '\'';
	for (; *s && k + 5 < n; s++) {
		if (*s == '\'') { memcpy(out + k, "'\\''", 4); k += 4; }
		else out[k++] = *s;
	}
	if (k + 1 < n) out[k++] = '\'';
	out[k] = 0;
}
