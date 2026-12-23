/*
 * piggyback_serve.c — Piggyback's page and HTTP relay: `cyberslate piggyback-serve PORT TOKEN SPOOL`, a helper child of
 * piggyback.c on toolkit/httpd.c. The slate is on its own network with no internet; a phone joined to it keeps its
 * cellular, and the page it opens here carries the slate's requests out: it asks for the next one, fetches its file
 * from here, posts it to the address named with the key given, and posts the answer back. The page knows nothing of
 * what it carries.
 *
 * One browser at a time, and only after the slate's own screen allowed it (piggyback.c's card): the key goes to no
 * page that wasn't.
 *   GET  /TOKEN/                      the page (CYBERSLATE_DIR/pages/piggyback.html)
 *   POST /TOKEN/hello  [sid=S]        a browser asks: {"sid":S,"state":"wait"|"ok"|"denied"|"busy"} (a new one: `ask`)
 *   GET  /TOKEN/next?sid=S            {"state":…[,"job":{"id","url","auth","file","name","fields":{…}}]}: polled
 *   GET  /TOKEN/file/ID?sid=S         the job's file
 *   POST /TOKEN/result/ID?sid=S&status=N   the answer's body → SPOOL/ID.out (0600), `done ID N`
 * Lines in (stdin):  allow SID | deny SID | forget | job ID\tURL\tAUTH\tFILE\tNAME\tFIELDS (k=v&k=v) | drop ID
 * Lines out (stdout): ready PORT | ask IP\tUSER-AGENT\tSID | alive (the allowed page polls: every 2 s at most) |
 *                     sent ID (its file was fetched) | done ID STATUS | bad WHY
 * stdin is watched beside the socket: a line is taken as it comes, and the screen's end of it closed (the screen
 * stopped the page, or the shell is gone) ends the server and frees the port.
 */
#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <poll.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <time.h>
#include <unistd.h>

#include "cab_web.h"
#include "httpd.h"
#include "json.h"
#include "cyberslate.h"

#define NJOB 8
#define FILE_MAX (48u << 20)
#define RESULT_MAX (1u << 20)
typedef struct { long id; int handed; char url[320], auth[260], file[700], name[80], fields[400]; } SJob;
static SJob jobs[NJOB];
static const char *token, *spool;
static char sid[40];          /* the browser that asked last ("": none yet) */
static int allowed;           /* 0 asked, 1 allowed, -1 denied */
static double seen_at, alive_said;

static void say(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
static void say(const char *fmt, ...) {
	va_list ap;
	va_start(ap, fmt);
	vprintf(fmt, ap);
	va_end(ap);
	putchar('\n');
	fflush(stdout);
}
static double mono(void) {
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return ts.tv_sec + ts.tv_nsec / 1e9;
}
static SJob *job_by(long id) {
	for (int i = 0; i < NJOB; i++)
		if (jobs[i].id == id && id > 0) return &jobs[i];
	return NULL;
}

/* ---- the screen's lines ------------------------------------------------------------------------------------------ */
static char *field(char **p) {   /* the next tab-separated field of *P ("" at the end) */
	char *s = *p, *t = strchr(s, '\t');
	if (t) *t = 0, *p = t + 1;
	else *p = s + strlen(s);
	return s;
}
static void take(char *l) {
	if (!strncmp(l, "allow ", 6)) { if (sid[0] && !strcmp(l + 6, sid)) allowed = 1; }
	else if (!strncmp(l, "deny ", 5)) { if (sid[0] && !strcmp(l + 5, sid)) allowed = -1; }
	else if (!strcmp(l, "deny")) allowed = -1;
	else if (!strcmp(l, "forget")) sid[0] = 0, allowed = 0;
	else if (!strncmp(l, "drop ", 5)) {
		SJob *j = job_by(atol(l + 5));
		if (j) memset(j, 0, sizeof(*j));
	} else if (!strncmp(l, "job ", 4)) {
		char *p = l + 4;
		long id = atol(field(&p));
		SJob *j = NULL;
		for (int i = 0; i < NJOB && !j; i++)
			if (!jobs[i].id) j = &jobs[i];
		if (!j || id <= 0) { say("done %ld 0", id); return; }   /* (full: it fails at once) */
		memset(j, 0, sizeof(*j));
		j->id = id;
		snprintf(j->url, sizeof(j->url), "%s", field(&p));
		snprintf(j->auth, sizeof(j->auth), "%s", field(&p));
		snprintf(j->file, sizeof(j->file), "%s", field(&p));
		snprintf(j->name, sizeof(j->name), "%s", field(&p));
		snprintf(j->fields, sizeof(j->fields), "%s", field(&p));
	}
}
static void drain(void) {
	static char in[4096];
	static size_t nin;
	for (;;) {
		ssize_t r = read(0, in + nin, sizeof(in) - 1 - nin);
		if (r == 0 || (r < 0 && errno != EAGAIN && errno != EINTR)) { httpd_done = 1; return; }   /* (the screen's end closed) */
		if (r < 0) return;   /* (nothing more now) */
		nin += (size_t)r;
		char *nl;
		while ((nl = memchr(in, '\n', nin))) {
			*nl = 0;
			take(in);
			size_t k = (size_t)(nl + 1 - in);
			memmove(in, nl + 1, nin - k), nin -= k;
		}
		if (nin == sizeof(in) - 1) nin = 0;   /* (a line too long: dropped) */
	}
}

/* ---- the requests ------------------------------------------------------------------------------------------------ */
static void reply_json(int fd, int code, const char *j) { httpd_reply(fd, code, "application/json", j, strlen(j)); }
static int query(const char *qs, const char *key, char *out, size_t n) {
	char b[2048];
	snprintf(b, sizeof(b), "%s", qs);
	return httpd_form(b, key, out, n);
}
static const char *state_name(void) { return allowed > 0 ? "ok" : allowed < 0 ? "denied" : "wait"; }
static int mine(const char *qs) {   /* the request names the browser that asked (and no other) */
	char s[40];
	return sid[0] && query(qs, "sid", s, sizeof(s)) && !strcmp(s, sid);
}
static void user_agent(const HttpReq *q, char *out, size_t n) {
	out[0] = 0;
	for (const char *l = strstr(q->head, "\r\n"); l; l = strstr(l + 2, "\r\n"))
		if (!strncasecmp(l + 2, "User-Agent:", 11)) {
			const char *v = l + 13;
			while (*v == ' ') v++;
			snprintf(out, n, "%.*s", (int)strcspn(v, "\r\n"), v);
			for (char *c = out; *c; c++)
				if (*c == '\t') *c = ' ';
			return;
		}
}
static void peer(int fd, char *out, size_t n) {
	struct sockaddr_in a;
	socklen_t al = sizeof(a);
	snprintf(out, n, "?");
	if (getpeername(fd, (struct sockaddr *)&a, &al) == 0 && a.sin_family == AF_INET) inet_ntop(AF_INET, &a.sin_addr, out, (socklen_t)n);
}
static void send_page(int fd) {
	char p[700];
	snprintf(p, sizeof(p), "%s/pages/piggyback.html", cs_dir);
	FILE *f = fopen(p, "r");
	static char b[65536];
	size_t n = f ? fread(b, 1, sizeof(b), f) : 0;
	if (f) fclose(f);
	if (!n) { httpd_text(fd, 404, "the page is missing"); return; }
	httpd_reply(fd, 200, "text/html; charset=utf-8", b, n);
}
static void send_file(int fd, SJob *j) {
	struct stat st;
	int f = open(j->file, O_RDONLY);
	if (f < 0 || fstat(f, &st) < 0 || st.st_size <= 0 || (size_t)st.st_size > FILE_MAX) {
		if (f >= 0) close(f);
		httpd_text(fd, 404, "no file");
		return;
	}
	char h[300], b[65536];
	int k = snprintf(h, sizeof(h), "HTTP/1.1 200 OK\r\nContent-Type: application/octet-stream\r\nContent-Length: %lld\r\n"
				       "Cache-Control: no-store\r\nConnection: close\r\n\r\n", (long long)st.st_size);
	int ok = write(fd, h, (size_t)k) == k;
	for (ssize_t r; ok && (r = read(f, b, sizeof(b))) > 0;)
		for (ssize_t at = 0, w; at < r; at += w)
			if ((w = write(fd, b + at, (size_t)(r - at))) <= 0) { ok = 0; break; }
	close(f);
	if (ok) say("sent %ld", j->id);
}
static void next(int fd) {
	char *o = NULL, num[64];
	size_t ol = 0, oc = 0;
#define PUT(s) json_put(&o, &ol, &oc, s, strlen(s))
#define QUOTE(s) json_quote(&o, &ol, &oc, s, strlen(s))
	PUT("{\"state\":\""), PUT(state_name()), PUT("\"");
	SJob *j = NULL;
	for (int i = 0; i < NJOB && allowed > 0; i++)
		if (jobs[i].id && !jobs[i].handed && (!j || jobs[i].id < j->id)) j = &jobs[i];
	if (j) {
		j->handed = 1;
		snprintf(num, sizeof(num), ",\"job\":{\"id\":%ld,\"file\":\"file/%ld\",\"url\":", j->id, j->id);
		PUT(num), QUOTE(j->url), PUT(",\"auth\":"), QUOTE(j->auth), PUT(",\"name\":"), QUOTE(j->name), PUT(",\"fields\":{");
		char f[400];
		snprintf(f, sizeof(f), "%s", j->fields);
		int first = 1;
		for (char *p = f; p && *p;) {   /* (k=v&k=v, urlencoded) */
			char *amp = strchr(p, '&'), *eq;
			if (amp) *amp = 0;
			if ((eq = strchr(p, '=')) && httpd_url_decode(eq + 1)) {
				*eq = 0;
				if (!first) PUT(",");
				QUOTE(p), PUT(":"), QUOTE(eq + 1), first = 0;
			}
			p = amp ? amp + 1 : NULL;
		}
		PUT("}}");
	}
	PUT("}");
	if (o) reply_json(fd, 200, o);
	free(o);
#undef PUT
#undef QUOTE
}
static void serve(int fd) {
	HttpReq q;
	if (httpd_read(fd, &q, RESULT_MAX) != 0) return;
	size_t tl = strlen(token);
	if (!(q.path[0] == '/' && !strncmp(q.path + 1, token, tl) && (!q.path[1 + tl] || q.path[1 + tl] == '/'))) {
		httpd_text(fd, 404, "not here");
		return;
	}
	const char *rest = q.path + 1 + tl;
	int get = !strcmp(q.method, "GET"), post = !strcmp(q.method, "POST");
	if (get && (!*rest || !strcmp(rest, "/"))) { send_page(fd); return; }
	if (post && !strcmp(rest, "/hello")) {
		char s[40] = "", j[120];
		httpd_form(q.body, "sid", s, sizeof(s));
		if (!(s[0] && sid[0] && !strcmp(s, sid))) {   /* (not the browser we know: a new one asks) */
			if (sid[0] && allowed > 0 && mono() - seen_at < 10) { reply_json(fd, 200, "{\"state\":\"busy\"}"); return; }
			char ip[64], ua[400];
			if (!random_token(sid)) { reply_json(fd, 500, "{\"state\":\"denied\"}"); return; }
			allowed = 0;
			peer(fd, ip, sizeof(ip)), user_agent(&q, ua, sizeof(ua));
			say("ask %s\t%s\t%s", ip, ua, sid);
		}
		seen_at = mono();
		snprintf(j, sizeof(j), "{\"sid\":\"%s\",\"state\":\"%s\"}", sid, state_name());
		reply_json(fd, 200, j);
		return;
	}
	if (!mine(q.query)) { reply_json(fd, 403, "{\"state\":\"gone\"}"); return; }
	seen_at = mono();
	if (get && !strcmp(rest, "/next")) {
		if (allowed > 0 && seen_at - alive_said >= 2) say("alive"), alive_said = seen_at;
		next(fd);
		return;
	}
	if (allowed <= 0) { reply_json(fd, 403, "{\"state\":\"wait\"}"); return; }
	if (get && (!strcmp(rest, "/files") || !strncmp(rest, "/files/", 7))) {
		char base[96], qs[64];
		snprintf(base, sizeof(base), "/%s", token);
		snprintf(qs, sizeof(qs), "?sid=%s", sid);
		if (cab_web_serve(fd, rest, q.query, base, qs, "Piggyback")) return;
	}
	if (get && !strncmp(rest, "/file/", 6)) {
		SJob *j = job_by(atol(rest + 6));
		if (j) send_file(fd, j);
		else httpd_text(fd, 404, "no such job");
		return;
	}
	if (post && !strncmp(rest, "/result/", 8)) {
		SJob *j = job_by(atol(rest + 8));
		char st[16] = "0", p[800];
		if (!j) { httpd_text(fd, 404, "no such job"); return; }
		query(q.query, "status", st, sizeof(st));
		snprintf(p, sizeof(p), "%s/%ld.out", spool, j->id);
		int f = open(p, O_WRONLY | O_CREAT | O_TRUNC, 0600);
		int ok = f >= 0 && write(f, q.body, q.nbody) == (ssize_t)q.nbody;
		if (f >= 0) close(f);
		say("done %ld %d", j->id, ok ? atoi(st) : 0);
		memset(j, 0, sizeof(*j));
		httpd_text(fd, 200, "ok");
		return;
	}
	httpd_text(fd, 404, "not here");
}

int piggyback_serve_main(int argc, char **argv) {
	if (argc < 5) { fprintf(stderr, "usage: cyberslate piggyback-serve PORT TOKEN SPOOL\n"); return 2; }
	cs_dir = env_or("CYBERSLATE_DIR", "/mnt/us/cyberslate");
	cs_home = env_or("CYBERSLATE_HOME", cs_dir);
	int port = atoi(argv[2]);
	token = argv[3], spool = argv[4];
	if (strlen(token) < 16) { say("bad a short token"); return 1; }
	fcntl(0, F_SETFL, fcntl(0, F_GETFL) | O_NONBLOCK);
	char err[200];
	int s = httpd_listen(port, err, sizeof(err));
	if (s < 0) { say("bad %s", err); return 1; }
	say("ready %d", port);
	fcntl(s, F_SETFL, fcntl(s, F_GETFL) | O_NONBLOCK);
	while (!httpd_done) {   /* (httpd_loop, with the screen's lines beside the requests) */
		struct pollfd p[2] = {{0, POLLIN, 0}, {s, POLLIN, 0}};
		if (poll(p, 2, -1) < 0) {
			if (errno == EINTR) continue;
			break;
		}
		if (p[0].revents) drain();
		if (httpd_done || !(p[1].revents & POLLIN)) continue;
		int c = accept(s, NULL, NULL);
		if (c < 0) continue;   /* (it left before it was taken: S doesn't block, the screen's lines are still heard) */
		fcntl(c, F_SETFL, fcntl(c, F_GETFL) & ~O_NONBLOCK);
		struct timeval tv = {2, 0};
		setsockopt(c, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
		serve(c);
		close(c);
	}
	close(s);
	httpd_firewall(port, 0);
	return 0;
}
