/*
 * net.c — see net.h. TLS 1.2 with BearSSL (the Kindle's OpenSSL is too old to link), verifying certificates against
 * the firmware's curl CA bundle, plus plain http:// and a ws:///wss:// WebSocket client.
 */
#include "net.h"

#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <netdb.h>
#include <netinet/in.h>
#include <poll.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include "bearssl.h"
#include "pixcache.h"

/* ---- trust anchors from a PEM bundle ------------------------------------------------ */
static br_x509_trust_anchor *tas;
static size_t ntas;

typedef struct { unsigned char *b; size_t len, cap; } Buf;
static void buf_add(void *ctx, const void *d, size_t n) {
	Buf *b = ctx;
	if (b->len + n > b->cap) {
		b->cap = (b->len + n) * 2 + 256;
		b->b = realloc(b->b, b->cap);
	}
	memcpy(b->b + b->len, d, n);
	b->len += n;
}
static void *dupmem(const void *p, size_t n) {
	void *q = malloc(n ? n : 1);
	if (q) memcpy(q, p, n);
	return q;
}

static void add_anchor(const unsigned char *der, size_t len) {
	br_x509_decoder_context dc;
	Buf dn = {0};
	br_x509_decoder_init(&dc, buf_add, &dn);
	br_x509_decoder_push(&dc, der, len);
	br_x509_pkey *pk = br_x509_decoder_get_pkey(&dc);
	if (!pk || br_x509_decoder_last_error(&dc)) { free(dn.b); return; }
	br_x509_trust_anchor ta = {0};
	ta.dn.data = dn.b, ta.dn.len = dn.len;
	ta.flags = br_x509_decoder_isCA(&dc) ? BR_X509_TA_CA : 0;
	ta.pkey.key_type = pk->key_type;
	if (pk->key_type == BR_KEYTYPE_RSA) {
		ta.pkey.key.rsa.n = dupmem(pk->key.rsa.n, pk->key.rsa.nlen), ta.pkey.key.rsa.nlen = pk->key.rsa.nlen;
		ta.pkey.key.rsa.e = dupmem(pk->key.rsa.e, pk->key.rsa.elen), ta.pkey.key.rsa.elen = pk->key.rsa.elen;
	} else if (pk->key_type == BR_KEYTYPE_EC) {
		ta.pkey.key.ec.curve = pk->key.ec.curve;
		ta.pkey.key.ec.q = dupmem(pk->key.ec.q, pk->key.ec.qlen), ta.pkey.key.ec.qlen = pk->key.ec.qlen;
	} else { free(dn.b); return; }
	tas = realloc(tas, (ntas + 1) * sizeof(*tas));
	tas[ntas++] = ta;
}

/* ---- cached parsed trust anchors -----------------------------------------------------------------------------
 * Parsing the 123-cert CA bundle takes ~0.25 s of CPU per HTTPS process on the Kindle Basic 2024, so the parsed
 * anchors are cached in root's priv_dir() (pixcache.h) keyed by bundle size, mtime and inode. Any bounds or
 * truncation mismatch falls back to parsing the PEM bundle. */
#ifdef __APPLE__
#define st_mtim st_mtimespec
#endif
static void bundle_id(const struct stat *st, uint64_t id[4]) {
	id[0] = (uint64_t)st->st_size, id[1] = (uint64_t)st->st_mtim.tv_sec, id[2] = (uint64_t)st->st_mtim.tv_nsec, id[3] = (uint64_t)st->st_ino;
}
typedef struct { const unsigned char *b, *e; } Rd;
static int rd_u32(Rd *r, uint32_t *v) {
	if (r->e - r->b < 4) return -1;
	memcpy(v, r->b, 4), r->b += 4;
	return 0;
}
static unsigned char *rd_bytes(Rd *r, size_t *n) {   /* a u32 length, then that many bytes, copied */
	uint32_t l;
	if (rd_u32(r, &l) || l > 8192 || (size_t)(r->e - r->b) < l) return NULL;
	unsigned char *p = dupmem(r->b, l);
	r->b += l, *n = l;
	return p;
}
static void free_anchors(br_x509_trust_anchor *t, size_t n) {
	for (size_t i = 0; i < n; i++) {
		free(t[i].dn.data);
		if (t[i].pkey.key_type == BR_KEYTYPE_RSA) free(t[i].pkey.key.rsa.n), free(t[i].pkey.key.rsa.e);
		else free(t[i].pkey.key.ec.q);
	}
	free(t);
}
static int ca_cache_read(const char *cp, const struct stat *bs) {
	int fd = open(cp, O_RDONLY | O_NOFOLLOW | O_CLOEXEC);
	if (fd < 0) return -1;
	struct stat st;
	static unsigned char buf[1 << 20];
	ssize_t n = fstat(fd, &st) || !S_ISREG(st.st_mode) || st.st_size > (off_t)sizeof(buf) ? -1 : read(fd, buf, sizeof(buf));
	close(fd);
	uint64_t id[4], had[4];
	bundle_id(bs, id);
	if (n < 4 + 32 + 4 || n != st.st_size || memcmp(buf, "RCA1", 4)) return -1;
	memcpy(had, buf + 4, 32);
	if (memcmp(id, had, 32)) return -1;   /* (the bundle changed since) */
	Rd r = {buf + 36, buf + n};
	uint32_t cnt;
	if (rd_u32(&r, &cnt) || cnt == 0 || cnt > 2000) return -1;
	br_x509_trust_anchor *t = calloc(cnt, sizeof(*t));
	if (!t) return -1;
	size_t i = 0;
	for (; i < cnt; i++) {
		uint32_t fl, kt, cv;
		size_t a = 0, b = 0;
		if (rd_u32(&r, &fl) || rd_u32(&r, &kt) || rd_u32(&r, &cv)) break;
		t[i].flags = fl, t[i].pkey.key_type = (unsigned char)kt;
		if (!(t[i].dn.data = rd_bytes(&r, &a))) break;
		t[i].dn.len = a;
		if (kt == BR_KEYTYPE_RSA) {
			t[i].pkey.key.rsa.n = rd_bytes(&r, &a), t[i].pkey.key.rsa.nlen = a;
			t[i].pkey.key.rsa.e = t[i].pkey.key.rsa.n ? rd_bytes(&r, &b) : NULL, t[i].pkey.key.rsa.elen = b;
			if (!t[i].pkey.key.rsa.e) break;
		} else if (kt == BR_KEYTYPE_EC) {
			t[i].pkey.key.ec.curve = (int)cv;
			if (!(t[i].pkey.key.ec.q = rd_bytes(&r, &a))) break;
			t[i].pkey.key.ec.qlen = a;
		} else break;
	}
	if (i < cnt || r.b != r.e) { free_anchors(t, cnt); return -1; }
	tas = t, ntas = cnt;
	return 0;
}
static int put_bytes(FILE *f, const void *p, size_t n) {
	uint32_t l = (uint32_t)n;
	return fwrite(&l, 4, 1, f) == 1 && (!n || fwrite(p, n, 1, f) == 1) ? 0 : -1;
}
static void ca_cache_write(const char *cp, const struct stat *bs) {
	char tmp[460];
	snprintf(tmp, sizeof(tmp), "%s.tmp%d", cp, (int)getpid());
	int fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC | O_NOFOLLOW | O_CLOEXEC, 0600);
	FILE *f = fd >= 0 ? fdopen(fd, "wb") : NULL;
	if (!f) { if (fd >= 0) close(fd); return; }
	uint64_t id[4];
	bundle_id(bs, id);
	uint32_t cnt = (uint32_t)ntas;
	int bad = fwrite("RCA1", 4, 1, f) != 1 || fwrite(id, 32, 1, f) != 1 || fwrite(&cnt, 4, 1, f) != 1;
	for (size_t i = 0; i < ntas && !bad; i++) {
		const br_x509_trust_anchor *a = &tas[i];
		uint32_t v[3] = {a->flags, a->pkey.key_type, a->pkey.key_type == BR_KEYTYPE_EC ? (uint32_t)a->pkey.key.ec.curve : 0};
		bad = fwrite(v, sizeof(v), 1, f) != 1 || put_bytes(f, a->dn.data, a->dn.len);
		if (!bad && a->pkey.key_type == BR_KEYTYPE_RSA)
			bad = put_bytes(f, a->pkey.key.rsa.n, a->pkey.key.rsa.nlen) || put_bytes(f, a->pkey.key.rsa.e, a->pkey.key.rsa.elen);
		else if (!bad) bad = put_bytes(f, a->pkey.key.ec.q, a->pkey.key.ec.qlen);
	}
	if (fclose(f) || bad || rename(tmp, cp)) unlink(tmp);
}

int net_ca_load(void) {
	if (ntas) return 0;
	const char *path = getenv("CYBERSLATE_CA_FILE");
	if (!path) path = "/etc/ssl/certs/ca-certificates.crt";
	struct stat bs;
	char cp[420] = "";
	const char *pd = priv_dir();
	if (pd && !stat(path, &bs)) {
		snprintf(cp, sizeof(cp), "%s/ca-anchors.bin", pd);
		if (!ca_cache_read(cp, &bs)) return 0;
	}
	FILE *f = fopen(path, "rb");
	if (!f) return -1;
	br_pem_decoder_context pc;
	br_pem_decoder_init(&pc);
	Buf der = {0};
	int in_cert = 0;
	unsigned char chunk[4096];
	size_t n;
	while ((n = fread(chunk, 1, sizeof(chunk), f)) > 0) {
		unsigned char *p = chunk;
		while (n > 0) {
			size_t used = br_pem_decoder_push(&pc, p, n);
			p += used, n -= used;
			switch (br_pem_decoder_event(&pc)) {
			case BR_PEM_BEGIN_OBJ:
				in_cert = !strcmp(br_pem_decoder_name(&pc), "CERTIFICATE");
				der.len = 0;
				br_pem_decoder_setdest(&pc, in_cert ? buf_add : NULL, &der);
				break;
			case BR_PEM_END_OBJ:
				if (in_cert) add_anchor(der.b, der.len);
				in_cert = 0;
				break;
			case BR_PEM_ERROR: n = 0; break;
			}
		}
	}
	fclose(f);
	free(der.b);
	if (ntas && cp[0]) ca_cache_write(cp, &bs);
	return ntas ? 0 : -1;
}

/* ---- sockets ------------------------------------------------------------------------- */
typedef struct Conn Conn;
struct Conn {
	int fd, tls, timeout_ms, timed_out;
	br_ssl_client_context sc;
	br_x509_minimal_context xc;
	br_sslio_context io;
	unsigned char iobuf[BR_SSL_BUFSIZE_BIDI];
	char *msg;            /* (a WebSocket's message being put together) */
	size_t mlen, mcap;
};

int net_public_only;   /* (net.h) 1: connect only to addresses of the public internet */
static int addr_public(const struct sockaddr *sa) {   /* not this machine, the home network, a link's own, a carrier's or a VPN's inside */
	if (sa->sa_family == AF_INET) {
		unsigned long a = ntohl(((const struct sockaddr_in *)sa)->sin_addr.s_addr);
		unsigned b0 = (unsigned)(a >> 24), b1 = (unsigned)(a >> 16 & 255);
		return !(b0 == 0 || b0 == 10 || b0 == 127 || b0 >= 224 || (b0 == 172 && b1 >= 16 && b1 <= 31) || (b0 == 192 && b1 == 168)
			 || (b0 == 169 && b1 == 254) || (b0 == 100 && b1 >= 64 && b1 <= 127) || (b0 == 192 && b1 == 0) || (b0 == 198 && (b1 == 18 || b1 == 19)));
	}
	if (sa->sa_family == AF_INET6) {
		const unsigned char *b = ((const struct sockaddr_in6 *)sa)->sin6_addr.s6_addr;
		static const unsigned char zero[15];
		if (!memcmp(b, zero, 15) && b[15] <= 1) return 0;                       /* :: and ::1 */
		if ((b[0] & 0xfe) == 0xfc || (b[0] == 0xfe && (b[1] & 0xc0) == 0x80) || b[0] == 0xff) return 0;   /* fc00::/7, fe80::/10, multicast */
		if (!memcmp(b, zero, 10) && b[10] == 0xff && b[11] == 0xff) {             /* ::ffff:a.b.c.d: as the IPv4 address it is */
			struct sockaddr_in v4 = {0};
			v4.sin_family = AF_INET;
			memcpy(&v4.sin_addr, b + 12, 4);
			return addr_public((const struct sockaddr *)&v4);
		}
		return 1;
	}
	return 0;
}
static int tcp_connect(const char *host, const char *port, int timeout_ms, char *err, size_t errn) {
	struct addrinfo hints = {0}, *res, *a;
	hints.ai_socktype = SOCK_STREAM;
	int r = getaddrinfo(host, port, &hints, &res);
	if (r) { snprintf(err, errn, "DNS: %s", gai_strerror(r)); return -1; }
	int fd = -1, kept_out = 0;
	for (a = res; a; a = a->ai_next) {
		if (net_public_only && !addr_public(a->ai_addr)) { kept_out = 1; continue; }   /* (the address connected to is the one checked) */
		fd = socket(a->ai_family, a->ai_socktype, a->ai_protocol);
		if (fd < 0) continue;
		fcntl(fd, F_SETFL, O_NONBLOCK);
		if (connect(fd, a->ai_addr, a->ai_addrlen) == 0) break;
		if (errno == EINPROGRESS) {
			struct pollfd p = {fd, POLLOUT, 0};
			int e = 0;
			socklen_t el = sizeof(e);
			if (poll(&p, 1, timeout_ms) == 1 && getsockopt(fd, SOL_SOCKET, SO_ERROR, &e, &el) == 0 && e == 0)
				break;
		}
		close(fd);
		fd = -1;
	}
	freeaddrinfo(res);
	if (fd < 0) { snprintf(err, errn, kept_out ? "Not a public address (this machine or a private network): not fetched" : "can't connect"); return -1; }
	fcntl(fd, F_SETFL, 0);
	return fd;
}

volatile sig_atomic_t net_abort;   /* (net.h) set by a signal handler: the next interrupted read or write fails */
static int sock_read(void *ctx, unsigned char *buf, size_t len) {
	Conn *w = ctx;
	struct pollfd p = {w->fd, POLLIN, 0};
	for (;;) {
		int r = poll(&p, 1, w->timeout_ms);
		if (r == 0) { w->timed_out = 1; return -1; }
		if (r < 0 && errno == EINTR && !net_abort) continue;
		if (r < 0) return -1;
		ssize_t n = read(w->fd, buf, len);
		if (n < 0 && errno == EINTR && !net_abort) continue;
		return n > 0 ? (int)n : -1;
	}
}
static int sock_write(void *ctx, const unsigned char *buf, size_t len) {
	Conn *w = ctx;
	for (;;) {
		ssize_t n = write(w->fd, buf, len);
		if (n < 0 && errno == EINTR && !net_abort) continue;
		return n > 0 ? (int)n : -1;
	}
}

/* the stream under HTTP: TLS or the bare socket */
static int rd(Conn *w, void *buf, size_t len) {   /* exactly len bytes, 0 = ok */
	unsigned char *p = buf;
	while (len) {
		int n = w->tls ? br_sslio_read(&w->io, p, len) : sock_read(w, p, len);
		if (n <= 0) return -1;
		p += n, len -= n;
	}
	return 0;
}
static int wr(Conn *w, const void *buf, size_t len) {
	if (w->tls) return br_sslio_write_all(&w->io, buf, len) < 0 || br_sslio_flush(&w->io) < 0 ? -1 : 0;
	const unsigned char *p = buf;
	while (len) {
		int n = sock_write(w, p, len);
		if (n <= 0) return -1;
		p += n, len -= n;
	}
	return 0;
}

/* ---- a connection: TCP, then TLS if asked ---------------------------------------------- */
static int split_url(const char *url, const char *def_port, char *host, size_t hn, char *port, size_t pn,
		     char *path, size_t pathn);
int net_url_host(const char *url, char *host, size_t n) {   /* (net.h) the host URL's connection would go to; -1: none */
	char port[8];
	const char *s = strstr(url, "://");
	host[0] = 0;
	return split_url(s ? s + 3 : url, "0", host, n, port, sizeof(port), NULL, 0);
}
/* URL without its scheme → host, port (DEF_PORT if none), path (optional; -2 if path doesn't fit) */
static int split_url(const char *url, const char *def_port, char *host, size_t hn, char *port, size_t pn,
		     char *path, size_t pathn) {
	size_t hl = strcspn(url, ":/?");
	if (!hl || hl >= hn) return -1;
	memcpy(host, url, hl);
	host[hl] = 0;
	const char *p = url + hl;
	snprintf(port, pn, "%s", def_port);
	if (*p == ':') {
		size_t pl = strcspn(++p, "/?");
		if (!pl || pl >= pn) return -1;
		snprintf(port, pn, "%.*s", (int)pl, p);
		p += pl;
	}
	if (path && pathn) {
		int w = snprintf(path, pathn, "%s%s", *p == '/' ? "" : "/", p);
		if (w < 0 || (size_t)w >= pathn) return -2;
	}
	return 0;
}
static Conn *conn_open(const char *host, const char *port, int tls, int timeout_ms, char *err, size_t errn) {
	if (tls && net_ca_load() < 0) { snprintf(err, errn, "no CA certificates"); return NULL; }
	int fd = tcp_connect(host, port, timeout_ms, err, errn);
	if (fd < 0) return NULL;
	Conn *w = calloc(1, sizeof(*w));
	w->fd = fd, w->tls = tls, w->timeout_ms = timeout_ms;
	if (tls) {
		br_ssl_client_init_full(&w->sc, &w->xc, tas, ntas);
		br_ssl_engine_set_buffer(&w->sc.eng, w->iobuf, sizeof(w->iobuf), 1);
		br_ssl_client_reset(&w->sc, host, 0);
		br_sslio_init(&w->io, &w->sc.eng, sock_read, w, sock_write, w);
	}
	return w;
}
static void conn_error(Conn *w, char *err, size_t errn) {
	if (w->tls && br_ssl_engine_last_error(&w->sc.eng))
		snprintf(err, errn, "TLS error %d", br_ssl_engine_last_error(&w->sc.eng));
	else snprintf(err, errn, w->timed_out ? "timed out" : "connection closed");
}
static int read_headers(Conn *w, char *resp, size_t n) {   /* up to the blank line, NUL-terminated; 0 = ok */
	size_t got = 0;
	while (got < n - 1) {   /* a byte at a time (they're short) */
		if (rd(w, resp + got, 1) < 0) return -1;
		got++;
		if (got >= 4 && !memcmp(resp + got - 4, "\r\n\r\n", 4)) break;
	}
	resp[got] = 0;
	return 0;
}

/* ---- HTTP POST with a streamed response ---------------------------------------------------- */
static void rnd(void *buf, size_t n) {
	int fd = open("/dev/urandom", O_RDONLY);
	if (fd < 0 || read(fd, buf, n) != (ssize_t)n) {
		unsigned char *p = buf;
		for (size_t i = 0; i < n; i++) p[i] = rand();
	}
	if (fd >= 0) close(fd);
}


/* ---- WebSocket ------------------------------------------------------------------------- */
Conn *ws_open(const char *url, int timeout_ms, char *err, size_t errn) {
	int tls;
	if (!strncmp(url, "wss://", 6)) tls = 1, url += 6;
	else if (!strncmp(url, "ws://", 5)) tls = 0, url += 5;
	else { snprintf(err, errn, "not a ws URL"); return NULL; }
	char host[256], port[8], path[512];
	int sp = split_url(url, tls ? "443" : "80", host, sizeof(host), port, sizeof(port), path, sizeof(path));
	if (sp) {
		snprintf(err, errn, sp == -2 ? "URL too long" : "bad host");
		return NULL;
	}
	Conn *w = conn_open(host, port, tls, timeout_ms, err, errn);
	if (!w) return NULL;
	unsigned char key[16];
	rnd(key, sizeof(key));
	char k64[32];
	static const char b64[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
	int o = 0;
	for (int i = 0; i < 16; i += 3) {
		unsigned v = key[i] << 16 | (i + 1 < 16 ? key[i + 1] << 8 : 0) | (i + 2 < 16 ? key[i + 2] : 0);
		k64[o++] = b64[v >> 18 & 63], k64[o++] = b64[v >> 12 & 63];
		k64[o++] = i + 1 < 16 ? b64[v >> 6 & 63] : '=';
		k64[o++] = i + 2 < 16 ? b64[v & 63] : '=';
	}
	k64[o] = 0;
	char req[1024];
	int rl = snprintf(req, sizeof(req),
			  "GET %s HTTP/1.1\r\nHost: %s\r\nUser-Agent: CyberSlate (Kindle)\r\nUpgrade: websocket\r\n"
			  "Connection: Upgrade\r\nSec-WebSocket-Key: %s\r\nSec-WebSocket-Version: 13\r\n\r\n",
			  path, host, k64);
	char resp[2048];
	if (wr(w, req, rl) < 0 || read_headers(w, resp, sizeof(resp)) < 0) goto fail;
	if (strncmp(resp, "HTTP/1.1 101", 12) != 0) {
		resp[strcspn(resp, "\r\n")] = 0;
		snprintf(err, errn, "%.60s", resp);
		ws_close(w);
		return NULL;
	}
	return w;
fail:
	conn_error(w, err, errn);
	ws_close(w);
	return NULL;
}

static int send_frame(Conn *w, int op, const char *s, size_t n) {
	unsigned char h[14];
	size_t hl = 2;
	h[0] = 0x80 | op;
	if (n < 126) h[1] = 0x80 | n;
	else if (n < 65536) h[1] = 0x80 | 126, h[2] = n >> 8, h[3] = n, hl = 4;
	else {
		h[1] = 0x80 | 127;
		for (int i = 0; i < 8; i++) h[2 + i] = (unsigned long long)n >> (56 - 8 * i);
		hl = 10;
	}
	unsigned char *m = h + hl;
	rnd(m, 4);
	hl += 4;
	unsigned char *buf = malloc(hl + n);
	if (!buf) return -1;
	memcpy(buf, h, hl);
	for (size_t i = 0; i < n; i++) buf[hl + i] = s[i] ^ m[i & 3];
	int r = wr(w, buf, hl + n);
	free(buf);
	return r;
}

int ws_send_text(Conn *w, const char *s, size_t n) { return send_frame(w, 1, s, n); }

#define MAX_MSG (8 << 20)
static int ws_recv_(Conn *w, char **msg, size_t *len, int timeout_ms, int once);
int ws_recv(Conn *w, char **msg, size_t *len, int timeout_ms) { return ws_recv_(w, msg, len, timeout_ms, 0); }
int ws_recv_once(Conn *w, char **msg, size_t *len, int timeout_ms) { return ws_recv_(w, msg, len, timeout_ms, 1); }
int ws_ready(Conn *w, int timeout_ms) {   /* (net.h) */
	if (w->tls && (br_ssl_engine_current_state(&w->sc.eng) & BR_SSL_RECVAPP)) return 1;   /* (decrypted, waiting) */
	struct pollfd p = {w->fd, POLLIN, 0};
	int r = poll(&p, 1, timeout_ms);
	return r > 0 ? 1 : r == 0 || errno == EINTR ? 0 : -1;
}
int ws_fd(const Conn *w) { return w->fd; }
static int ws_recv_(Conn *w, char **msg, size_t *len, int timeout_ms, int once) {
	w->timeout_ms = timeout_ms;
	w->mlen = 0;
	int msg_op = -1;
	for (;;) {
		unsigned char h[2];
		if (rd(w, h, 2) < 0) return w->timed_out ? 1 : -1;
		int fin = h[0] & 0x80, op = h[0] & 0x0F, masked = h[1] & 0x80;
		unsigned long long n = h[1] & 0x7F;
		unsigned char e[8];
		if (n == 126) {
			if (rd(w, e, 2) < 0) return -1;
			n = e[0] << 8 | e[1];
		} else if (n == 127) {
			if (rd(w, e, 8) < 0) return -1;
			n = 0;
			for (int i = 0; i < 8; i++) n = n << 8 | e[i];
		}
		unsigned char mk[4] = {0};
		if (masked && rd(w, mk, 4) < 0) return -1;
		if (n > MAX_MSG || w->mlen + n > MAX_MSG) return -1;
		if (op >= 8) {   /* control frames: ≤ 125 bytes, may come between fragments */
			unsigned char c[126];
			if (rd(w, c, n) < 0) return -1;
			if (op == 8) return -1;
			if (op == 9) send_frame(w, 10, (char *)c, n);
			if (once && !w->mlen) return 2;   /* (a ping answered: nothing for the caller) */
			continue;
		}
		if (w->mlen + n + 1 > w->mcap) {
			w->mcap = (w->mlen + n + 1) * 2;
			w->msg = realloc(w->msg, w->mcap);
			if (!w->msg) return -1;
		}
		if (rd(w, w->msg + w->mlen, n) < 0) return w->timed_out ? 1 : -1;
		if (masked)
			for (unsigned long long i = 0; i < n; i++) w->msg[w->mlen + i] ^= mk[i & 3];
		w->mlen += n;
		if (op) msg_op = op;
		if (!fin) continue;
		w->msg[w->mlen] = 0;
		if (msg_op != 1) { w->mlen = 0, msg_op = -1; continue; }   /* binary: not for us */
		*msg = w->msg, *len = w->mlen;
		return 0;
	}
}

void ws_close(Conn *w) {
	if (!w) return;
	if (!w->timed_out) {
		w->timeout_ms = 300;
		send_frame(w, 8, "", 0);
		if (w->tls) br_sslio_close(&w->io);
	}
	close(w->fd);
	free(w->msg);
	free(w);
}


struct Http {
	Conn *c;
	int chunked, done;
	long left;   /* bytes left: of this chunk (chunked), of the body (Content-Length), -1 = until close */
	char resp[4096];   /* the response's status line and headers (http_header) */
};

static int hdr_value(const char *resp, const char *name, char *out, size_t n) {   /* case-insensitive */
	size_t nl = strlen(name);
	for (const char *l = strstr(resp, "\r\n"); l && l[2]; l = strstr(l + 2, "\r\n")) {
		const char *h = l + 2;
		if (!strncasecmp(h, name, nl) && h[nl] == ':') {
			h += nl + 1;
			while (*h == ' ') h++;
			size_t vl = strcspn(h, "\r\n");
			snprintf(out, n, "%.*s", (int)vl, h);
			return 1;
		}
	}
	return 0;
}

Http *http_open(const char *method, const char *url, const char *headers, const char *body, size_t n, int timeout_ms,
		int *status, char *err, size_t errn) {
	int tls;
	if (!strncmp(url, "https://", 8)) tls = 1, url += 8;
	else if (!strncmp(url, "http://", 7)) tls = 0, url += 7;
	else { snprintf(err, errn, "not an http(s) URL"); return NULL; }
	char host[256], port[8], path[2048];
	int sp = split_url(url, tls ? "443" : "80", host, sizeof(host), port, sizeof(port), path, sizeof(path));
	if (sp) {
		snprintf(err, errn, sp == -2 ? "URL too long" : "bad host");
		return NULL;
	}
	Conn *c = conn_open(host, port, tls, timeout_ms, err, errn);
	if (!c) return NULL;
	static char req[12288];
	char resp[4096], v[64];
	const char *h = headers ? headers : "";
	/* (a body's type: JSON unless HEADERS say otherwise) */
	int typed = 0;
	for (const char *l = h; *l && !typed; l = strchr(l, '\n') ? strchr(l, '\n') + 1 : "") typed = !strncasecmp(l, "Content-Type:", 13);
	int rl = body ? snprintf(req, sizeof(req),
				 "%s %s HTTP/1.1\r\nHost: %s\r\nUser-Agent: CyberSlate (Kindle)\r\n%s"
				 "Content-Length: %zu\r\nConnection: close\r\n%s\r\n",
				 method, path, host, typed ? "" : "Content-Type: application/json\r\n", n, h)
		      : snprintf(req, sizeof(req), "%s %s HTTP/1.1\r\nHost: %s\r\nUser-Agent: CyberSlate (Kindle)\r\nConnection: close\r\n%s\r\n",
				 method, path, host, h);
	if (rl >= (int)sizeof(req)) { snprintf(err, errn, "headers too long"); close(c->fd), free(c); return NULL; }
	if (wr(c, req, rl) < 0 || (body && n && wr(c, body, n) < 0) || read_headers(c, resp, sizeof(resp)) < 0) {
		conn_error(c, err, errn);
		close(c->fd), free(c);
		return NULL;
	}
	if (strncmp(resp, "HTTP/1.", 7) != 0) { snprintf(err, errn, "not HTTP"); close(c->fd), free(c); return NULL; }
	*status = atoi(resp + 9);
	Http *ht = calloc(1, sizeof(*ht));
	if (!ht) { snprintf(err, errn, "out of memory"); close(c->fd), free(c); return NULL; }
	ht->c = c, ht->left = -1;
	snprintf(ht->resp, sizeof(ht->resp), "%s", resp);
	if (!strcmp(method, "HEAD") || *status == 204 || *status == 304) ht->left = 0;   /* (no body follows) */
	else if (hdr_value(resp, "Transfer-Encoding", v, sizeof(v)) && strstr(v, "chunked")) ht->chunked = 1, ht->left = 0;
	else if (hdr_value(resp, "Content-Length", v, sizeof(v))) ht->left = atol(v);
	return ht;
}
int http_header(const Http *h, const char *name, char *out, size_t n) { return hdr_value(h->resp, name, out, n); }

Http *http_post(const char *url, const char *headers, const char *body, size_t n, int timeout_ms, int *status,
		char *err, size_t errn) {
	return http_open("POST", url, headers, body ? body : "", n, timeout_ms, status, err, errn);
}
Http *http_get(const char *url, const char *headers, int timeout_ms, int *status, char *err, size_t errn) {
	return http_open("GET", url, headers, NULL, 0, timeout_ms, status, err, errn);
}

static int raw_read(Conn *c, void *buf, size_t n) {   /* some bytes: > 0, or -1 at the end / on error */
	return c->tls ? br_sslio_read(&c->io, buf, n) : sock_read(c, buf, n);
}

int http_read(Http *h, char *buf, size_t n) {
	if (h->done) return 0;
	if (h->chunked && h->left == 0) {   /* the next chunk's size line (after the previous chunk's CRLF) */
		char line[32];
		size_t k = 0;
		for (;;) {
			char ch;
			if (rd(h->c, &ch, 1) < 0) return -1;
			if (ch == '\n') {
				line[k] = 0;
				if (k == 0 || (k == 1 && line[0] == '\r')) { k = 0; continue; }   /* the CRLF ending a chunk */
				break;
			}
			if (k < sizeof(line) - 1) line[k++] = ch;
		}
		h->left = strtol(line, NULL, 16);
		if (h->left <= 0) { h->done = 1; return 0; }
	}
	if (h->left == 0) { h->done = 1; return 0; }
	if (h->left > 0 && (long)n > h->left) n = h->left;
	int r = raw_read(h->c, buf, n);
	if (r <= 0) {
		h->done = 1;
		return h->left < 0 && !h->c->timed_out ? 0 : -1;   /* until close: the end */
	}
	if (h->left > 0) h->left -= r;
	if (!h->chunked && h->left == 0) h->done = 1;
	return r;
}

int http_timed_out(const Http *h) { return h->c->timed_out; }

void http_close(Http *h) {   /* (no TLS close_notify: br_sslio_close spins once the server has hung up) */
	if (!h) return;
	close(h->c->fd);
	free(h->c);
	free(h);
}
