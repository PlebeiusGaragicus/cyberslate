/*
 * host_audio_stubs.c — Mac host stand-in for headset SCO audio, RNNoise VAD and libcurl WebSocket STT so
 * cyberslate-call can be built and exercised in tools/check.sh without /dev/rossini_sco, libsbc or RNNoise.
 *
 * Optional test environment:
 *   CYBERSLATE_CALL_RX_PCM    raw 16 kHz signed 16-bit LE mono PCM fed into rx_main (16 samples per 32-byte packet)
 *   CYBERSLATE_CALL_CLOSE_LOG file appended with "ended" | "sent" | "quiet" when the call closes its SCO link
 */
#include "memo_clean.h"
#include "sco_session.h"
#include "stt_ws.h"

#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <poll.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

int sco_wide = 1;
int sco_nocall;
double sco_skip_s;
volatile sig_atomic_t sco_abort;

static int peer_fd = -1;
static volatile int pump_stop;
static pthread_t pump_tid;
static int pump_on;

double sco_now(void)
{
	struct timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	return t.tv_sec + t.tv_nsec / 1e9;
}

static void *pump_main(void *arg)
{
	int rx_fd = -1;
	const char *rx_path = (const char *)arg;
	if (rx_path && rx_path[0])
		rx_fd = open(rx_path, O_RDONLY);
	uint8_t sink[512], pkt[32];
	while (!pump_stop) {
		struct pollfd pf = {peer_fd, POLLIN, 0};
		if (poll(&pf, 1, rx_fd >= 0 ? 1 : 20) > 0 && (pf.revents & POLLIN)) {
			if (read(peer_fd, sink, sizeof sink) <= 0)
				break;
		}
		if (rx_fd >= 0) {
			ssize_t r = read(rx_fd, pkt, sizeof pkt);
			if (r == 32) {
				if (write(peer_fd, pkt, 32) != 32)
					break;
			} else {
				close(rx_fd);
				rx_fd = -1;
			}
		}
	}
	if (rx_fd >= 0)
		close(rx_fd);
	return NULL;
}

static int host_sco_open(char *addr)
{
	int sv[2];
	if (socketpair(AF_UNIX, SOCK_STREAM, 0, sv) != 0)
		return -1;
	if (addr)
		snprintf(addr, 18, "00:11:22:33:44:55");
	sco_wide = 1;
	peer_fd = sv[1];
	pump_stop = 0;
	pump_on = pthread_create(&pump_tid, NULL, pump_main, (void *)getenv("CYBERSLATE_CALL_RX_PCM")) == 0;
	return sv[0];
}

int sco_open(char *addr, const char *addr_arg) { (void)addr_arg; return host_sco_open(addr); }
int sco_open_warm(char *addr, const char *addr_arg) { (void)addr_arg; return host_sco_open(addr); }
int sco_open_quiet(char *addr, const char *addr_arg) { (void)addr_arg; return host_sco_open(addr); }

static void host_sco_close(int fd, const char *why)
{
	const char *logp = getenv("CYBERSLATE_CALL_CLOSE_LOG");
	if (logp && logp[0]) {
		int lf = open(logp, O_WRONLY | O_CREAT | O_APPEND, 0644);
		if (lf >= 0) {
			char line[64];
			int n = snprintf(line, sizeof line, "%s\n", why);
			if (n > 0 && write(lf, line, (size_t)n) < 0) {}
			close(lf);
		}
	}
	pump_stop = 1;
	if (fd >= 0)
		close(fd);
	if (pump_on) {
		pthread_join(pump_tid, NULL);
		pump_on = 0;
	}
	if (peer_fd >= 0) {
		close(peer_fd);
		peer_fd = -1;
	}
}

void sco_close(int fd, const char *addr) { (void)addr; host_sco_close(fd, "ended"); }
void sco_close_quiet(int fd, const char *addr) { (void)addr; host_sco_close(fd, "quiet"); }
void sco_close_sent(int fd, const char *addr) { (void)addr; host_sco_close(fd, "sent"); }

void sco_rx_init(ScoRx *r) { memset(r, 0, sizeof *r); r->wide = 1; }
size_t sco_rx(ScoRx *r, const uint8_t *b, int16_t *out)
{
	(void)r;
	memcpy(out, b, 32);
	return 16;
}

int sco_tx_rate(void) { return 16000; }
int sco_tx_samples(void) { return MSBC_SAMPLES; }
void sco_tx_init(ScoTx *t) { memset(t, 0, sizeof *t); t->wide = 1; }
void sco_tx_packet(ScoTx *t, const int16_t *pcm, uint8_t air[60])
{
	(void)t, (void)pcm;
	memset(air, 0, 60);
}

void sco_vol_pip_push(int16_t *ring, size_t cap, size_t head, size_t *len, int rate, size_t per, int vol127)
{
	(void)ring, (void)cap, (void)head, (void)len, (void)rate, (void)per, (void)vol127;
}

void sco_wav_scale_tx(const int16_t *src, int step, int16_t *dst, size_t per)
{
	for (size_t i = 0; i < per; i++)
		dst[i] = (int16_t)(src[i * (size_t)step] * 0.45);
}

void sco_wav_header(uint8_t *h, int rate, uint32_t samples)
{
	uint32_t data = samples * 2, riff = 36 + data, br = (uint32_t)rate * 2;
	memcpy(h, "RIFF", 4);
	h[4] = riff & 255; h[5] = (riff >> 8) & 255; h[6] = (riff >> 16) & 255; h[7] = (riff >> 24) & 255;
	memcpy(h + 8, "WAVEfmt ", 8);
	h[16] = 16; h[17] = h[18] = h[19] = 0;
	h[20] = 1; h[21] = 0;
	h[22] = 1; h[23] = 0;
	h[24] = rate & 255; h[25] = (rate >> 8) & 255; h[26] = (rate >> 16) & 255; h[27] = (rate >> 24) & 255;
	h[28] = br & 255; h[29] = (br >> 8) & 255; h[30] = (br >> 16) & 255; h[31] = (br >> 24) & 255;
	h[32] = 2; h[33] = 0;
	h[34] = 16; h[35] = 0;
	memcpy(h + 36, "data", 4);
	h[40] = data & 255; h[41] = (data >> 8) & 255; h[42] = (data >> 16) & 255; h[43] = (data >> 24) & 255;
}

/* ---- simple energy VAD stand-in for RNNoise --------------------------------------------------------------------- */
struct MemoClean { float vad; };

MemoClean *memo_clean_new(void) { return calloc(1, sizeof(MemoClean)); }
void memo_clean_free(MemoClean *c) { free(c); }
float memo_clean_vad(const MemoClean *c) { return c ? c->vad : 0.0f; }

size_t memo_clean(MemoClean *c, const int16_t *in, size_t n, int16_t *out)
{
	if (out && in && n)
		memcpy(out, in, n * sizeof(int16_t));
	if (c && in && n) {
		double sum = 0;
		for (size_t i = 0; i < n; i++)
			sum += (double)in[i] * (double)in[i];
		double rms = sqrt(sum / (double)n);
		c->vad = rms > 1000.0 ? 0.95f : 0.05f;
	}
	return n;
}

size_t memo_clean_flush(MemoClean *c, int16_t *out) { (void)c, (void)out; return 0; }

/* ---- streaming STT WebSocket stub -----------------------------------------------------------------------------------
 * With nothing set it reports 404, so cyberslate-call-host uses HTTP transcribe_wav. With CYBERSLATE_CALL_STT_WORDS set
 * (a phrase) it is a live transcriber that hears that phrase: as audio is sent it gives partials of two words more for
 * each 0.3 s (all of them locked), and after the commit the phrase whole as the final. A frame here is
 * "TYPE\tSEQ\tTEXT", which the parsers below take apart. */
static const char *stub_words(void)
{
	const char *w = getenv("CYBERSLATE_CALL_STT_WORDS");
	return w && w[0] ? w : NULL;
}
static unsigned stub_seq;      /* the phrase's, from its start */
static size_t stub_samples;    /* audio taken since the start */
static int stub_given;         /* words the last partial had */
static int stub_commit;        /* a commit waits for its final */

void stt_ws_close(SttWs *w)
{
	if (!w) return;
	free(w->rbuf);
	memset(w, 0, sizeof *w);
	w->fd = -1;
}

int stt_ws_open_ex(SttWs *w, const char *ws_url, const char *api_key, const char *user_agent,
		   const volatile sig_atomic_t *abort_flag)
{
	(void)ws_url, (void)api_key, (void)user_agent, (void)abort_flag;
	if (!w) return -1;
	if (!stub_words()) {
		w->http = 404;
		return -1;
	}
	w->curl = w, w->http = 0;
	return 0;
}

int stt_ws_send(SttWs *w, const void *buf, size_t n, unsigned flags, const volatile sig_atomic_t *abort_flag)
{
	(void)abort_flag;
	if (!w || !w->curl) return -1;
	if (flags & STT_WS_BINARY) {
		stub_samples += n / 2;
		return 0;
	}
	char t[160];
	snprintf(t, sizeof t, "%.*s", (int)(n < sizeof t - 1 ? n : sizeof t - 1), (const char *)buf);
	const char *q = strstr(t, "\"seq\":");
	if (strstr(t, "\"start\"")) stub_seq = q ? (unsigned)atoi(q + 6) : 0, stub_samples = 0, stub_given = 0, stub_commit = 0;
	else if (strstr(t, "\"commit\"")) stub_commit = 1;
	return 0;
}

int stt_ws_stalled(SttWs *w, double secs) { (void)w, (void)secs; return 0; }

static int stub_frame(SttWs *w, const char *typ, const char *text, size_t tl)
{
	size_t need = tl + 48;
	char *b = realloc(w->rbuf, need);
	if (!b) return -1;
	w->rbuf = b, w->rcap = need;
	w->rlen = (size_t)snprintf(b, need, "%s\t%u\t%.*s", typ, stub_seq, (int)tl, text);
	return 1;
}
int stt_ws_recv_dyn(SttWs *w, int timeout_ms, const volatile sig_atomic_t *abort_flag)
{
	(void)abort_flag;
	const char *all = stub_words();
	if (!w || !w->curl || !all) return -1;
	if (stub_commit) {
		stub_commit = 0;
		return stub_frame(w, "final", all, strlen(all));
	}
	int want = 2 * (int)(stub_samples / 4800), n = 0;
	size_t upto = 0;
	for (size_t i = 0; all[i] && n < want; i++)
		if (all[i] != ' ' && (!all[i + 1] || all[i + 1] == ' ')) n++, upto = i + 1;
	if (n > stub_given) {
		stub_given = n;
		return stub_frame(w, "partial", all, upto);
	}
	if (timeout_ms > 0) usleep((useconds_t)timeout_ms * 1000);
	return 0;
}

int stt_ws_recv(SttWs *w, int timeout_ms, char *out, size_t on, const volatile sig_atomic_t *abort_flag)
{
	(void)abort_flag;
	if (!w || !w->curl) return -1;
	if (timeout_ms > 0) usleep((useconds_t)timeout_ms * 1000);
	if (out && on) out[0] = 0;
	return 0;
}

char *stt_ws_parse_ex(const char *msg, char *typ, size_t tn, unsigned *seq_out, int *has_sentences_out)
{
	const char *a = msg ? strchr(msg, '\t') : NULL, *b = a ? strchr(a + 1, '\t') : NULL;
	if (typ && tn) snprintf(typ, tn, "%.*s", a ? (int)(a - msg) : 0, msg ? msg : "");
	if (seq_out) *seq_out = a ? (unsigned)atoi(a + 1) : 0;
	if (has_sentences_out) *has_sentences_out = 0;
	return b ? strdup(b + 1) : NULL;
}

void stt_ws_parse(const char *msg, char *typ, size_t tn, char *txt, size_t xn, unsigned *seq_out)
{
	char *t = stt_ws_parse_ex(msg, typ, tn, seq_out, NULL);
	if (txt && xn) snprintf(txt, xn, "%s", t ? t : "");
	free(t);
}

int stt_ws_parse_split(const char *msg, char **locked_out, char **tail_out)   /* (no word is left open here) */
{
	(void)msg;
	if (locked_out) *locked_out = NULL;
	if (tail_out) *tail_out = NULL;
	return 0;
}
