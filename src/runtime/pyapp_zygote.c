/*
 * pyapp_zygote.c — warm Python zygote process, SCM_RIGHTS fork transport, and late-kill cleanup.
 */
#include "pyapp_internal.h"

/* ---- warm Python zygote: `cyberslate pyapp-zygote` (with memory cap, logging to logs/pyapp-zygote.txt) runs py/zygote.py,
 * pre-imports the SDK and standard library, and waits on a Unix datagram socket. Launching an app sends its id, dir,
 * and fds (stdin/stdout pipes, log, and mount-namespace fd on device) over SCM_RIGHTS; the forked child starts in
 * ~10 ms instead of a cold Python startup. Restarts automatically if it exits or if py/ changes; skipped in `cyberslate shot`
 * (CYBERSLATE_SHOT), and any failure falls back to a cold `pyapp-exec` start. */
static int zfd = -1, zready;
static pid_t zpid;
static unsigned long long zver;
static double zstarted, zfailed_at = -1e12;
static unsigned long long py_fingerprint(void) {
	char d[700];
	snprintf(d, sizeof(d), "%s/py", cs_dir);
	unsigned long long h = 1469598103934665603ULL;
	pa_fp_walk(d, "", &h, 0);
	return h;
}
static void zygote_stop(const char *why) {
	if (zfd >= 0) close(zfd);
	zfd = -1, zready = 0;
	if (zpid > 0) stop_child(zpid, 500), logm("pyapp: the warm Python stopped: %s", why);
	zpid = 0;
}
static void zygote_start(void) {
	if (getenv("CYBERSLATE_SHOT") || now_ms() - zfailed_at < 60000) return;
	if (geteuid() == 0 && !jail_has_setns()) return;   /* (kernel lacks setns/CONFIG_NAMESPACES: cold pyapp-exec uses unshare) */
	int sv[2];
	if (socketpair(AF_UNIX, SOCK_DGRAM, 0, sv)) return;
	pid_t p = fork();
	if (p == 0) {
		int nul = open("/dev/null", O_RDWR);
		dup2(sv[1], 0);
		if (nul >= 0) dup2(nul, 1);
		if (sv[0] > 2) close(sv[0]);
		if (sv[1] > 2) close(sv[1]);
		execl(self_exe, self_exe, "pyapp-zygote", (char *)NULL);
		_exit(127);
	}
	close(sv[1]);
	if (p < 0) { close(sv[0]); return; }
	zfd = sv[0], zpid = p, zready = 0, zver = py_fingerprint(), zstarted = now_ms();
	fcntl(zfd, F_SETFD, FD_CLOEXEC), fcntl(zfd, F_SETFL, O_NONBLOCK);
}
void pa_zygote_tick(void) {   /* (pyapp_tick: each second) started, its "ready" heard, its end noticed */
	if (zpid > 0) {
		int st;
		if (waitpid(zpid, &st, WNOHANG) != 0) {
			zpid = 0, zfailed_at = now_ms();
			zygote_stop("it ended");
		}
	}
	if (zfd < 0) { zygote_start(); return; }
	if (!zready) {
		char b[64];
		ssize_t n = recv(zfd, b, sizeof(b) - 1, 0);
		if (n > 0 && !strncmp(b, "ready", 5)) zready = 1, logm("pyapp: the warm Python ready (%.0f ms)", now_ms() - zstarted);
		else if (now_ms() - zstarted > 20000) zfailed_at = now_ms(), zygote_stop("not ready in 20 s");
	}
}
double pa_zjail_ms = -1;   /* (the last warm start's namespace: how long it took to make; -1: none, not root) */
int pa_zygote_fork(PyApp *a) {   /* 1: A's process forked by the warm Python, its pipes in A->h */
	if (zfd < 0 || !zready) return 0;
	if (py_fingerprint() != zver) { zygote_stop("the SDK changed"); return 0; }
	int in[2], out[2];
	if (pipe(in)) return 0;
	if (pipe(out)) { close(in[0]), close(in[1]); return 0; }
	char lp[700], lq[720];
	struct stat st;
	snprintf(lp, sizeof(lp), "%s/logs/pyapp-%s.txt", cs_home, a->id);
	if (!stat(lp, &st) && st.st_size > 512 * 1024) snprintf(lq, sizeof(lq), "%s.1", lp), rename(lp, lq);
	int lf = open(lp, O_WRONLY | O_CREAT | O_APPEND, 0644);
	if (lf >= 0) {
		time_t t = time(NULL);
		char ts[32], hd[900];
		strftime(ts, sizeof(ts), "%Y-%m-%d %H:%M:%S", localtime(&t));
		int k = snprintf(hd, sizeof(hd), "=== %s %s: the warm Python %s\n", ts, a->id, a->dir);
		if (write(lf, hd, (size_t)k) < 0) {}
	}
	char *o = NULL;
	size_t ol = 0, oc = 0;
	json_put(&o, &ol, &oc, "{\"id\":", 6), json_quote(&o, &ol, &oc, a->id, strlen(a->id));
	json_put(&o, &ol, &oc, ",\"dir\":", 7), json_quote(&o, &ol, &oc, a->dir, strlen(a->dir));
	/* (root, the slate: the app's namespace made here; the fork joins it and becomes the app's uid, or doesn't run) */
	int ns = -1, nfd = 3;
	if (geteuid() == 0) {
		/* (kept for the app's next start while its paths are the same folders: making one forks cyberslate, ~60 ms on the
		 * slate, six times the rest of a warm start. The key: each path, its inode, how it is given) */
		JailPath jp[JP_MAX];
		char u[64], key[1600] = "";
		double t0 = now_ms();
		int n = pa_jail_paths(a->id, a->dir, jp);
		for (int i = 0; i < n; i++) {
			struct stat st = {0};
			stat(jp[i].path, &st);
			size_t kl = strlen(key);
			snprintf(key + kl, sizeof(key) - kl, "%s|%llu|%llu|%d;", jp[i].path, (unsigned long long)st.st_dev, (unsigned long long)st.st_ino, jp[i].rw);
		}
		if (a->ns_fd > 0 && (!a->ns_key || strcmp(a->ns_key, key))) close(a->ns_fd), a->ns_fd = 0;
		if (a->ns_fd <= 0) {
			int f = jail_fd(jp, n);
			if (f >= 0) { a->ns_fd = f; free(a->ns_key); a->ns_key = strdup(key); }
		}
		ns = a->ns_fd > 0 ? dup(a->ns_fd) : -1;
		if (ns >= 0) fcntl(ns, F_SETFD, FD_CLOEXEC);
		if (ns < 0) {
			logm("pyapp %s: its namespace couldn't be made (%s): a cold start", a->id, strerror(errno));
			free(o), close(in[0]), close(in[1]), close(out[0]), close(out[1]);
			if (lf >= 0) close(lf);
			return 0;
		}
		pa_zjail_ms = now_ms() - t0;
		snprintf(u, sizeof(u), ",\"uid\":%u", (unsigned)jail_uid(a->id));
		json_put(&o, &ol, &oc, u, strlen(u));
		nfd = 4;
	}
	json_put(&o, &ol, &oc, "}", 1);
	int fds[4] = {in[0], out[1], lf >= 0 ? lf : out[1], ns};
	char cbuf[CMSG_SPACE(sizeof(fds))];
	memset(cbuf, 0, sizeof(cbuf));
	struct iovec iov = {o, ol};
	struct msghdr m = {.msg_iov = &iov, .msg_iovlen = 1, .msg_control = cbuf, .msg_controllen = CMSG_SPACE(sizeof(int) * (size_t)nfd)};
	struct cmsghdr *c = CMSG_FIRSTHDR(&m);
	c->cmsg_level = SOL_SOCKET, c->cmsg_type = SCM_RIGHTS, c->cmsg_len = CMSG_LEN(sizeof(int) * (size_t)nfd);
	memcpy(CMSG_DATA(c), fds, sizeof(int) * (size_t)nfd);
	ssize_t sent = o ? sendmsg(zfd, &m, 0) : -1;
	free(o);
	close(in[0]), close(out[1]);
	if (lf >= 0) close(lf);
	if (ns >= 0) close(ns);
	pid_t pid = 0;
	double until = now_ms() + 1500;
	while (sent > 0 && !pid && now_ms() < until) {   /* its answer: "pid N" */
		struct pollfd pf = {zfd, POLLIN, 0};
		if (poll(&pf, 1, 100) <= 0) continue;
		char b[64];
		ssize_t n = recv(zfd, b, sizeof(b) - 1, 0);
		if (n > 4 && !strncmp(b, "pid ", 4)) b[n] = 0, pid = (pid_t)atol(b + 4);
	}
	if (pid <= 0) {
		close(in[1]), close(out[0]);
		zfailed_at = now_ms(), zygote_stop(sent > 0 ? "no answer to a start" : "a start couldn't be sent");
		return 0;
	}
	a->h.pid = pid, a->h.wfd = in[1], a->h.rfd = out[0], a->h.gen++;
	fcntl(a->h.rfd, F_SETFL, O_NONBLOCK), fcntl(a->h.wfd, F_SETFL, O_NONBLOCK);
	fcntl(a->h.wfd, F_SETFD, FD_CLOEXEC), fcntl(a->h.rfd, F_SETFD, FD_CLOEXEC);
	return 1;
}
#define LATE_KILL_MAX 32
static pid_t late_kill[LATE_KILL_MAX];
static double late_at[LATE_KILL_MAX];
static unsigned long long late_start[LATE_KILL_MAX];
static unsigned long long proc_starttime(pid_t p) {   /* Linux /proc/PID/stat field 22 (0 on non-Linux or gone) */
#ifdef __linux__
	char path[64], buf[1024];
	snprintf(path, sizeof(path), "/proc/%d/stat", (int)p);
	int n = read_file(path, buf, sizeof(buf));
	if (n <= 0) return 0;
	char *rp = strrchr(buf, ')');
	if (!rp) return 0;
	char *s = rp + 1;
	for (int f = 3; f <= 21; f++) {
		while (*s == ' ') s++;
		while (*s && *s != ' ') s++;
	}
	return *s ? strtoull(s, NULL, 10) : 0;
#else
	(void)p;
	return 1;
#endif
}
void pa_halt(PyApp *a) {   /* its process stopped: ours waited for; a warm one's (the zygote reaps it) signalled */
	if (!a->warm) { helper_stop(&a->h); return; }
	pid_t p = a->h.pid;
	helper_release(&a->h);
	a->warm = 0;
	if (p <= 0) return;
	unsigned long long st = proc_starttime(p);
	kill(p, SIGTERM);
	if (!st) return;
	for (int i = 0; i < LATE_KILL_MAX; i++)
		if (!late_kill[i]) { late_kill[i] = p, late_at[i] = now_ms() + HELPER_STOP_MS, late_start[i] = st; break; }
}
void pa_late_kills(void) {   /* (a warm one that didn't go on SIGTERM: SIGKILL, verified against PID reuse) */
	for (int i = 0; i < LATE_KILL_MAX; i++) {
		if (!late_kill[i]) continue;
		if (kill(late_kill[i], 0) != 0) { late_kill[i] = 0; continue; }
		if (now_ms() > late_at[i]) {
			unsigned long long st = proc_starttime(late_kill[i]);
			if (st && st == late_start[i]) {
				kill(late_kill[i], SIGKILL);
				logm("pyapp: pid %d killed", (int)late_kill[i]);
			}
			late_kill[i] = 0;
		}
	}
}

