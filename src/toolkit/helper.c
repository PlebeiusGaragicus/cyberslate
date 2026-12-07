/*
 * helper.c — see helper.h.
 */
#include <errno.h>
#include <poll.h>
#include <fcntl.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

#include "helper.h"
#include "ui.h"

#define OUT_MAX (1u << 20)   /* lines waiting for a helper that doesn't read: past this they are dropped */

/* A Helper that is all zeros (a static one inside a struct, never given HELPER_INIT) has never run: its pipes are
 * none, not fd 0. Until 2026-11-30 the first start of such a one closed fd 0 twice (helper_stop's close_pipes), and
 * whatever of ours had been given that number since: every Python app's first open did (pyapp.c's PyApp.h, its
 * WebSockets, its turns), and a job's pipe that had landed on 0 was closed unread, its callback never called (the
 * Vibe code app's check, lost whenever two turns overlapped: tools/vibecoder-test.py). Every call here begins by
 * putting that right. */
static void fresh(Helper *h) {
	if (!h->gen && !h->pid && !h->wfd && !h->rfd) h->wfd = h->rfd = -1;
}
int helper_running(Helper *h) {
	fresh(h);
	if (h->pid <= 0) return 0;
	int st;
	if (waitpid(h->pid, &st, WNOHANG) == 0) return 1;
	h->pid = 0;   /* (ended: reaped just now, or by jobs_reap's waitpid(-1) before) */
	return 0;
}
static void close_pipes(Helper *h) {
	if (h->wfd >= 0) close(h->wfd);
	if (h->rfd >= 0) close(h->rfd);
	h->wfd = h->rfd = -1, h->have = 0, h->skip = 0, h->gen++;
	free(h->out), h->out = NULL, h->nout = 0;
	free(h->big), h->big = NULL, h->bigcap = 0;
}
void helper_stop(Helper *h) {
	fresh(h);
	close_pipes(h);
	if (h->pid > 0) stop_child(h->pid, HELPER_STOP_MS);
	h->pid = 0;
}
void helper_release(Helper *h) {
	fresh(h);
	close_pipes(h);
	h->pid = 0;
}
int helper_start(Helper *h, char *const argv[], const char *const env[]) {
	helper_stop(h);
	int in[2], out[2];
	if (!argv || !argv[0] || pipe(in) < 0) return 0;
	if (pipe(out) < 0) { close(in[0]), close(in[1]); return 0; }
	pid_t p = fork();
	if (p == 0) {   /* (a parent with no stdin gets a pipe end as fd 0: copied above 2 first, or closing it would close
			 * the child's new stdin: 2026-11-29, a Python app under `rossini shot` read nothing) */
		int i0 = fcntl(in[0], F_DUPFD, 3), o1 = fcntl(out[1], F_DUPFD, 3), fds[4] = {in[0], in[1], out[0], out[1]};
		for (int k = 0; k < 4; k++)
			if (fds[k] > 1) close(fds[k]);
		dup2(i0, 0), dup2(o1, 1);
		close(i0), close(o1);
		for (int i = 0; env && env[i] && env[i + 1]; i += 2) setenv(env[i], env[i + 1], 1);
		execv(argv[0], argv);
		_exit(127);
	}
	close(in[0]), close(out[1]);
	if (p < 0) { close(in[1]), close(out[0]); return 0; }
	h->pid = p, h->wfd = in[1], h->rfd = out[0], h->gen++;
	fcntl(h->rfd, F_SETFL, O_NONBLOCK), fcntl(h->wfd, F_SETFL, O_NONBLOCK);
	fcntl(h->wfd, F_SETFD, FD_CLOEXEC), fcntl(h->rfd, F_SETFD, FD_CLOEXEC);
	return 1;
}
static void flush_out(Helper *h) {   /* what waits goes, as far as the pipe takes it */
	while (h->nout && h->wfd >= 0) {
		ssize_t w = write(h->wfd, h->out, h->nout);
		if (w < 0 && errno == EINTR) continue;
		if (w <= 0) {
			if (w < 0 && errno != EAGAIN) free(h->out), h->out = NULL, h->nout = 0;   /* (EPIPE: it's gone; poll says so) */
			return;
		}
		memmove(h->out, h->out + w, h->nout - (size_t)w);
		h->nout -= (size_t)w;
	}
}
int helper_flush(Helper *h, int timeout_ms) {   /* (helper.h) */
	double end = now_ms() + timeout_ms;
	flush_out(h);
	while (h->nout && h->wfd >= 0 && now_ms() < end) {
		struct pollfd p = {h->wfd, POLLOUT, 0};
		if (poll(&p, 1, 50) > 0) flush_out(h);
	}
	return h->nout == 0;
}
void helper_send(Helper *h, const char *s, size_t n) {
	fresh(h);
	if (h->wfd < 0 || !n) return;
	flush_out(h);
	if (!h->nout) {   /* (nothing before it: straight into the pipe) */
		ssize_t w;
		while ((w = write(h->wfd, s, n)) < 0 && errno == EINTR) {}
		if (w < 0 && errno != EAGAIN) return;
		if (w > 0) s += w, n -= (size_t)w;
		if (!n) return;
	}
	if (h->nout + n > OUT_MAX) { logm("helper %d isn't reading: %zu bytes dropped", (int)h->pid, n); return; }
	char *o = realloc(h->out, h->nout + n);
	if (!o) return;
	memcpy(o + h->nout, s, n);
	h->out = o, h->nout += n;
}
void helper_sendf(Helper *h, const char *fmt, ...) {
	if (h->wfd < 0) return;
	char b[8192];
	va_list ap;
	va_start(ap, fmt);
	int n = vsnprintf(b, sizeof(b) - 1, fmt, ap);
	va_end(ap);
	if (n < 0) return;
	if (n > (int)sizeof(b) - 2) n = (int)sizeof(b) - 2;
	b[n++] = '\n';
	helper_send(h, b, (size_t)n);
}
int helper_poll(Helper *h, void (*on_line)(char *l)) {
	fresh(h);
	if (h->rfd < 0) return 0;
	flush_out(h);
	for (;;) {
		char *buf = h->big ? h->big : h->buf;
		size_t cap = h->big ? h->bigcap : sizeof(h->buf);
		if (h->have >= cap - 1 && cap < h->line_max) {   /* (a long line, as this helper allows: a bigger buffer) */
			size_t nc = cap * 4 < h->line_max ? cap * 4 : h->line_max;
			char *nb = realloc(h->big, nc);
			if (nb) {
				if (!h->big) memcpy(nb, h->buf, h->have);
				h->big = buf = nb, h->bigcap = cap = nc;
			}
		}
		ssize_t r = read(h->rfd, buf + h->have, cap - 1 - h->have);
		if (r < 0 && errno == EINTR) continue;
		if (r == 0 || (r < 0 && errno != EAGAIN)) {   /* it ended */
			close_pipes(h);
			if (h->pid > 0) stop_child(h->pid, HELPER_STOP_MS);   /* (gone already: only reaped) */
			h->pid = 0;
			return -1;
		}
		if (r < 0) return 0;
		h->have += (size_t)r;
		char *nl;
		while ((nl = memchr(buf, '\n', h->have))) {
			*nl = 0;
			size_t used = (size_t)(nl + 1 - buf);
			if (h->skip) h->skip = 0;   /* (the end of a line too long: gone) */
			else if (on_line) {
				unsigned g = h->gen;
				on_line(buf);
				if (h->gen != g) return 0;   /* (the line stopped or restarted it: this buffer went with it) */
			}
			memmove(buf, buf + used, h->have - used);
			h->have -= used;
		}
		if (h->have >= cap - 1 && cap >= (h->line_max > sizeof(h->buf) ? h->line_max : sizeof(h->buf))) h->have = 0, h->skip = 1;
	}
}

/* ---- the loop's watch -------------------------------------------------------------------------------------------- */
static struct { Helper *h; void (*poll)(void); } watched[HELPERS_WATCHED];
static int nwatched;
void helper_watch(Helper *h, void (*poll)(void)) {
	for (int i = 0; i < nwatched; i++)
		if (watched[i].h == h) { watched[i].poll = poll; return; }
	if (nwatched < HELPERS_WATCHED) watched[nwatched].h = h, watched[nwatched].poll = poll, nwatched++;
}
int helpers_fds(int *fds, int max) {   /* (a stopped or restarted helper: its rfd, -1 or the new pipe, read each time) */
	int n = 0;
	for (int i = 0; i < nwatched && n < max; i++) {
		fresh(watched[i].h);
		if (watched[i].h->rfd >= 0) fds[n++] = watched[i].h->rfd;
	}
	return n;
}
int helpers_ready(int fd) {   /* (helper_poll reads to EAGAIN or closes: a readable pipe can't spin the loop) */
	for (int i = 0; i < nwatched; i++)
		if (watched[i].h->rfd == fd) { watched[i].poll(); return 1; }
	return 0;
}
