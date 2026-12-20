/*
 * stt_ws.c — shared ABVStudio WebSocket streaming STT client (libcurl dlopen, zero stdio data symbols).
 */
#define _GNU_SOURCE
#include "stt_ws.h"

#include <dlfcn.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

#include "json.h"
#include "secret_env.h"

typedef long long ws_off;
struct ws_frame { int age, flags; ws_off offset, bytesleft; size_t len; };

#define CURLE_AGAIN 81
#define STT_WS_RBUF_MAX (2u * 1024u * 1024u)

static int ws_progress(void *ud, int64_t dt, int64_t dn, int64_t ut, int64_t un)
{
	(void)dt, (void)dn, (void)ut, (void)un;
	const volatile sig_atomic_t *ab = ud;
	return ab && *ab ? 1 : 0;
}

static int (*w_global)(long);
static void *(*w_easy)(void);
static int (*w_setopt)(void *, int, ...);
static int (*w_perform)(void *);
static void (*w_cleanup)(void *);
static int (*w_getinfo)(void *, int, ...);
static void *(*w_slist)(void *, const char *);
static void (*w_slist_free)(void *);
static int (*w_ws_send)(void *, const void *, size_t, size_t *, ws_off, unsigned);
static int (*w_ws_recv)(void *, void *, size_t, size_t *, const struct ws_frame **);
static int ws_curl_ready = -1;

static double ws_now(void)
{
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return ts.tv_sec + ts.tv_nsec * 1e-9;
}

int stt_ws_config(char *ws_url, size_t un, char *api_key, size_t kn)
{
	char stt_url[300] = "";
	if (ws_url && un)
		ws_url[0] = 0;
	if (api_key && kn)
		api_key[0] = 0;
	if (!api_key || !kn || !ws_url || !un)
		return -1;
	secret_abv_key(api_key, kn);
	if (!api_key[0])
		return -1;
	if (!secret_env_get("voice.env", "TRANSCRIBE_URL", stt_url, sizeof stt_url))
		snprintf(stt_url, sizeof stt_url, "https://api.abvstudio.net/v1/audio/transcriptions");
	if (!secret_env_get("voice.env", "TRANSCRIBE_WS_URL", ws_url, un)) {
		if (!strncmp(stt_url, "https://", 8))
			snprintf(ws_url, un, "wss://%s/stream", stt_url + 8);
		else if (!strncmp(stt_url, "http://", 7))
			snprintf(ws_url, un, "ws://%s/stream", stt_url + 7);
		else
			snprintf(ws_url, un, "wss://api.abvstudio.net/v1/audio/transcriptions/stream");
	}
	return 0;
}

int stt_ws_load(void)
{
	if (ws_curl_ready >= 0)
		return ws_curl_ready ? 0 : -1;
	void *h = dlopen("libcurl.so.4", RTLD_LAZY);
	if (!h) {
		char lp[512];
		const char *cd = getenv("CYBERSLATE_DIR");
		if (cd && *cd) { snprintf(lp, sizeof(lp), "%s/lib/libcurl.so.4", cd); h = dlopen(lp, RTLD_LAZY); }
		if (!h) h = dlopen("/opt/cyberslate/lib/libcurl.so.4", RTLD_LAZY);
	}
	if (!h) {
		ws_curl_ready = 0;
		return -1;
	}
#define WSYM(v, n) do { *(void **)&v = dlsym(h, n); if (!v) { ws_curl_ready = 0; return -1; } } while (0)
	WSYM(w_global, "curl_global_init");
	WSYM(w_easy, "curl_easy_init");
	WSYM(w_setopt, "curl_easy_setopt");
	WSYM(w_perform, "curl_easy_perform");
	WSYM(w_cleanup, "curl_easy_cleanup");
	WSYM(w_getinfo, "curl_easy_getinfo");
	WSYM(w_slist, "curl_slist_append");
	WSYM(w_slist_free, "curl_slist_free_all");
	WSYM(w_ws_send, "curl_ws_send");
	WSYM(w_ws_recv, "curl_ws_recv");
#undef WSYM
	w_global(3);
	ws_curl_ready = 1;
	return 0;
}

void stt_ws_close(SttWs *w)
{
	if (w->curl) {
		w_cleanup(w->curl);
		w->curl = NULL;
	}
	if (w->hdrs) {
		w_slist_free(w->hdrs);
		w->hdrs = NULL;
	}
	free(w->rbuf);
	w->rbuf = NULL;
	w->fd = -1;
	w->seq = 0;
	w->sent = 0;
	w->out_since = 0;
	w->rlen = 0;
	w->rcap = 0;
	w->rready = 0;
	w->in_text = 0;
}

int stt_ws_open_ex(SttWs *w, const char *ws_url, const char *api_key, const char *user_agent,
		   const volatile sig_atomic_t *abort_flag)
{
	if (w->curl)
		return 0;
	if (!ws_url || !ws_url[0] || !api_key || !api_key[0] || stt_ws_load() != 0)
		return -1;
	if (abort_flag && *abort_flag)
		return -1;
	/* (a refused key is not asked again for 90 s: the server in front of the Studio bans an address that collects 401s) */
	if (w->fail_at > 0 && ws_now() - w->fail_at < (w->http == 401 || w->http == 403 ? 90.0 : 2.0))
		return -1;
	void *c = w_easy();
	if (!c)
		return -1;
	char auth[400];
	snprintf(auth, sizeof auth, "Authorization: Bearer %s", api_key);
	void *hl = w_slist(NULL, auth);
	long code = 0;
	w_setopt(c, 10002, ws_url);                                     /* CURLOPT_URL */
	w_setopt(c, 10023, hl);                                         /* CURLOPT_HTTPHEADER */
	w_setopt(c, 10018, user_agent ? user_agent : "cyberslate");     /* CURLOPT_USERAGENT */
	w_setopt(c, 99, 1L);                                            /* CURLOPT_NOSIGNAL */
	w_setopt(c, 78, 5L);                                            /* CURLOPT_CONNECTTIMEOUT */
	w_setopt(c, 13, 10L);                                           /* CURLOPT_TIMEOUT (caps HTTP Upgrade handshake only) */
	w_setopt(c, 141, 2L);                                           /* CURLOPT_CONNECT_ONLY = 2 (WebSocket) */
	if (abort_flag) {
		w_setopt(c, 20219, ws_progress);                        /* CURLOPT_XFERINFOFUNCTION */
		w_setopt(c, 10057, (void *)abort_flag);                 /* CURLOPT_XFERINFODATA */
		w_setopt(c, 43, 0L);                                    /* CURLOPT_NOPROGRESS */
	}
	int r = w_perform(c);
	w_getinfo(c, 0x200002, &code);                                  /* CURLINFO_RESPONSE_CODE */
	if (r || (code && code != 101)) {
		if (!(abort_flag && *abort_flag))
			dprintf(2, "stt_ws: open failed (curl=%d http=%ld)\n", r, code);
		w_cleanup(c);
		w_slist_free(hl);
		w->fail_at = ws_now();
		w->http = code != 101 ? code : 0;
		return -1;
	}
	w->http = 0;
	w->out_since = 0;
	w->curl = c;
	w->hdrs = hl;
	w->fd = -1;
	w_getinfo(c, 0x50002c, &w->fd);                                 /* CURLINFO_ACTIVESOCKET */
	w->ping_at = ws_now();
	w->fail_at = 0;
	w->rlen = 0;
	w->rready = 0;
	w->in_text = 0;
	return 0;
}

int stt_ws_open(SttWs *w, const char *ws_url, const char *api_key, const char *user_agent)
{
	return stt_ws_open_ex(w, ws_url, api_key, user_agent, NULL);
}

static int ws_outq(const SttWs *w)   /* bytes sent and not acknowledged, or not sent yet (-1: the kernel can't say) */
{
#ifdef TIOCOUTQ
	int q = 0;
	if (w->fd >= 0 && ioctl(w->fd, TIOCOUTQ, &q) == 0)
		return q;
#endif
	(void)w;
	return -1;
}

int stt_ws_stalled(SttWs *w, double secs)
{
	if (!w->curl)
		return 0;
	int q = ws_outq(w);
	double now = ws_now();
	if (q <= 0) {
		w->out_since = 0;
		return 0;
	}
	if (w->out_since <= 0)
		w->out_since = now;
	if (now - w->out_since < secs)
		return 0;
#ifdef __linux__
	struct tcp_info ti;
	socklen_t tl = sizeof ti;
	memset(&ti, 0, sizeof ti);
	if (getsockopt(w->fd, IPPROTO_TCP, TCP_INFO, &ti, &tl) == 0 && tl >= offsetof(struct tcp_info, tcpi_last_ack_recv) + sizeof ti.tcpi_last_ack_recv)
		return ti.tcpi_last_ack_recv >= (unsigned)(secs * 1000.0);
#endif
	return 0;
}

int stt_ws_send(SttWs *w, const void *buf, size_t n, unsigned flags, const volatile sig_atomic_t *abort_flag)
{
	if (!w->curl)
		return -1;
	const char *p = buf;
	double until = ws_now() + 5.0;
	if (ws_outq(w) == 0)   /* (all that went before is acknowledged: what waits from here on began waiting now) */
		w->out_since = 0;
	if (n && w->out_since <= 0)
		w->out_since = ws_now();
	while (n) {
		size_t sent = 0;
		int r = w_ws_send(w->curl, p, n, &sent, 0, flags);
		p += sent;
		n -= sent;
		if (r == CURLE_AGAIN || (!r && n)) {
			if (ws_now() > until || (abort_flag && *abort_flag) || stt_ws_stalled(w, STT_WS_STALL_S))
				return -1;
			if (w->fd >= 0) {
				struct pollfd f = {w->fd, POLLOUT, 0};
				poll(&f, 1, 20);
			} else {
				usleep(10000);
			}
		} else if (r) {
			return -1;
		}
	}
	return 0;
}

int stt_ws_recv_dyn(SttWs *w, int timeout_ms, const volatile sig_atomic_t *abort_flag)
{
	if (!w->curl)
		return -1;
	if (w->rready) {
		w->rlen = 0;
		w->rready = 0;
	}
	double deadline = ws_now() + (double)timeout_ms / 1000.0;
	for (;;) {
		size_t got = 0;
		const struct ws_frame *meta = NULL;
		char tmp[4096];
		int r = w_ws_recv(w->curl, tmp, sizeof tmp, &got, &meta);
		if (r == CURLE_AGAIN) {
			double rem = deadline - ws_now();
			if (rem <= 0 || (abort_flag && *abort_flag))
				return 0;
			int ms = (int)(rem * 1000.0);
			if (ms < 5)
				ms = 5;
			if (ms > 100)
				ms = 100;
			if (w->fd >= 0) {
				struct pollfd f = {w->fd, POLLIN, 0};
				if (poll(&f, 1, ms) <= 0)
					continue;
			} else {
				usleep((useconds_t)ms * 1000);
			}
			continue;
		}
		if (r != 0)
			return -1;
		if (meta && (meta->flags & STT_WS_CLOSE))
			return -1;
		if (meta && (meta->flags & (STT_WS_PING | STT_WS_PONG | STT_WS_BINARY)))
			continue;
		if (meta && (meta->flags & STT_WS_TEXT))
			w->in_text = 1;
		if (meta && w->in_text) {
			if (got && w->rlen + got + 1 <= STT_WS_RBUF_MAX) {
				if (w->rlen + got + 1 > w->rcap) {
					size_t nc = w->rcap ? w->rcap * 2 : 8192;
					while (nc < w->rlen + got + 1)
						nc *= 2;
					if (nc > STT_WS_RBUF_MAX)
						nc = STT_WS_RBUF_MAX;
					char *nb = realloc(w->rbuf, nc);
					if (nb)
						w->rbuf = nb, w->rcap = nc;
				}
				if (w->rbuf && w->rlen + got + 1 <= w->rcap) {
					memcpy(w->rbuf + w->rlen, tmp, got);
					w->rlen += got;
					w->rbuf[w->rlen] = 0;
				}
			}
			if (meta->bytesleft == 0 && !(meta->flags & STT_WS_CONT)) {
				if (!w->rbuf) {
					w->rbuf = malloc(1);
					if (!w->rbuf)
						return -1;
					w->rbuf[0] = 0;
					w->rcap = 1;
				}
				w->in_text = 0;
				w->rready = 1;
				return 1;
			}
		}
	}
}

int stt_ws_recv(SttWs *w, int timeout_ms, char *out, size_t on, const volatile sig_atomic_t *abort_flag)
{
	int rr = stt_ws_recv_dyn(w, timeout_ms, abort_flag);
	if (rr != 1)
		return rr;
	if (out && on) {
		size_t cp = w->rlen < on - 1 ? w->rlen : on - 1;
		if (cp && w->rbuf)
			memcpy(out, w->rbuf, cp);
		out[cp] = 0;
	}
	return 1;
}

char *stt_ws_parse_ex(const char *msg, char *typ, size_t tn, unsigned *seq_out, int *has_sentences_out)
{
	jtok st[128];
	jtok *t = st, *heap = NULL;
	int cap = 128, nt;
	size_t mlen = msg ? strlen(msg) : 0;

	if (typ && tn)
		typ[0] = 0;
	if (seq_out)
		*seq_out = 0;
	if (has_sentences_out)
		*has_sentences_out = 0;
	if (!mlen)
		return NULL;

	nt = json_parse(msg, mlen, t, cap);
	while (nt == -2 && cap < 262144) {
		cap = cap < 1024 ? 1024 : cap * 2;
		jtok *nb = realloc(heap, (size_t)cap * sizeof(jtok));
		if (!nb)
			break;
		heap = t = nb;
		nt = json_parse(msg, mlen, t, cap);
	}
	if (nt < 1 || t[0].type != J_OBJ) {
		free(heap);
		return NULL;
	}
	int k = json_get(msg, t, 0, "type");
	if (typ && tn && k >= 0 && t[k].type == J_STR)
		json_str(msg, t, k, typ, tn);
	k = json_get(msg, t, 0, "seq");
	if (seq_out && k >= 0 && t[k].type == J_PRIM)
		*seq_out = (unsigned)json_int(msg, t, k);
	k = json_get(msg, t, 0, "sentences");
	if (has_sentences_out && k >= 0 && t[k].type == J_ARR && t[k].size > 0)
		*has_sentences_out = 1;
	k = json_get(msg, t, 0, "text");
	char *txt = (k >= 0 && t[k].type == J_STR) ? json_strdup(msg, t, k) : NULL;
	free(heap);
	return txt;
}

void stt_ws_parse(const char *msg, char *typ, size_t tn, char *txt, size_t xn, unsigned *seq_out)
{
	if (txt && xn)
		txt[0] = 0;
	char *s = stt_ws_parse_ex(msg, typ, tn, seq_out, NULL);
	if (s) {
		if (txt && xn)
			snprintf(txt, xn, "%s", s);
		free(s);
	}
}

int stt_ws_parse_split(const char *msg, char **locked_out, char **tail_out)
{
	jtok st[128];
	jtok *t = st, *heap = NULL;
	int cap = 128, nt;
	size_t mlen = msg ? strlen(msg) : 0;

	if (locked_out)
		*locked_out = NULL;
	if (tail_out)
		*tail_out = NULL;
	if (!mlen)
		return 0;

	nt = json_parse(msg, mlen, t, cap);
	while (nt == -2 && cap < 262144) {
		cap = cap < 1024 ? 1024 : cap * 2;
		jtok *nb = realloc(heap, (size_t)cap * sizeof(jtok));
		if (!nb)
			break;
		heap = t = nb;
		nt = json_parse(msg, mlen, t, cap);
	}
	if (nt < 1 || t[0].type != J_OBJ) {
		free(heap);
		return 0;
	}
	int kl = json_get(msg, t, 0, "locked");
	int kt = json_get(msg, t, 0, "tail");
	int found = (kl >= 0 && t[kl].type == J_STR) || (kt >= 0 && t[kt].type == J_STR);
	if (found) {
		if (locked_out && kl >= 0 && t[kl].type == J_STR)
			*locked_out = json_strdup(msg, t, kl);
		if (tail_out && kt >= 0 && t[kt].type == J_STR)
			*tail_out = json_strdup(msg, t, kt);
	}
	free(heap);
	return found;
}
