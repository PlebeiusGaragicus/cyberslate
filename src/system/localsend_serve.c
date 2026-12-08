/*
 * localsend_serve.c — a LocalSend receiver over plain HTTP (2026-12-08, docs/proposal-localsend.md of kindle-hacking):
 * the helper child of the LocalSend overlay (localsend.c), which is the only thing that starts it; nothing at boot.
 *
 *   rossini localsend-serve SPOOL [--kinds book,audio,image,text|any] [--max-files N] [--max-bytes B] [--pin NNNN]
 *           [--port 53317] [--alias NAME] [--if IF] [--idle S] [--beacon S] [--stamp] [--no-drop] [--accept-all]
 *
 * A phone's LocalSend sees NAME and sends to it; what comes is written under SPOOL/SESSION/ and nowhere else, and only
 * after the Kindle's own screen said yes: a send is told as an `ask` line and waits (its connection held, ASK_S at most)
 * for `allow SESSION` or `deny SESSION` on stdin. Only files of the KINDS asked for are taken (by their names; what
 * came is then looked at: an "epub" that isn't a zip is refused); the rest is left out of the answer, which LocalSend
 * reads as "not wanted". --accept-all: no question (the tests, and the spike by hand over SSH).
 *   UDP 224.0.0.167:53317  our announcement at the start and at a new address (`announce:true`, `protocol:"http"`); a
 *                          peer's announcement is answered by the same packet with `announce:false` (the protocol's
 *                          fallback: no TLS client here to POST /register to an https phone). --beacon S: that
 *                          packet again every S s, unasked
 *   POST /api/localsend/v2/register, GET …/info       who we are (a phone that heard us asks here before it lists us)
 *   POST …/prepare-upload[?pin=]                      a session: {"sessionId","files":{ID:TOKEN}}; a text only: 204;
 *                                                     401 the PIN, 403 declined or nothing wanted, 409 another
 *                                                     sender's session, 429 too many wrong PINs
 *   POST …/upload?sessionId=&fileId=&token=           the bytes (a Content-Length or chunked) → .NAME.part → NAME;
 *                                                     the sender's address, the size and the sha256 (if given) checked
 *   POST …/cancel?sessionId=                          the session dropped
 * One connection at a time (a phone's second parallel upload waits in the backlog); while a send waits for its answer
 * others are told who we are, or 409. Root only opens and closes the firewall (tcp PORT, udp 53317) and waits: the
 * sockets are read by a child that is nobody (--no-drop: not). It ends on SIGTERM/SIGINT, with its parent, when its
 * stdin closes while it asks, and after --idle seconds with no send's request (0: never). 500 MB are kept free, a file
 * is 2 GB at most.
 * Lines on stdout (--stamp: seconds since the start first; \t before a path or a name: they have spaces):
 *   ready PORT ALIAS IP FINGERPRINT | ask SESSION\tIP\tALIAS\tMODEL\tFILES\tBYTES\tSKIPPED\tNAME… (three at most) |
 *   none IP\tALIAS\tSKIPPED (nothing in it was wanted) | text SESSION\tALIAS\tPATH | denied SESSION | gone SESSION (the
 *   sender left, or no answer came) | file SIZE\tPATH | prog DONE SIZE\tPATH | got SIZE\tPATH\tSECONDS\tMB/s |
 *   done SESSION FILES | cancel SESSION | pin-wrong N | bad WHY | end WHY
 *   and for a reader: udp IP JSON | udp-out announce|reply|beacon | req IP METHOD PATH?QUERY len=N [chunked] ua=… |
 *   info JSON | offer SIZE NAME type=… | session SESSION IP ALIAS FILES BYTES
 */
#include <arpa/inet.h>
#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <net/if.h>
#include <netinet/in.h>
#include <poll.h>
#include <pwd.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <sys/time.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>
#ifdef __linux__
#include <sys/prctl.h>
#endif

#include "abook.h"
#include "bearssl_hash.h"
#include "httpd.h"
#include "json.h"
#include "rossini.h"

#define GROUP "224.0.0.167"
#define MPORT 53317                     /* the group's port, whatever --port the HTTP side has (a test beside the Mac's own LocalSend) */
#define API "/api/localsend/v2/"
#define NFILE 500
#define JSON_MAX (4u << 20)             /* a prepare-upload: 500 files, a text's preview */
#define FILE_MAX (2000LL * 1000 * 1000)
#define KEEP_FREE (500LL * 1000 * 1000)
#define SESSION_QUIET 30                /* a session with nothing coming for this long gives way to another sender */
#define ASK_S 90                        /* the Kindle's card: no answer in this long is a no */
#define PIN_WRONG_MAX 5

typedef struct { char id[80], name[256], token[33], sha[65]; long long size; int got, kind; } LsFile;
static struct { char id[33], ip[64], dir[1200]; LsFile f[NFILE]; int n, left; double seen; } ses;
static int port = 53317, idle_s = 600, beacon_s, stamp, accept_all, kinds = LS_ANY, max_files, pin_wrong, lsock = -1;
static long long max_bytes;
static const char *spool, *alias, *ifname, *pin = "";
static char fpr[33];
static struct in_addr my_ip;
static struct sockaddr_in group;
static double t0;

static double mono(void) {
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (double)ts.tv_sec + (double)ts.tv_nsec / 1e9;
}
static void say(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
static void say(const char *fmt, ...) {
	va_list ap;
	if (stamp) printf("%8.2f ", mono() - t0);
	va_start(ap, fmt);
	vprintf(fmt, ap);
	va_end(ap);
	putchar('\n');
	fflush(stdout);
}
static char *oneline(const char *s, char *out, size_t n) {   /* S for a log line: no control characters, N - 1 at most */
	size_t k = 0;
	for (; *s && k + 1 < n; s++) out[k++] = (unsigned char)*s < 32 || *s == 127 ? ' ' : *s;
	out[k] = 0;
	return out;
}

/* ---- kinds (rossini.h): what a file is, by its name, and whether its first bytes agree ---------------------------- */
static int ext_in(const char *name, const char *const *list) {
	const char *e = strrchr(name, '.');
	for (int i = 0; e && list[i]; i++)
		if (!strcasecmp(e, list[i])) return 1;
	return 0;
}
int localsend_kind(const char *name) {
	static const char *const BOOK[] = {".epub", ".mobi", ".azw", ".azw3", ".kfx", NULL};   /* (what the Reader finds: reader_find_cmd) */
	static const char *const AUDIO[] = {".mp3", ".m4b", ".m4a", NULL};                    /* (Audiobooks'; not .mp4: a phone's is a video) */
	static const char *const IMAGE[] = {".jpg", ".jpeg", ".png", ".gif", ".bmp", NULL};   /* (what the slate draws; not HEIC) */
	return ext_in(name, BOOK) ? LS_BOOK : ext_in(name, AUDIO) ? LS_AUDIO : ext_in(name, IMAGE) ? LS_IMAGE : 0;
}
int localsend_kinds(const char *list) {   /* "audio,image" → LS_AUDIO | LS_IMAGE; "", "any" or a word we don't know: LS_ANY */
	static const struct { const char *w; int k; } W[] = {{"book", LS_BOOK}, {"audio", LS_AUDIO}, {"image", LS_IMAGE}, {"text", LS_TEXT}};
	int m = 0;
	for (const char *p = list; p && *p;) {
		size_t l = strcspn(p, ", ");
		int k = 0;
		for (size_t i = 0; i < sizeof(W) / sizeof(*W); i++)
			if (strlen(W[i].w) == l && !strncasecmp(p, W[i].w, l)) k = W[i].k;
		if (l && !k) return LS_ANY;
		m |= k, p += l;
		while (*p == ',' || *p == ' ') p++;
	}
	return m ? m : LS_ANY;
}
int localsend_looks(int kind, const char *name, const unsigned char *b, size_t n) {
	static const char *const MOBI[] = {".mobi", ".azw", ".azw3", NULL}, *const MP3[] = {".mp3", NULL}, *const KFX[] = {".kfx", NULL};
	if (kind == LS_IMAGE)   /* (a phone's "IMG_1.PNG" may hold a JPEG: any picture will do) */
		return n >= 4 && (!memcmp(b, "\xff\xd8\xff", 3) || !memcmp(b, "\x89PNG", 4) || !memcmp(b, "GIF8", 4) || !memcmp(b, "BM", 2));
	if (kind == LS_BOOK) {
		if (ext_in(name, MOBI)) return n >= 68 && (!memcmp(b + 60, "BOOKMOBI", 8) || !memcmp(b + 60, "TEXtREAd", 8));
		if (ext_in(name, KFX)) return n >= 8 && (!memcmp(b, "\xea" "DRMION\xee", 8) || !memcmp(b, "CONT", 4));
		return n >= 4 && !memcmp(b, "PK\3\4", 4);
	}
	if (kind == LS_AUDIO) return ext_in(name, MP3) || (n >= 8 && !memcmp(b + 4, "ftyp", 4));   /* (an MP3 begins too many ways) */
	return 1;
}

/* ---- who we are -------------------------------------------------------------------------------------------------- */
static char *info_json(int announce) {   /* malloc'd; ANNOUNCE: 1 true, 0 false, -1 left out (an HTTP answer) */
	char *o = NULL, tail[400];
	size_t ol = 0, oc = 0;
	json_put(&o, &ol, &oc, "{\"alias\":", 9);
	json_quote(&o, &ol, &oc, alias, strlen(alias));
	snprintf(tail, sizeof(tail), ",\"version\":\"2.1\",\"deviceModel\":\"Kindle\",\"deviceType\":\"headless\",\"fingerprint\":\"%s\","
				     "\"port\":%d,\"protocol\":\"http\",\"download\":false%s}",
		 fpr, port, announce < 0 ? "" : announce ? ",\"announce\":true" : ",\"announce\":false");
	json_put(&o, &ol, &oc, tail, strlen(tail));
	return o;
}
static int if_ip(const char *name, struct in_addr *a) {   /* 1: NAME has an IPv4 address */
	int s = socket(AF_INET, SOCK_DGRAM, 0);
	if (s < 0) return 0;
	struct ifreq ifr;
	memset(&ifr, 0, sizeof(ifr));
	snprintf(ifr.ifr_name, sizeof(ifr.ifr_name), "%s", name);
	int ok = ioctl(s, SIOCGIFADDR, &ifr) == 0;
	close(s);
	if (ok) *a = ((struct sockaddr_in *)(void *)&ifr.ifr_addr)->sin_addr;
	return ok && a->s_addr;
}
static int our_ip(struct in_addr *a) {
	if (ifname) return if_ip(ifname, a);
#ifdef __linux__
	return if_ip("wlan0", a) || if_ip("ap0", a);   /* (the Wi-Fi we joined, else the Kindle's own network) */
#else
	return if_ip("en0", a);
#endif
}
static void udp_firewall(int open) {   /* (httpd_firewall is tcp's; no iptables, as on the Mac: nothing) */
	char c[300];
	snprintf(c, sizeof(c), "while iptables -D INPUT -p udp --dport %d -j ACCEPT 2>/dev/null; do :; done", MPORT);
	if (open) {
		size_t l = strlen(c);
		snprintf(c + l, sizeof(c) - l, "; iptables -I INPUT -p udp --dport %d -j ACCEPT 2>/dev/null", MPORT);
	}
	if (system(c) != 0) {}
}
static int udp_open(void) {
	int u = socket(AF_INET, SOCK_DGRAM, 0), one = 1;
	unsigned char ttl = 1, loop = 1;
	if (u < 0) return -1;
	setsockopt(u, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
#ifdef SO_REUSEPORT
	setsockopt(u, SOL_SOCKET, SO_REUSEPORT, &one, sizeof(one));
#endif
	struct sockaddr_in me;
	memset(&me, 0, sizeof(me));
	me.sin_family = AF_INET, me.sin_port = htons(MPORT), me.sin_addr.s_addr = htonl(INADDR_ANY);
	if (bind(u, (struct sockaddr *)&me, sizeof(me)) < 0)   /* (the Mac's own LocalSend has it: we still announce, and hear nothing) */
		say("bad udp %d: %s (announcing only: a peer's own announcement isn't heard)", MPORT, strerror(errno));
	setsockopt(u, IPPROTO_IP, IP_MULTICAST_TTL, &ttl, sizeof(ttl));
	setsockopt(u, IPPROTO_IP, IP_MULTICAST_LOOP, &loop, sizeof(loop));
	memset(&group, 0, sizeof(group));
	group.sin_family = AF_INET, group.sin_port = htons(MPORT);
	inet_pton(AF_INET, GROUP, &group.sin_addr);
	return u;
}
static int net_check(int u) {   /* the address: (re)join the group on it. 1: a new one */
	struct in_addr now;
	if (!our_ip(&now) || now.s_addr == my_ip.s_addr) return 0;
	struct ip_mreq mr;
	memset(&mr, 0, sizeof(mr));
	mr.imr_multiaddr = group.sin_addr, mr.imr_interface = my_ip;
	if (my_ip.s_addr) setsockopt(u, IPPROTO_IP, IP_DROP_MEMBERSHIP, &mr, sizeof(mr));
	my_ip = now, mr.imr_interface = my_ip;
	int joined = setsockopt(u, IPPROTO_IP, IP_ADD_MEMBERSHIP, &mr, sizeof(mr)) == 0 || errno == EADDRINUSE;
	setsockopt(u, IPPROTO_IP, IP_MULTICAST_IF, &my_ip, sizeof(my_ip));
	char a[INET_ADDRSTRLEN];
	say("ready %d %s %s %s%s", port, alias, inet_ntop(AF_INET, &my_ip, a, sizeof(a)), fpr, joined ? "" : " (couldn't join the group)");
	return 1;
}
static void udp_send(int u, int announce, const char *why) {
	char *j = info_json(announce);
	if (!j || !my_ip.s_addr) { free(j); return; }
	ssize_t r = sendto(u, j, strlen(j), 0, (struct sockaddr *)&group, sizeof(group));
	if (r < 0) say("bad udp %s: %s", why, strerror(errno));
	else say("udp-out %s", why);
	free(j);
}
static void udp_in(int u) {
	static double replied;
	char m[4096], ip[64] = "?", line[1600];
	struct sockaddr_in from;
	socklen_t fl = sizeof(from);
	ssize_t len = recvfrom(u, m, sizeof(m) - 1, 0, (struct sockaddr *)&from, &fl);
	if (len <= 0) return;
	m[len] = 0;
	inet_ntop(AF_INET, &from.sin_addr, ip, sizeof(ip));
	jtok t[96];
	int n = json_parse(m, (size_t)len, t, 96);
	if (n < 1 || t[0].type != J_OBJ) { say("udp %s (not JSON) %s", ip, oneline(m, line, 200)); return; }
	int f = json_get(m, t, 0, "fingerprint");
	if (f >= 0 && json_eq(m, t, f, fpr)) return;   /* (our own, looped back) */
	say("udp %s %s", ip, oneline(m, line, sizeof(line)));
	int a = json_get(m, t, 0, "announce");
	if (a < 0) a = json_get(m, t, 0, "announcement");   /* (protocol v1's name) */
	if (a >= 0 && m[t[a].start] != 't') return;         /* (an answer: none to it. No such field: an announcement) */
	if (mono() - replied < 1) return;                   /* (a peer's burst of them: one answer) */
	replied = mono();
	udp_send(u, 0, "reply");
}

/* ---- a request's body: a Content-Length or chunked --------------------------------------------------------------- */
typedef struct { int fd, chunked, done, bad; long long left; size_t pos, len; char buf[65536]; } Body;
static Body body;
static int hdr(const HttpReq *q, const char *name, char *out, size_t n) {   /* a header line's value; 1 if there */
	size_t nl = strlen(name);
	out[0] = 0;
	for (const char *l = strstr(q->head, "\r\n"); l; l = strstr(l + 2, "\r\n"))
		if (!strncasecmp(l + 2, name, nl) && l[2 + nl] == ':') {
			const char *v = l + 3 + nl;
			while (*v == ' ') v++;
			snprintf(out, n, "%.*s", (int)strcspn(v, "\r\n"), v);
			return 1;
		}
	return 0;
}
static void body_init(Body *b, int fd, const HttpReq *q) {
	char te[80];
	b->fd = fd, b->pos = 0, b->bad = 0;
	b->len = q->nbody < sizeof(b->buf) ? q->nbody : sizeof(b->buf);
	memcpy(b->buf, q->body, b->len);
	b->chunked = 0;
	if (hdr(q, "Transfer-Encoding", te, sizeof(te)))
		for (char *c = te; *c && !b->chunked; c++) b->chunked = !strncasecmp(c, "chunked", 7);
	b->left = b->chunked || q->length < 0 ? 0 : q->length;
	b->done = !b->chunked && b->left == 0;
	if (hdr(q, "Expect", te, sizeof(te)) && !strncasecmp(te, "100", 3) && write(fd, "HTTP/1.1 100 Continue\r\n\r\n", 25) < 0) {}
}
static int raw_fill(Body *b) {
	if (b->pos < b->len) return 1;
	ssize_t r;
	do r = read(b->fd, b->buf, sizeof(b->buf)); while (r < 0 && errno == EINTR && !httpd_done);
	if (r <= 0) return 0;
	b->pos = 0, b->len = (size_t)r;
	return 1;
}
static int raw_getc(Body *b) { return raw_fill(b) ? (unsigned char)b->buf[b->pos++] : -1; }
static ssize_t body_read(Body *b, char *out, size_t n) {   /* the next bytes; 0: its end; -1: cut off or malformed */
	if (b->bad) return -1;
	if (b->done) return 0;
	if (b->chunked && b->left == 0) {   /* a chunk's size line: hex[;extension]\r\n */
		char l[64];
		size_t k = 0;
		int c;
		while ((c = raw_getc(b)) >= 0 && c != '\n' && k < sizeof(l) - 1) l[k++] = (char)c;
		l[k] = 0;
		char *e;
		long long sz = strtoll(l, &e, 16);
		if (c != '\n' || e == l || sz < 0 || sz > (1LL << 40)) { b->bad = 1; return -1; }
		if (sz == 0) {   /* the last: trailers, to an empty line */
			for (k = 0; (c = raw_getc(b)) >= 0;) {
				if (c == '\n') { if (!k) break; k = 0; }
				else if (c != '\r') k++;
			}
			b->done = 1;
			return 0;
		}
		b->left = sz;
	}
	if (!raw_fill(b)) { b->bad = 1; return -1; }
	size_t k = b->len - b->pos;
	if (k > n) k = n;
	if ((long long)k > b->left) k = (size_t)b->left;
	memcpy(out, b->buf + b->pos, k);
	b->pos += k, b->left -= (long long)k;
	if (b->left == 0) {
		if (!b->chunked) b->done = 1;
		else if (raw_getc(b) != '\r' || raw_getc(b) != '\n') b->bad = 1;   /* (a chunk's own end) */
	}
	return (ssize_t)k;
}
static char *body_all(Body *b, size_t max, size_t *n) {   /* malloc'd, NUL-terminated; NULL: longer than MAX, cut off */
	size_t cap = 65536, len = 0;
	char *o = malloc(cap + 1);
	for (ssize_t r; o;) {
		if (len == cap) {
			if (cap >= max) { free(o); return NULL; }
			char *p = realloc(o, (cap *= 2) + 1);
			if (!p) { free(o); return NULL; }
			o = p;
		}
		if ((r = body_read(b, o + len, cap - len)) < 0) { free(o); return NULL; }
		if (r == 0) break;
		len += (size_t)r;
	}
	if (o) o[len] = 0, *n = len;
	return o;
}

/* ---- the requests ------------------------------------------------------------------------------------------------ */
static void reply_json(int fd, int code, const char *j) { httpd_reply(fd, code, "application/json", j, strlen(j)); }
static void reply_why(int fd, int code, const char *why) {
	char j[300];
	snprintf(j, sizeof(j), "{\"message\":\"%s\"}", why);
	reply_json(fd, code, j);
	say("bad %d %s", code, why);
}
static int query(const char *qs, const char *key, char *out, size_t n) {
	char b[2048];
	snprintf(b, sizeof(b), "%s", qs);
	return httpd_form(b, key, out, n);
}
static void safe_name(const char *in, char *out, size_t n) {   /* a file's name we'll make: its last part, nothing a path or FAT minds */
	const char *base = in;
	for (const char *c = in; *c; c++)
		if (*c == '/' || *c == '\\') base = c + 1;
	while (*base == '.' || *base == ' ') base++;
	size_t k = 0, max = n - 1 < 200 ? n - 1 : 200;
	for (const unsigned char *c = (const unsigned char *)base; *c && k < max; c++) {
		if ((*c & 0xC0) != 0x80 && k + 4 > max) break;   /* (never half a UTF-8 character) */
		out[k++] = *c < 32 || *c == 127 || strchr(":*?\"<>|", *c) ? '_' : (char)*c;
	}
	while (k && (out[k - 1] == '.' || out[k - 1] == ' ')) k--;
	out[k] = 0;
	if (!k) snprintf(out, n, "file");
}
static void unique_name(int i) {   /* (two files of one send with one name: "name (2).ext") */
	char base[256];
	snprintf(base, sizeof(base), "%s", ses.f[i].name);
	for (int k = 2; k < 1000; k++) {
		int clash = 0;
		for (int j = 0; j < i && !clash; j++) clash = !strcasecmp(ses.f[j].name, ses.f[i].name);
		if (!clash) return;
		char *dot = strrchr(base, '.');
		int stem = dot && dot != base ? (int)(dot - base) : (int)strlen(base);
		snprintf(ses.f[i].name, sizeof(ses.f[i].name), "%.*s (%d)%s", stem > 190 ? 190 : stem, base, k, base + stem);
	}
}
static int serve(int fd, int busy);
/* the Kindle's answer to `ask`: 1 allow, 0 deny, -1 the sender left, no answer in ASK_S, or the screen is gone.
 * Meanwhile whoever else comes is told who we are, or 409 */
static int answer(const char *sid, int fd) {
	static char in[512];
	static size_t nin;
	double until = mono() + ASK_S;
	int watch = fd;
	nin = 0;
	while (!httpd_done && mono() < until) {
		struct pollfd p[3] = {{0, POLLIN, 0}, {watch, POLLIN, 0}, {lsock, POLLIN, 0}};
		if (poll(p, 3, 1000) <= 0) continue;
		if (p[1].revents) {   /* (it closed: LocalSend's Cancel while it waits) */
			char c;
			if (recv(fd, &c, 1, MSG_PEEK | MSG_DONTWAIT) <= 0) return -1;
			watch = -1;
		}
		if (p[2].revents & POLLIN) {
			int c = accept(lsock, NULL, NULL);
			struct timeval tv = {5, 0};
			if (c >= 0) setsockopt(c, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv)), setsockopt(c, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv)), serve(c, 1), close(c);
		}
		if (p[0].revents) {
			ssize_t r = read(0, in + nin, sizeof(in) - 1 - nin);
			if (r == 0 || (r < 0 && errno != EAGAIN && errno != EINTR)) { httpd_done = 1; return -1; }   /* (the screen's end closed) */
			if (r > 0) nin += (size_t)r;
			for (char *nl; (nl = memchr(in, '\n', nin));) {
				*nl = 0;
				int yes = !strncmp(in, "allow ", 6), no = !strncmp(in, "deny ", 5);
				if ((yes || no) && !strcmp(in + (yes ? 6 : 5), sid)) return yes;
				size_t k = (size_t)(nl + 1 - in);
				memmove(in, nl + 1, nin - k), nin -= k;
			}
			if (nin == sizeof(in) - 1) nin = 0;
		}
	}
	return -1;
}
static void prepare(int fd, const char *ip, const char *qs) {
	size_t n = 0;
	char *b = body_all(&body, JSON_MAX, &n), line[2000], who[100] = "?", model[60] = "", *preview = NULL;
	const char *text = NULL;
	long long total = 0;
	int skipped = 0, offered = 0;
	if (!b) { reply_why(fd, 400, "no body, or too long"); return; }
	if (pin[0]) {   /* (LocalSend asks its user for it at a 401 and sends again) */
		char given[16] = "";
		query(qs, "pin", given, sizeof(given));
		if (pin_wrong >= PIN_WRONG_MAX) { free(b); reply_why(fd, 429, "too many wrong PINs"); return; }
		if (strcmp(given, pin)) {
			if (given[0]) say("pin-wrong %d", ++pin_wrong);
			free(b);
			reply_why(fd, 401, pin_wrong >= PIN_WRONG_MAX ? "too many wrong PINs" : "the PIN on the Kindle's screen");
			return;
		}
	}
	int max = 64 + NFILE * 24;
	jtok *t = malloc(sizeof(jtok) * (size_t)max);
	int nt = t ? json_parse(b, n, t, max) : -1, info = -1, files = -1;
	if (nt > 0 && t[0].type == J_OBJ) info = json_get(b, t, 0, "info"), files = json_get(b, t, 0, "files");
	if (files < 0 || t[files].type != J_OBJ) { reply_why(fd, 400, nt == -2 ? "too many files at once" : "not a prepare-upload"); goto out; }
	if (info >= 0) {
		snprintf(line, sizeof(line), "%.*s", t[info].end - t[info].start, b + t[info].start);
		say("info %s", oneline(line, line, sizeof(line)));
		int a = json_get(b, t, info, "alias");
		if (a >= 0) json_str(b, t, a, who, sizeof(who)), oneline(who, who, sizeof(who));
		if ((a = json_get(b, t, info, "deviceModel")) >= 0 && t[a].type == J_STR) json_str(b, t, a, model, sizeof(model)), oneline(model, model, sizeof(model));
	}
	if (ses.id[0] && ses.left > 0 && mono() - ses.seen < SESSION_QUIET) { reply_why(fd, 409, "another send is coming in"); goto out; }
	memset(&ses, 0, sizeof(ses));
	for (int k = 0, i = files + 1; k < t[files].size / 2 && ses.n < NFILE; k++, i = json_skip(t, i + 1)) {
		int v = i + 1, x;
		if (t[v].type != J_OBJ) continue;
		LsFile *f = &ses.f[ses.n];
		char raw[600] = "", type[80] = "";
		json_str(b, t, i, f->id, sizeof(f->id));
		if ((x = json_get(b, t, v, "fileName")) >= 0) json_str(b, t, x, raw, sizeof(raw));
		if ((x = json_get(b, t, v, "fileType")) >= 0) json_str(b, t, x, type, sizeof(type));
		if ((x = json_get(b, t, v, "sha256")) >= 0 && t[x].type == J_STR) json_str(b, t, x, f->sha, sizeof(f->sha));
		f->size = (x = json_get(b, t, v, "size")) >= 0 ? json_int(b, t, x) : -1;
		if ((x = json_get(b, t, v, "preview")) >= 0 && t[x].type == J_STR && !strncasecmp(type, "text", 4) && !preview)
			preview = json_strdup(b, t, x);
		safe_name(raw, f->name, sizeof(f->name));
		f->kind = localsend_kind(f->name), offered++;
		say("offer %lld %s type=%s%s%s", f->size, oneline(raw, line, 300), type, f->sha[0] ? " sha256=" : "", f->sha);
		if (f->size < 0 || f->size > FILE_MAX || !f->id[0] || strlen(f->sha) % 64 || !((kinds & LS_ANY) || (kinds & f->kind)) ||
		    (max_files && ses.n >= max_files) || (max_bytes && total + f->size > max_bytes)) {
			skipped++;   /* (not of a kind asked for, or past what was asked for: left out of the answer) */
			continue;
		}
		unique_name(ses.n);
		total += f->size, ses.n++;
	}
	if (offered == 1 && preview && (kinds & (LS_TEXT | LS_ANY))) text = preview;   /* (a text: LocalSend sends it as the one file's preview) */
	if (text) {   /* shown, not kept as a file of its name: nothing to ask */
		char p[1300], sid[33];
		memset(&ses, 0, sizeof(ses));
		if (!random_token(sid)) { reply_why(fd, 500, "no random numbers"); goto out; }
		snprintf(p, sizeof(p), "%s/%s", spool, sid), mkdir(p, 0755);
		snprintf(p, sizeof(p), "%s/%s/message.txt", spool, sid);
		FILE *f = fopen(p, "w");
		if (!f) { reply_why(fd, 500, "can't write here"); goto out; }
		fputs(text, f), fclose(f);
		say("session %s %s %s 1 %zu", sid, ip, who, strlen(text));
		say("text %s\t%s\t%s/message.txt", sid, who, sid);
		say("done %s 0", sid);
		httpd_reply(fd, 204, "application/json", "", 0);
		goto out;
	}
	if (!ses.n) {
		memset(&ses, 0, sizeof(ses));
		say("none %s\t%s\t%d", ip, who, skipped);
		reply_why(fd, 403, "nothing in it is wanted here");
		goto out;
	}
	struct statvfs vs;
	if (statvfs(spool, &vs) == 0 && (long long)vs.f_bavail * (long long)vs.f_frsize - KEEP_FREE < total) {
		memset(&ses, 0, sizeof(ses));
		reply_why(fd, 500, "the Kindle is nearly full (500 MB are kept free)");
		goto out;
	}
	if (!random_token(ses.id)) { memset(&ses, 0, sizeof(ses)); reply_why(fd, 500, "no random numbers"); goto out; }
	snprintf(ses.ip, sizeof(ses.ip), "%s", ip);
	snprintf(ses.dir, sizeof(ses.dir), "%s/%s", spool, ses.id);
	say("session %s %s %s %d %lld", ses.id, ip, who, ses.n, total);
	if (!accept_all) {   /* the Kindle's card decides; the sender waits on this connection */
		size_t k = 0;
		line[0] = 0;
		for (int i = 0; i < ses.n && i < 3; i++) k += (size_t)snprintf(line + k, sizeof(line) - k, "\t%s", ses.f[i].name);
		say("ask %s\t%s\t%s\t%s\t%d\t%lld\t%d%s", ses.id, ip, who, model, ses.n, total, skipped, line);
		int a = answer(ses.id, fd);
		body.done = 1;   /* (ours was read whole; the struct was another request's meanwhile) */
		if (a <= 0) {
			say("%s %s", a == 0 ? "denied" : "gone", ses.id);
			memset(&ses, 0, sizeof(ses));
			reply_json(fd, 403, "{\"message\":\"declined on the Kindle\"}");
			goto out;
		}
	}
	if (mkdir(ses.dir, 0755) != 0) { memset(&ses, 0, sizeof(ses)); reply_why(fd, 500, "can't write here"); goto out; }
	char *o = NULL;
	size_t ol = 0, oc = 0;
	json_put(&o, &ol, &oc, "{\"sessionId\":\"", 14), json_put(&o, &ol, &oc, ses.id, strlen(ses.id)), json_put(&o, &ol, &oc, "\",\"files\":{", 11);
	for (int i = 0; i < ses.n; i++) {
		if (!random_token(ses.f[i].token)) { free(o), o = NULL; break; }
		if (i) json_put(&o, &ol, &oc, ",", 1);
		json_quote(&o, &ol, &oc, ses.f[i].id, strlen(ses.f[i].id));
		json_put(&o, &ol, &oc, ":\"", 2), json_put(&o, &ol, &oc, ses.f[i].token, 32), json_put(&o, &ol, &oc, "\"", 1);
	}
	if (!o) { memset(&ses, 0, sizeof(ses)); reply_why(fd, 500, "no random numbers"); goto out; }
	json_put(&o, &ol, &oc, "}}", 2);
	ses.left = ses.n, ses.seen = mono();
	reply_json(fd, 200, o);
	free(o);
out:
	free(preview);
	free(t);
	free(b);
}
static void upload(int fd, const HttpReq *q, const char *ip) {
	char sid[80] = "", fid[80] = "", tok[80] = "", hex[65] = "";
	query(q->query, "sessionId", sid, sizeof(sid)), query(q->query, "fileId", fid, sizeof(fid)), query(q->query, "token", tok, sizeof(tok));
	LsFile *f = NULL;
	if (!ses.id[0] || strcmp(sid, ses.id)) { reply_why(fd, 403, "no such session"); return; }
	if (strcmp(ip, ses.ip)) { reply_why(fd, 403, "not the sender's address"); return; }
	for (int i = 0; i < ses.n && !f; i++)
		if (!strcmp(ses.f[i].id, fid)) f = &ses.f[i];
	if (!f || !tok[0] || strcmp(tok, f->token)) { reply_why(fd, 403, "not this file's token"); return; }
	if (f->got) { reply_why(fd, 403, "that file came already"); return; }
	if (!body.chunked && q->length != f->size) { reply_why(fd, 400, "not the length it said"); return; }
	char path[1500], part[1500], *show = path + strlen(spool) + 1;
	static char buf[65536];
	snprintf(path, sizeof(path), "%s/%s", ses.dir, f->name);
	snprintf(part, sizeof(part), "%s/.%s.part", ses.dir, f->name);
	FILE *o = fopen(part, "wb");
	if (!o) { reply_why(fd, 500, "can't write it"); return; }
	say("file %lld\t%s", f->size, show);
	br_sha256_context sha;
	br_sha256_init(&sha);
	long long got = 0, next = 2 << 20;
	double began = mono();
	ssize_t r;
	while ((r = body_read(&body, buf, sizeof(buf))) > 0) {
		if (got + r > f->size || fwrite(buf, 1, (size_t)r, o) != (size_t)r) { r = -1; break; }
		if (f->sha[0]) br_sha256_update(&sha, buf, (size_t)r);
		got += r, ses.seen = mono();
		if (got >= next) say("prog %lld %lld\t%s", got, f->size, show), next = got + (2 << 20);
	}
	if (fclose(o) != 0 || r < 0 || got != f->size) {
		unlink(part);
		say("bad %s came in short (%lld of %lld)", show, got, f->size);
		httpd_text(fd, 400, "it came in short");
		return;
	}
	if (f->sha[0]) {
		unsigned char h[32];
		br_sha256_out(&sha, h);
		for (int i = 0; i < 32; i++) snprintf(hex + 2 * i, 3, "%02x", h[i]);
		if (strcasecmp(hex, f->sha)) { unlink(part); reply_why(fd, 422, "its sha256 isn't the one it said"); return; }
	}
	if (f->kind && !(kinds & LS_ANY)) {   /* asked for by kind: what came is of that kind, whatever its name says */
		unsigned char head[68];
		FILE *in = fopen(part, "rb");
		size_t hn = in ? fread(head, 1, sizeof(head), in) : 0;
		if (in) fclose(in);
		if (!localsend_looks(f->kind, f->name, head, hn)) { unlink(part); reply_why(fd, 400, "that isn't what its name says"); return; }
	}
	if (rename(part, path) != 0) { unlink(part); reply_why(fd, 500, "can't keep it"); return; }
	double s = mono() - began;
	say("got %lld\t%s\t%.1f\t%.2f%s", f->size, show, s, s > 0 ? (double)f->size / 1e6 / s : 0, hex[0] ? "\tsha256 ok" : "");
	f->got = 1, ses.left--, ses.seen = mono();
	httpd_reply(fd, 200, "application/json", "", 0);
	if (ses.left == 0) say("done %s %d", ses.id, ses.n), memset(&ses, 0, sizeof(ses));
}
/* 1: a send's request (who-are-you questions don't keep us up: every announcement gets one). BUSY: a send waits for
 * the Kindle's answer: this one is told who we are, or 409 */
static int serve(int fd, int busy) {
	HttpReq q;
	int send = 1;
	char ip[64] = "?", ua[200], line[2000];
	struct sockaddr_in a;
	socklen_t al = sizeof(a);
	if (getpeername(fd, (struct sockaddr *)&a, &al) == 0 && a.sin_family == AF_INET) inet_ntop(AF_INET, &a.sin_addr, ip, sizeof(ip));
	if (httpd_read_head(fd, &q) != 0) { say("req %s (no HTTP request: TLS, or it closed)", ip); return 0; }
	body_init(&body, fd, &q);
	hdr(&q, "User-Agent", ua, sizeof(ua));
	say("req %s %s %s%s%s len=%lld%s ua=%s", ip, q.method, oneline(q.path, line, 300), q.query[0] ? "?" : "", q.query, q.length,
	    body.chunked ? " chunked" : "", ua);
	int post = !strcmp(q.method, "POST");
	const char *r = !strncmp(q.path, API, sizeof(API) - 1) ? q.path + sizeof(API) - 1 : "";
	if ((post && !strcmp(r, "register")) || (!strcmp(q.method, "GET") && !strcmp(r, "info"))) {
		size_t n = 0;
		char *b = post ? body_all(&body, 65536, &n) : NULL, *j = info_json(-1);
		if (b) say("info %s", oneline(b, line, sizeof(line)));
		if (j) reply_json(fd, 200, j);
		free(j), free(b);
		send = 0;
	} else if (busy) reply_why(fd, 409, "another send is being asked about"), send = 0;
	else if (post && !strcmp(r, "prepare-upload")) prepare(fd, ip, q.query);
	else if (post && !strcmp(r, "upload")) upload(fd, &q, ip);
	else if (post && !strcmp(r, "cancel")) {
		char sid[80] = "";
		query(q.query, "sessionId", sid, sizeof(sid));
		if (ses.id[0] && !strcmp(sid, ses.id) && !strcmp(ip, ses.ip)) say("cancel %s", ses.id), memset(&ses, 0, sizeof(ses));
		httpd_reply(fd, 200, "application/json", "", 0);
	} else httpd_text(fd, 404, "not here"), send = 0;
	if (!body.done) {   /* refused with its body still coming: our answer is lost in a reset if we close on it. A little is let by */
		struct timeval tv = {2, 0};
		setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
		shutdown(fd, SHUT_WR);
		long long n = 0;
		for (ssize_t k; n < (4 << 20) && (k = read(fd, body.buf, sizeof(body.buf))) > 0;) n += k;
	}
	return send;
}

static void loop(int s, int u) {
	double last = mono(), check = 0, next = 0;
	int announce = 0;
	lsock = s;
	if (u < 0 || !net_check(u)) say("ready %d %s - %s", port, alias, fpr);   /* (no address yet: listening all the same) */
	else announce = 2;
	while (!httpd_done) {
		double now = mono();
		if (now >= check && u >= 0) {
			if (net_check(u)) announce = 2, next = now;   /* (a new address: said twice, a second apart) */
			check = now + 30;
		}
		if (u >= 0 && my_ip.s_addr && now >= next && (announce || beacon_s)) {
			udp_send(u, announce > 0, announce ? "announce" : "beacon");   /* (a beacon: `announce:false`, a peer needn't answer it) */
			if (announce) announce--;
			next = now + (announce ? 1 : beacon_s ? beacon_s : 1e9);
		}
		if (idle_s && now - last > idle_s) { say("end idle"); return; }
		struct pollfd p[2] = {{u, POLLIN, 0}, {s, POLLIN, 0}};
		if (poll(p, 2, 1000) <= 0) continue;
		if (u >= 0 && (p[0].revents & POLLIN)) udp_in(u);
		if (p[1].revents & POLLIN) {
			int c = accept(s, NULL, NULL);
			if (c < 0) continue;
			struct timeval tv = {30, 0};
			setsockopt(c, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
			setsockopt(c, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
			if (serve(c, 0)) last = mono();
			close(c);
		}
	}
	say("end signal");
}

int localsend_serve_main(int argc, char **argv) {
	static char name[64];
	int no_drop = 0;
	t0 = mono();
	for (int i = 2; i < argc; i++) {
		const char *v = i + 1 < argc ? argv[i + 1] : NULL;
		if (!strcmp(argv[i], "--stamp")) stamp = 1;
		else if (!strcmp(argv[i], "--no-drop")) no_drop = 1;
		else if (!strcmp(argv[i], "--accept-all")) accept_all = 1;
		else if (!strcmp(argv[i], "--kinds") && v) kinds = localsend_kinds(v), i++;
		else if (!strcmp(argv[i], "--max-files") && v) max_files = atoi(v), i++;
		else if (!strcmp(argv[i], "--max-bytes") && v) max_bytes = atoll(v), i++;
		else if (!strcmp(argv[i], "--pin") && v) pin = v, i++;
		else if (!strcmp(argv[i], "--port") && v) port = atoi(v), i++;
		else if (!strcmp(argv[i], "--alias") && v) alias = v, i++;
		else if (!strcmp(argv[i], "--if") && v) ifname = v, i++;
		else if (!strcmp(argv[i], "--idle") && v) idle_s = atoi(v), i++;
		else if (!strcmp(argv[i], "--beacon") && v) beacon_s = atoi(v), i++;
		else if (argv[i][0] != '-' && !spool) spool = argv[i];
		else spool = NULL, i = argc;
	}
	if (!spool || port < 1024 || port > 65535 || strlen(spool) > 900) {
		fprintf(stderr, "usage: rossini localsend-serve SPOOL [--kinds book,audio,image,text|any] [--max-files N] [--max-bytes B] [--pin NNNN]\n"
				"       [--port 53317] [--alias NAME] [--if IF] [--idle 600] [--beacon S] [--stamp] [--no-drop] [--accept-all]\n");
		return 2;
	}
	if (!alias) {   /* CyberSlate-XXXX: the last four of /proc/usid, as its .local name */
		char id[64] = "";
		FILE *f = fopen("/proc/usid", "r");
		if (f) { if (!fgets(id, sizeof(id), f)) id[0] = 0; fclose(f); }
		size_t n = 0;
		for (char *c = id; *c; c++)
			if (isalnum((unsigned char)*c)) id[n++] = (char)toupper((unsigned char)*c);
		id[n] = 0;
		snprintf(name, sizeof(name), n >= 4 ? "CyberSlate-%s" : "CyberSlate%s", n >= 4 ? id + n - 4 : "");
		alias = name;
	}
	if (!random_token(fpr)) { say("bad no random numbers"); return 1; }
	if (!accept_all) fcntl(0, F_SETFL, fcntl(0, F_GETFL) | O_NONBLOCK);   /* (the screen's answers: read while a send waits) */
	mkdir(spool, 0755);
	char err[200];
	int s = httpd_listen(port, err, sizeof(err));   /* (tcp's hole in the firewall, the signals, the end with our parent) */
	if (s < 0) { say("bad %s", err); return 1; }
	udp_firewall(1);
	int u = udp_open();
	if (u < 0) say("bad udp: %s (only a phone's scan of the network finds us)", strerror(errno));
	if (geteuid() != 0 || no_drop) loop(s, u);
	else {   /* root keeps only the firewall; a child that is nobody hears the network and writes SPOOL */
		struct passwd *pw = getpwnam("nobody");
		if (chown(spool, pw ? pw->pw_uid : 65534, pw ? pw->pw_gid : 65534) != 0) {}   /* (FAT: no owners, anyone writes) */
		fflush(stdout);
		pid_t c = fork();
		if (c == 0) {
			char probe[1000];
			snprintf(probe, sizeof(probe), "%s/.probe", spool);
			if (priv_drop() != 0) { say("bad couldn't stop being root"); _exit(3); }
#ifdef __linux__
			prctl(PR_SET_PDEATHSIG, SIGTERM);   /* (again: a change of uid clears it) */
			if (getppid() == 1) _exit(0);
#endif
			int fd = open(probe, O_WRONLY | O_CREAT | O_TRUNC, 0644);
			if (fd < 0) { say("bad nobody can't write %s: %s (--no-drop: as root)", spool, strerror(errno)); _exit(4); }
			close(fd), unlink(probe);
			loop(s, u);
			_exit(0);
		}
		close(s);
		if (u >= 0) close(u);
		while (c > 0 && !httpd_done && !(waitpid(c, NULL, 0) == c && (c = 0) == 0)) {}
		if (c > 0) {
			kill(c, SIGTERM);
			while (waitpid(c, NULL, 0) < 0 && errno == EINTR) {}
		}
	}
	httpd_firewall(port, 0), udp_firewall(0);
	return 0;
}
