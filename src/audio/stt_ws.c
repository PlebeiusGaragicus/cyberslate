/*
 * stt_ws.c — shared ABVStudio WebSocket streaming STT client (libcurl dlopen, zero stdio data symbols).
 */
#define _GNU_SOURCE
#include "stt_ws.h"

#include <dlfcn.h>
#include <poll.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include "json.h"
#include "secret_env.h"

typedef long long ws_off;
struct ws_frame { int age, flags; ws_off offset, bytesleft; size_t len; };

#define CURLE_AGAIN 81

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
	w->fd = -1;
	w->seq = 0;
	w->sent = 0;
	w->rlen = 0;
}

int stt_ws_open(SttWs *w, const char *ws_url, const char *api_key, const char *user_agent)
{
	if (w->curl)
		return 0;
	if (!ws_url || !ws_url[0] || !api_key || !api_key[0] || stt_ws_load() != 0)
		return -1;
	if (w->fail_at > 0 && ws_now() - w->fail_at < 4.0)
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
	w_setopt(c, 78, 6L);                                            /* CURLOPT_CONNECTTIMEOUT */
	w_setopt(c, 141, 2L);                                           /* CURLOPT_CONNECT_ONLY = 2 (WebSocket) */
	int r = w_perform(c);
	w_getinfo(c, 0x200002, &code);                                  /* CURLINFO_RESPONSE_CODE */
	if (r || (code && code != 101)) {
		w_cleanup(c);
		w_slist_free(hl);
		w->fail_at = ws_now();
		return -1;
	}
	w->curl = c;
	w->hdrs = hl;
	w->fd = -1;
	w_getinfo(c, 0x50002c, &w->fd);                                 /* CURLINFO_ACTIVESOCKET */
	w->ping_at = ws_now();
	w->fail_at = 0;
	w->rlen = 0;
	return 0;
}

int stt_ws_send(SttWs *w, const void *buf, size_t n, unsigned flags, const volatile sig_atomic_t *abort_flag)
{
	if (!w->curl)
		return -1;
	const char *p = buf;
	double until = ws_now() + 5.0;
	while (n) {
		size_t sent = 0;
		int r = w_ws_send(w->curl, p, n, &sent, 0, flags);
		p += sent;
		n -= sent;
		if (r == CURLE_AGAIN || (!r && n)) {
			if (ws_now() > until || (abort_flag && *abort_flag))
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

int stt_ws_recv(SttWs *w, int timeout_ms, char *out, size_t on, const volatile sig_atomic_t *abort_flag)
{
	if (!w->curl)
		return -1;
	double deadline = ws_now() + (double)timeout_ms / 1000.0;
	for (;;) {
		size_t got = 0;
		const struct ws_frame *meta = NULL;
		char tmp[2048];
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
		if (meta && (meta->flags & STT_WS_TEXT)) {
			if (w->rlen + got < sizeof w->rbuf - 1) {
				memcpy(w->rbuf + w->rlen, tmp, got);
				w->rlen += got;
				w->rbuf[w->rlen] = 0;
			}
			if (meta->bytesleft == 0) {
				size_t cp = w->rlen < on - 1 ? w->rlen : on - 1;
				memcpy(out, w->rbuf, cp);
				out[cp] = 0;
				w->rlen = 0;
				return 1;
			}
		}
	}
}

void stt_ws_parse(const char *msg, char *typ, size_t tn, char *txt, size_t xn, unsigned *seq_out)
{
	jtok t[64];
	typ[0] = txt[0] = 0;
	if (seq_out)
		*seq_out = 0;
	int nt = json_parse(msg, strlen(msg), t, 64);
	if (nt < 1 || t[0].type != J_OBJ)
		return;
	int k = json_get(msg, t, 0, "type");
	if (k >= 0 && t[k].type == J_STR)
		json_str(msg, t, k, typ, tn);
	k = json_get(msg, t, 0, "text");
	if (k >= 0 && t[k].type == J_STR)
		json_str(msg, t, k, txt, xn);
	k = json_get(msg, t, 0, "seq");
	if (seq_out && k >= 0 && t[k].type == J_PRIM)
		*seq_out = (unsigned)json_int(msg, t, k);
}
