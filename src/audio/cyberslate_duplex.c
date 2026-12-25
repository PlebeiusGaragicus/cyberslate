/*
 * cyberslate_duplex.c → cyberslate/bin/cyberslate-duplex: Talk's full-duplex voice call with one of ABVStudio's speech models
 * (Haru-4B, PersonaPlex-7B, Moshi: they listen and talk at once, a frame every 133 or 80 ms) over the headset's call
 * audio. Unlike cyberslate-call's turn-based pipeline, there is no STT/LLM/TTS turn boundary: the mic streams up
 * continuously, model audio streams down as generated, and barge-in works natively.
 *
 *   the mic (SCO: mSBC at 16 kHz with a headset that has it, else CVSD; sco_session.c, heard at 16 kHz either way)
 *   → 20 ms blocks of 16-bit PCM → a WebSocket (the slate's own libcurl, dlopen: curl 8.15 speaks ws/wss)
 *   → ABVStudio's broker, /v1/calls/live (Phone contacts)
 *   ← each of the model's frames at 16 kHz (the Studio resamples) ← a small buffer against the network's jitter
 *   ← the headset (16 kHz on an mSBC link; halved to 8 kHz on a CVSD one).
 *
 *   cyberslate-duplex call CONTACT [--engine ID]
 *     (system/call.c's: lines out on stdout, `end` or EOF on stdin ends the call.) CONTACT: a contact's id in the
 *     Studio's Phone (a preset: haru, grandma, pizza …; or one of the person's own). The Studio knows its card, who
 *     answers it best and its voice; --engine (haru, personaplex, moshi) says who answers instead.
 *     in:  `mute 1|0` (silence is sent: the models keep time by the caller's sound) · `end`
 *     out: `state ringing|listening|speaking` (ringing: the Studio loads the model, a ringback in the headset;
 *          then listening or speaking as the model's words stop and start) · `agent TEXT` (the model's words, a
 *          phrase at a time) · `err TEXT` (a busy line: the Studio's sentence, and a busy tone) · `note TEXT` (for
 *          the log, not the app: how the call's sound went) · `ended`
 *   cyberslate-duplex probe CONTACT IN.wav OUT.wav [--engine ID] [--seconds N]
 *     (by hand, no headset: IN.wav, 16 kHz mono 16-bit, sent at a microphone's pace; what comes back kept in OUT.wav.)
 *
 * The buffer (playout.c): the model's sound is played `lead` after it arrives, so the next frame is there when this
 * one ends; after a stall and its burst what is queued past the lead is taken out where it is minded least (quiet
 * skipped, speech shortened by a pitch period at a time), cut whole only seconds behind. The model makes a frame for
 * each frame it hears, so the mic must give a second a second: where the headset's link gave less (lost packets),
 * silence fills it. What happened is said to the Studio as the call hangs up (its Recents keep it as `playback`:
 * gaps, ms cut / shortened / skipped, the lead, late frames and the longest stall, seconds heard and sent against
 * seconds live, ms filled, the longest send, the round trip) and on stderr.
 * The key: ABVStudio's (voice.env API_KEY, or llm.env's when that is ABVStudio's) in CYBERSLATE_SECRETS, sent as a header
 * by libcurl: never on a command line, never to the app. The address: voice.env CALLS_URL, else api.abvstudio.net.
 */
#define _GNU_SOURCE
#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <poll.h>
#include <pthread.h>
#include <signal.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include "playout.h"
#include "sco_dict.h"
#include "sco_session.h"
#include "sco_cue.h"

#define RATE 16000                 /* what is sent and what is asked for: the headset's wideband rate */
#define BLOCK 320                  /* 20 ms of it */
static volatile sig_atomic_t quitting;
static int probe;                  /* no headset: a WAV in, a WAV out */

/* ---- lines out (write() only: the glibc helpers' rule) ------------------------------------------------------------ */
static pthread_mutex_t out_mu = PTHREAD_MUTEX_INITIALIZER;
static void put(int fd, const char *fmt, va_list ap)
{
	char b[2048];
	int n = vsnprintf(b, sizeof b - 1, fmt, ap);
	if (n < 0)
		return;
	if (n > (int)sizeof b - 2)
		n = sizeof b - 2;
	for (int i = 0; i < n; i++)
		if (b[i] == '\n' || b[i] == '\r')
			b[i] = ' ';
	b[n++] = '\n';
	pthread_mutex_lock(&out_mu);
	if (write(fd, b, (size_t)n) < 0) {
	}
	pthread_mutex_unlock(&out_mu);
}
static void say(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
static void say(const char *fmt, ...)
{
	va_list ap;
	va_start(ap, fmt);
	put(1, fmt, ap);
	va_end(ap);
}
static void note(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
static void note(const char *fmt, ...)   /* (stderr: cyberslate's log of the helper, the probe's terminal) */
{
	va_list ap;
	va_start(ap, fmt);
	put(2, fmt, ap);
	va_end(ap);
}
static double now(void)
{
	struct timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	return t.tv_sec + t.tv_nsec / 1e9;
}

/* ---- secrets ------------------------------------------------------------------------------------------------------- */
#include "secret_env.h"
static char url[400], key[300];
static int keys(void)
{
	secret_abv_key(key, sizeof key);
	if (!key[0]) {
		say("err No ABVStudio key (llm.env): the voices are the Studio's");
		return -1;
	}
	if (!secret_env_get("voice.env", "CALLS_URL", url, sizeof url)) {
		char orig[220];
		secret_abv_origin(orig, sizeof orig);
		if (!strncmp(orig, "https://", 8))
			snprintf(url, sizeof url, "wss://%s/v1/calls/live", orig + 8);
		else if (!strncmp(orig, "http://", 7))
			snprintf(url, sizeof url, "ws://%s/v1/calls/live", orig + 7);
		else
			snprintf(url, sizeof url, "wss://api.abvstudio.net/v1/calls/live");
	}
	return 0;
}

/* ---- the slate's libcurl, for the WebSocket ---------------------------------------------------------------------------- */
typedef long long c_off;
struct ws_frame { int age, flags; c_off offset, bytesleft; size_t len; };
#define WS_TEXT 1
#define WS_BINARY 2
#define WS_CLOSE 8
#define CURLE_AGAIN 81
static int (*c_global)(long);
static void *(*c_easy)(void);
static int (*c_setopt)(void *, int, ...);
static int (*c_perform)(void *);
static void (*c_cleanup)(void *);
static int (*c_getinfo)(void *, int, ...);
static void *(*c_slist)(void *, const char *);
static const char *(*c_strerror)(int);
static int (*c_ws_send)(void *, const void *, size_t, size_t *, c_off, unsigned);
static int (*c_ws_recv)(void *, void *, size_t, size_t *, const struct ws_frame **);
static void *curl;
static int ws_fd = -1;
static int curl_load(void)
{
	void *h = dlopen("libcurl.so.4", RTLD_LAZY);
	if (!h) {
		char lp[512];
		const char *cd = getenv("CYBERSLATE_DIR");
		if (cd && *cd) { snprintf(lp, sizeof(lp), "%s/lib/libcurl.so.4", cd); h = dlopen(lp, RTLD_LAZY); }
		if (!h) h = dlopen("/opt/cyberslate/lib/libcurl.so.4", RTLD_LAZY);
	}
	if (!h) {
		say("err This slate's libcurl couldn't be loaded");
		return -1;
	}
#define SYM(v, n) do { *(void **)&v = dlsym(h, n); if (!v) { say("err libcurl has no %s (no WebSockets?)", n); return -1; } } while (0)
	SYM(c_global, "curl_global_init"); SYM(c_easy, "curl_easy_init"); SYM(c_setopt, "curl_easy_setopt");
	SYM(c_perform, "curl_easy_perform"); SYM(c_cleanup, "curl_easy_cleanup"); SYM(c_getinfo, "curl_easy_getinfo");
	SYM(c_slist, "curl_slist_append"); SYM(c_strerror, "curl_easy_strerror");
	SYM(c_ws_send, "curl_ws_send"); SYM(c_ws_recv, "curl_ws_recv");
#undef SYM
	c_global(3);
	return 0;
}
static int ws_open(void)   /* 0: the socket is open (the handshake done) */
{
	char auth[400];
	long code = 0;
	curl = c_easy();
	if (!curl)
		return -1;
	snprintf(auth, sizeof auth, "Authorization: Bearer %s", key);
	c_setopt(curl, 10002, url);                       /* CURLOPT_URL */
	c_setopt(curl, 10023, c_slist(NULL, auth));       /* CURLOPT_HTTPHEADER */
	c_setopt(curl, 10018, "cyberslate-duplex");          /* CURLOPT_USERAGENT */
	c_setopt(curl, 99, 1L);                           /* CURLOPT_NOSIGNAL */
	c_setopt(curl, 78, 12L);                          /* CURLOPT_CONNECTTIMEOUT */
	c_setopt(curl, 141, 2L);                          /* CURLOPT_CONNECT_ONLY: 2, a WebSocket of our own to read and write */
	int r = c_perform(curl);
	c_getinfo(curl, 0x200002, &code);                 /* CURLINFO_RESPONSE_CODE */
	if (r || (code && code != 101)) {
		if (code == 401 || code == 403)
			say("err The Studio didn't take this slate's key");
		else if (code)
			say("err The Studio didn't open the line (%ld)", code);
		else
			say("err The Studio couldn't be reached (%s)", c_strerror(r));
		return -1;
	}
	c_getinfo(curl, 0x50002c, &ws_fd);                /* CURLINFO_ACTIVESOCKET */
	return 0;
}
static int ws_send(const void *b, size_t n, unsigned flags)   /* all of it, or -1 */
{
	const char *p = b;
	double until = now() + 5;
	while (n) {
		size_t sent = 0;
		int r = c_ws_send(curl, p, n, &sent, 0, flags);
		p += sent, n -= sent;
		if (r == CURLE_AGAIN || (!r && n)) {
			struct pollfd f = {ws_fd, POLLOUT, 0};
			if (now() > until)
				return -1;
			poll(&f, 1, 20);
		} else if (r)
			return -1;
	}
	return 0;
}

/* ---- what is heard from the Studio: samples for the headset, played `lead` after they come ----------------------------- */
static pthread_mutex_t mu = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t cv = PTHREAD_COND_INITIALIZER;
static Playout po;                 /* (mu) at the link's rate */
static int tx_rate = RATE;
static float half_z[15];           /* 16 → 8 kHz for a CVSD link: the last samples, for the filter */
static int half_phase;
static void tx_push(const int16_t *s, size_t n, int at_once)   /* 16 kHz in; AT_ONCE: a tone of ours, no lead */
{
	/* a half-band low-pass (15 taps, Hamming, 3.4 kHz) before every other sample is dropped */
	static const float H[15] = {-0.0023f, 0, 0.0151f, 0, -0.0612f, 0, 0.2987f, 0.4994f, 0.2987f, 0, -0.0612f, 0, 0.0151f, 0, -0.0023f};
	static int16_t half[PO_Q];
	size_t m = 0;
	pthread_mutex_lock(&mu);
	if (tx_rate == 8000) {
		for (size_t i = 0; i < n && m < PO_Q; i++) {
			float a = 0;
			memmove(half_z, half_z + 1, sizeof half_z - sizeof half_z[0]);
			half_z[14] = s[i];
			if ((half_phase ^= 1))
				continue;
			for (int k = 0; k < 15; k++)
				a += H[k] * half_z[k];
			half[m++] = (int16_t)(a > 32767 ? 32767 : a < -32768 ? -32768 : a);
		}
		s = half, n = m;
	}
	playout_push(&po, s, n, now(), at_once);
	pthread_cond_broadcast(&cv);
	pthread_mutex_unlock(&mu);
}
static void tx_clear(void)
{
	pthread_mutex_lock(&mu);
	playout_clear(&po);
	pthread_mutex_unlock(&mu);
}
static int sco_fd = -1;
static int tone_only = 1;          /* (mu) before the call is live: a queue run dry is a tone's end, not a gap */
#define DTXQ (16000 * 2)
static int16_t dict_txq[DTXQ];
static size_t dtx_head, dtx_len;   /* (mu) dictation start/end beeps & idle volume pip (drained ahead of model audio) */
static int dtx_is_pip;             /* (mu) 1 when dict_txq holds only a replaceable volume pip */
static int dictating;              /* (mu) keyboard dictation is borrowing this call's SCO link */
static pthread_mutex_t dict_mu = PTHREAD_MUTEX_INITIALIZER;
static ScoDict dict_rec;           /* (dict_mu) live 16 kHz WAV recorder while dictating */
static void dict_end(int keep, const char *err_msg)
{
	double secs = 0;
	pthread_mutex_lock(&dict_mu);
	int was = dict_rec.on;
	int ok = was ? sco_dict_finish(&dict_rec, keep, &secs) : 0;
	pthread_mutex_unlock(&dict_mu);
	if (!was)
		return;
	pthread_mutex_lock(&mu);
	dictating = 0;
	playout_clear(&po);
	if (keep && ok) {
		if (dtx_is_pip)
			dtx_len = 0;
		dtx_is_pip = 0;
		/* Dictation borrowed this call's link, which stays open: play falling "paused" cue, not "ended". */
		sco_cue_push(dict_txq, DTXQ, dtx_head, &dtx_len, sco_tx_rate(), (size_t)sco_tx_samples(), CUE_PAUSE);
	} else if (!keep) {
		dtx_len = 0;
		dtx_is_pip = 0;
	}
	pthread_cond_broadcast(&cv);
	pthread_mutex_unlock(&mu);
	if (keep) {
		if (ok)
			say("dict done %.1f", secs);
		else
			say("dict err %s", err_msg ? err_msg : "nothing came from the headset");
	} else if (err_msg) {
		say("dict err %s", err_msg);
	}
}
static void *tx_main(void *arg)
{
	(void)arg;
	ScoTx tx;
	size_t per = (size_t)sco_tx_samples();
	sco_tx_init(&tx);
	for (;;) {
		int16_t pcm[SCO_RX_MAX];
		uint8_t air[60];
		int have = 0;
		pthread_mutex_lock(&mu);
		while (!quitting) {
			if (dtx_len >= per) {
				for (size_t i = 0; i < per; i++)
					pcm[i] = dict_txq[dtx_head], dtx_head = (dtx_head + 1) % DTXQ, dtx_len--;
				if (!dtx_len)
					dtx_is_pip = 0;
				have = 1;
				break;
			}
			if (!dictating && playout_pop(&po, pcm, per, now(), tone_only)) {
				have = 1;
				break;
			}
			struct timespec t;
			clock_gettime(CLOCK_REALTIME, &t);
			t.tv_nsec += 5000000;
			if (t.tv_nsec >= 1000000000)
				t.tv_sec++, t.tv_nsec -= 1000000000;
			pthread_cond_timedwait(&cv, &mu, &t);
		}
		pthread_mutex_unlock(&mu);
		if (quitting || !have)
			return NULL;
		sco_tx_packet(&tx, pcm, air);
		if (write(sco_fd, air, 60) != 60 && errno != EINTR)
			usleep(7500);
	}
}
static double tone_t;
static void tone(double f1, double f2, double seconds, double amp)   /* two tones together, into the headset at once */
{
	int16_t b[BLOCK];
	for (size_t left = (size_t)(seconds * RATE); left && !quitting;) {
		size_t n = left < BLOCK ? left : BLOCK;
		for (size_t i = 0; i < n; i++, tone_t += 1.0 / RATE)
			b[i] = (int16_t)(amp * 32767 * 0.5 * (sin(2 * M_PI * f1 * tone_t) + sin(2 * M_PI * f2 * tone_t)));
		tx_push(b, n, 1);
		left -= n;
	}
}
static void tx_wait(double most)   /* until what is queued has been heard */
{
	double until = now() + most;
	for (;;) {
		pthread_mutex_lock(&mu);
		size_t n = po.len;
		pthread_mutex_unlock(&mu);
		if (n < (size_t)sco_tx_samples() || now() > until || probe)
			return;
		usleep(20000);
	}
}

/* ---- what is said: the mic's samples, 16 kHz, for the network to take ------------------------------------------------- */
#define MICQ (RATE * 2)
static int16_t micq[MICQ];
static size_t mic_head, mic_len;   /* (mu) */
static int muted;
static void mic_push(const int16_t *s, size_t n)
{
	pthread_mutex_lock(&mu);
	for (size_t i = 0; i < n; i++) {
		if (mic_len == MICQ)   /* (the network stalled for two seconds: the oldest goes) */
			mic_head = (mic_head + 1) % MICQ, mic_len--;
		micq[(mic_head + mic_len++) % MICQ] = (muted || dictating) ? 0 : s[i];
	}
	pthread_mutex_unlock(&mu);
}
static void *rx_main(void *arg)
{
	(void)arg;
	ScoRx rx;
	sco_rx_init(&rx);
	while (!quitting) {
		uint8_t b[32 * 8];
		int16_t raw[SCO_RX_MAX * 8];
		/* Poll with a 100 ms timeout so shutdown exits cleanly without pthread_cancel (cancelling mid-write can leave
		 * out_mu or mu locked and deadlock shutdown). */
		struct pollfd pf = {sco_fd, POLLIN, 0};
		if (poll(&pf, 1, 100) == 0)
			continue;
		ssize_t r = read(sco_fd, b, sizeof b);
		if (r <= 0) {
			if (r < 0 && (errno == EINTR || errno == EAGAIN))
				continue;
			dict_end(0, "the headset stopped sending");
			say("err the headset stopped sending (%s)", r ? strerror(errno) : "end");
			quitting = 1;
			break;
		}
		size_t m = 0;
		for (ssize_t i = 0; i + 32 <= r; i += 32)
			m += sco_rx(&rx, b + i, raw + m);
		mic_push(raw, m);
		pthread_mutex_lock(&mu);
		int is_dict = dictating;
		pthread_mutex_unlock(&mu);
		if (is_dict) {
			char wl[160] = "";
			pthread_mutex_lock(&dict_mu);
			int rc = sco_dict_feed(&dict_rec, raw, m, wl, sizeof wl);
			pthread_mutex_unlock(&dict_mu);
			if (wl[0])
				say("dict %s", wl);
			if (rc > 0)
				dict_end(1, NULL);
			else if (rc < 0)
				dict_end(0, "the recording couldn't be written");
		}
	}
	return NULL;
}
/* the probe's microphone: a WAV (16 kHz mono 16-bit) at a microphone's pace, then silence */
static const char *probe_in, *probe_out;
static int out_fd = -1;
static uint32_t out_n;
static void *wav_main(void *arg)
{
	(void)arg;
	int fd = open(probe_in, O_RDONLY);
	int16_t b[BLOCK];
	double t = now();
	if (fd >= 0)
		lseek(fd, 44, SEEK_SET);
	while (!quitting) {
		ssize_t r = fd >= 0 ? read(fd, b, sizeof b) : 0;
		if (r < (ssize_t)sizeof b)
			memset((char *)b + (r > 0 ? r : 0), 0, sizeof b - (size_t)(r > 0 ? r : 0));
		mic_push(b, BLOCK);
		t += (double)BLOCK / RATE;
		double w = t - now();
		if (w > 0)
			usleep((useconds_t)(w * 1e6));
	}
	if (fd >= 0)
		close(fd);
	return NULL;
}

/* ---- the Studio's words -------------------------------------------------------------------------------------------- */
static size_t json_unstr(const char *p, char *out, size_t on)   /* the string value starting after its opening quote */
{
	size_t k = 0;
	while (*p && *p != '"' && k + 4 < on) {
		if (*p != '\\') {
			out[k++] = *p++;
			continue;
		}
		p++;
		char c = *p ? *p++ : 0;
		if (c == 'n' || c == 't')
			out[k++] = ' ';
		else if (c == 'u' && strlen(p) >= 4) {
			unsigned u = (unsigned)strtoul((char[5]){p[0], p[1], p[2], p[3], 0}, NULL, 16);
			p += 4;
			if (u < 0x80)
				out[k++] = (char)u;
			else if (u < 0x800)
				out[k++] = (char)(0xC0 | u >> 6), out[k++] = (char)(0x80 | (u & 63));
			else
				out[k++] = (char)(0xE0 | u >> 12), out[k++] = (char)(0x80 | ((u >> 6) & 63)), out[k++] = (char)(0x80 | (u & 63));
		} else if (c)
			out[k++] = c;
	}
	out[k] = 0;
	return k;
}
static const char *jval(const char *j, const char *name)   /* what follows "name": in J (the first), or NULL */
{
	char pat[40];
	snprintf(pat, sizeof pat, "\"%s\":", name);
	const char *p = strstr(j, pat);
	if (!p)
		return NULL;
	p += strlen(pat);
	while (*p == ' ')
		p++;
	return p;
}
static int jstr(const char *j, const char *name, char *out, size_t on)
{
	const char *p = jval(j, name);
	out[0] = 0;
	return p && *p == '"' ? (int)json_unstr(p + 1, out, on) : 0;
}
/* the model's words come a piece a frame: said to the app a phrase at a time (an e-ink screen can't follow seven
 * pieces a second). `speaking` at a word; `listening` once none has come for 1.6 s */
static char phrase[400];
static size_t nphrase;
static double word_at;
static int speaking;
static void phrase_out(size_t n)
{
	char c = phrase[n];
	phrase[n] = 0;
	const char *s = phrase;
	while (*s == ' ')
		s++;
	if (*s)
		say("agent %s", s);
	phrase[n] = c;
	memmove(phrase, phrase + n, nphrase - n + 1);
	nphrase -= n;
}
static void words(const char *t)
{
	int any = 0;
	for (const char *q = t; *q; q++) {
		if (*q != ' ')
			any = 1;
		if (nphrase + 1 < sizeof phrase && !(nphrase == 0 && *q == ' ') && !(*q == ' ' && nphrase && phrase[nphrase - 1] == ' '))
			phrase[nphrase++] = *q;
	}
	phrase[nphrase] = 0;
	if (!any)
		return;
	word_at = now();
	if (!speaking)
		speaking = 1, say("state speaking");
	size_t end = nphrase;
	while (end && phrase[end - 1] == ' ')
		end--;
	if (end >= 12 && strchr(".!?", phrase[end - 1]))
		phrase_out(nphrase);
	else if (nphrase > 110) {   /* a long run with no stop: out at its last space */
		size_t k = nphrase;
		while (k > 60 && phrase[k - 1] != ' ')
			k--;
		phrase_out(k);
	}
}
static void words_tick(void)
{
	double t = now();
	if (nphrase && t - word_at > 1.0)
		phrase_out(nphrase);
	if (speaking && t - word_at > 1.6)
		speaking = 0, say("state listening");
}

/* ---- the call ------------------------------------------------------------------------------------------------------ */
static void on_term(int s) { (void)s; quitting = 1; sco_abort = 1; }
static int live, ended;
static double rtt = -1, rtt_max;
static char why_ended[300];
static void on_text(char *j)
{
	char s[1200];
	/* (by its first name: the last message carries the whole call, with a "text" of its own) */
	if (!strncmp(j, "{\"text\":", 8)) {
		if (live && jstr(j, "text", s, sizeof s))
			words(s);
		return;
	}
	if (!strncmp(j, "{\"pong\":", 8)) {
		rtt = now() * 1000 - strtod(jval(j, "pong"), NULL);
		if (rtt > rtt_max)
			rtt_max = rtt;
		return;
	}
	if (strncmp(j, "{\"state\":", 9) || !jstr(j, "state", s, sizeof s))
		return;
	if (!strcmp(s, "starting")) {
		if (jstr(j, "step", s, sizeof s))
			note("the Studio: %s", s);
	} else if (!strcmp(s, "live")) {
		pthread_mutex_lock(&mu);
		playout_clear(&po), tone_only = 0, mic_len = 0;   /* (the ringing stops; what the mic heard till now isn't sent) */
		pthread_mutex_unlock(&mu);
		live = 1;
		if (jstr(j, "engine", s, sizeof s))
			note("answered by %s", s);
		say("state listening");
	} else if (!strcmp(s, "ended")) {
		ended = 1;
		if (jstr(j, "error", s, sizeof s)) {
			int busy = jval(j, "busy") != NULL;
			say("err %s", s);
			if (!live) {   /* a busy line: the tone a phone gives (480 + 620 Hz, half a second on and off); else three beeps */
				tx_clear();
				for (int i = 0; i < (busy ? 4 : 3); i++) {
					tone(480, busy ? 620 : 480, busy ? 0.5 : 0.15, 0.2);
					tone(0, 0, busy ? 0.5 : 0.15, 0);
				}
				tx_wait(5);
			}
		} else if (jstr(j, "reason", s, sizeof s))
			snprintf(why_ended, sizeof why_ended, "%s", s);
	}
}
static unsigned late;              /* frames that came 60 ms or more after they were due (the one before, and its length) */
static double stall_s, got_s;      /* the longest of those waits; seconds of sound that came */
static void on_frame(const uint8_t *b, size_t n)   /* u32 frame, f32 step ms, 16-bit samples at RATE */
{
	static double last_at;
	if (n <= 8 || !live)
		return;
	n = (n - 8) / 2;
	double t = now(), over = last_at ? t - last_at - (double)n / RATE : 0;
	if (over > 0.06)
		late++;
	if (over > stall_s)
		stall_s = over;
	last_at = t, got_s += (double)n / RATE;
	if (probe) {
		if (out_fd >= 0 && write(out_fd, b + 8, n * 2) > 0)
			out_n += (uint32_t)n;
		return;
	}
	pthread_mutex_lock(&mu);
	int skip = dictating;
	pthread_mutex_unlock(&mu);
	if (!skip)
		tx_push((const int16_t *)(const void *)(b + 8), n, 0);
}

int main(int argc, char **argv)
{
	char addr[18] = "", ask[400], contact[64] = "", engine[24] = "";
	double seconds = 0;
	if (argc < 3 || (strcmp(argv[1], "call") && strcmp(argv[1], "probe"))) {
		note("usage: cyberslate-duplex call CONTACT [--engine ID] | probe CONTACT IN.wav OUT.wav [--engine ID] [--seconds N]");
		return 2;
	}
	probe = !strcmp(argv[1], "probe");
	for (const char *q = argv[2]; *q; q++)   /* (an id: letters, digits, - and _) */
		if (!((*q >= 'a' && *q <= 'z') || (*q >= '0' && *q <= '9') || *q == '-' || *q == '_') || strlen(argv[2]) >= sizeof contact) {
			say("err No such contact");
			say("ended");
			return 1;
		}
	snprintf(contact, sizeof contact, "%s", argv[2]);
	int i = 3;
	if (probe) {
		if (argc < 5)
			return 2;
		probe_in = argv[3], probe_out = argv[4], i = 5, seconds = 20;
	}
	for (; i < argc; i++) {
		if (i + 1 < argc && !strcmp(argv[i], "--engine") && strlen(argv[i + 1]) < sizeof engine && strspn(argv[i + 1], "abcdefghijklmnopqrstuvwxyz") == strlen(argv[i + 1]))
			snprintf(engine, sizeof engine, "%s", argv[++i]);
		else if (i + 1 < argc && !strcmp(argv[i], "--seconds"))
			seconds = atof(argv[++i]);
	}
	signal(SIGPIPE, SIG_IGN);
	signal(SIGTERM, on_term);
	signal(SIGINT, on_term);
	if (keys() || curl_load()) {
		say("ended");
		return 1;
	}
	pthread_t rx = 0, tx = 0;
	playout_init(&po, RATE);
	if (probe) {
		uint8_t h[44];
		out_fd = open(probe_out, O_WRONLY | O_CREAT | O_TRUNC, 0644);
		sco_wav_header(h, RATE, 0);
		if (out_fd < 0 || write(out_fd, h, 44) != 44) {
			say("err %s can't be written", probe_out);
			return 1;
		}
		pthread_create(&rx, NULL, wav_main, NULL);
	} else {
		sco_fd = sco_open_quiet(addr, NULL);
		if (sco_fd < 0) {   /* (its `err …` line is out) */
			say("ended");
			return 1;
		}
		tx_rate = sco_tx_rate();
		playout_init(&po, tx_rate);
		pthread_create(&tx, NULL, tx_main, NULL);
		pthread_create(&rx, NULL, rx_main, NULL);
	}
	say("state ringing");
	double began = now(), ring_at = now() + 0.3, ping_at = 0, live_at = 0;
	int n = snprintf(ask, sizeof ask, "{\"contact\":\"%s\",\"sample_rate\":%d", contact, RATE);
	if (engine[0])
		n += snprintf(ask + n, sizeof ask - (size_t)n, ",\"engine\":\"%s\"", engine);
	snprintf(ask + n, sizeof ask - (size_t)n, "}");
	if (ws_open() || ws_send(ask, strlen(ask), WS_TEXT)) {
		if (curl && ws_fd >= 0)
			say("err The line dropped");
		quitting = 1;
	}
	/* one thread has the socket: what came is read, then what the mic gave is sent; stdin's lines between */
	static uint8_t msg[256 * 1024];
	size_t nmsg = 0;
	char in[512];
	size_t nin = 0;
	int stdin_open = 1, skipping = 0;
	size_t sent = 0;                      /* the mic's samples sent since the call went live */
	double send_s = 0, filled_s = 0;      /* the longest a send took; silence put where the mic gave nothing */
	while (!quitting && !ended) {
		struct pollfd p[2] = {{ws_fd, POLLIN, 0}, {stdin_open ? 0 : -1, POLLIN, 0}};
		poll(p, 2, 5);
		if (p[1].revents) {
			ssize_t r = read(0, in + nin, sizeof in - 1 - nin);
			if (r <= 0) {
				if (probe)
					stdin_open = 0;   /* (by hand with no terminal: the seconds end it) */
				else
					break;
			} else {
				nin += (size_t)r, in[nin] = 0;
				char *l = in, *nl;
				while ((nl = strchr(l, '\n'))) {
					*nl = 0;
					if (!strcmp(l, "end"))
						quitting = 1;
					else if (!strncmp(l, "mute ", 5)) {
						pthread_mutex_lock(&mu);
						muted = atoi(l + 5) != 0;
						pthread_mutex_unlock(&mu);
					} else if (!strncmp(l, "dictate ", 8) && !probe) {
						char path[256] = "";
						double max_s = 120.0;
						dict_end(0, NULL);
						if (sscanf(l + 8, "%255s %lf", path, &max_s) < 1 || !path[0]) {
							say("dict err no output path");
						} else {
							pthread_mutex_lock(&dict_mu);
							int ok = sco_dict_start(&dict_rec, path, max_s, 0.38) == 0;
							pthread_mutex_unlock(&dict_mu);
							if (!ok) {
								say("dict err the recording couldn't be written (%s)", strerror(errno));
							} else {
								pthread_mutex_lock(&mu);
								dictating = 1;
								dtx_len = 0;
								dtx_is_pip = 0;
								sco_cue_push(dict_txq, DTXQ, dtx_head, &dtx_len, sco_tx_rate(), (size_t)sco_tx_samples(), CUE_START);
								pthread_cond_broadcast(&cv);
								pthread_mutex_unlock(&mu);
								say("dict rec");
							}
						}
					} else if (!strcmp(l, "dictate_stop")) {
						dict_end(1, NULL);
					} else if (!strcmp(l, "dictate_cancel")) {
						dict_end(0, NULL);
					} else if (!strncmp(l, "pip ", 4) && !probe) {
						pthread_mutex_lock(&mu);
						if (live && !dictating && !speaking && (!dtx_len || dtx_is_pip) && po.len == 0) {
							dtx_head = dtx_len = 0;
							dtx_is_pip = 1;
							sco_vol_pip_push(dict_txq, DTXQ, dtx_head, &dtx_len,
									 sco_tx_rate(), (size_t)sco_tx_samples(), atoi(l + 4));
							pthread_cond_broadcast(&cv);
						}
						pthread_mutex_unlock(&mu);
					}
					l = nl + 1;
				}
				nin = strlen(l);
				memmove(in, l, nin + 1);
				if (nin == sizeof in - 1)
					nin = 0;
			}
		}
		for (;;) {   /* everything that has come (TLS may hold more than the socket shows) */
			size_t got = 0;
			const struct ws_frame *m = NULL;
			int r = c_ws_recv(curl, msg + nmsg, sizeof msg - 1 - nmsg, &got, &m);
			if (r == CURLE_AGAIN)
				break;
			if (r || !m || (m->flags & WS_CLOSE)) {
				if (!ended && !quitting)
					say("err The line dropped");
				ended = 1;
				break;
			}
			nmsg += got;
			if (skipping) {   /* (the rest of a message longer than the buffer: read past) */
				nmsg = 0;
				skipping = m->bytesleft > 0;
				continue;
			}
			if (m->bytesleft > 0 && nmsg < sizeof msg - 1)
				continue;   /* (the rest of this message is still to come) */
			skipping = m->bytesleft > 0;   /* (the buffer is full: its start is what we read; a long call's last message) */
			if (m->flags & WS_TEXT)
				msg[nmsg] = 0, on_text((char *)msg);
			else if (m->flags & WS_BINARY)
				on_frame(msg, nmsg);
			nmsg = 0;
			if (ended)
				break;
		}
		if (ended)
			break;
		double t = now();
		if (!live && !probe && t >= ring_at) {   /* the ringback a caller hears (440 + 480 Hz, 2 s on, 4 off) */
			tone(440, 480, 2, 0.12);
			ring_at = t + 6;
		}
		if (live && !live_at)
			live_at = t;
		if (live)
			words_tick();
		if (t >= ping_at) {
			char b[64];
			snprintf(b, sizeof b, "{\"op\":\"ping\",\"t\":%.0f}", t * 1000);
			if (ws_send(b, strlen(b), WS_TEXT))
				break;
			ping_at = t + 2;
		}
		for (;;) {   /* the mic, 20 ms at a time */
			int16_t b[BLOCK];
			pthread_mutex_lock(&mu);
			int have = mic_len >= BLOCK;
			if (have)
				for (size_t k = 0; k < BLOCK; k++)
					b[k] = micq[mic_head], mic_head = (mic_head + 1) % MICQ, mic_len--;
			pthread_mutex_unlock(&mu);
			if (!have)
				break;
			double t0 = now();
			if (live && ws_send(b, sizeof b, WS_BINARY)) {
				say("err The line dropped");
				ended = 1;
				break;
			}
			if (live) {
				sent += BLOCK;
				if (now() - t0 > send_s)
					send_s = now() - t0;
			}
		}
		/* The mic gave less than the time that passed (the headset's link lost packets, and they are not made up):
		 * silence for the rest, or the model, a frame for a frame, says less than is played and the sound breaks. */
		if (live && live_at && !probe) {
			static const int16_t zero[BLOCK];
			pthread_mutex_lock(&mu);
			double behind = (now() - live_at) - (double)(sent + mic_len) / RATE;
			pthread_mutex_unlock(&mu);
			for (; behind > 0.12; behind -= (double)BLOCK / RATE)
				mic_push(zero, BLOCK), filled_s += (double)BLOCK / RATE;
		}
		if (probe && seconds > 0 && live_at && t - live_at > seconds)
			quitting = 1;
		if (!live && t - began > 300) {
			say("err The Studio didn't answer");
			break;
		}
	}
	if (nphrase)
		phrase_out(nphrase);
	if (curl && ws_fd >= 0 && !ended) {   /* hang up, with how the sound played; its last word, for a moment */
		char b[700];
		double live_s = live_at ? now() - live_at : 0;
		pthread_mutex_lock(&mu);
		snprintf(b, sizeof b, "{\"op\":\"hangup\",\"playback\":{\"device\":\"kindle\",\"rate\":%d,\"gaps\":%u,\"skipped_ms\":%.0f,\"squeezed_ms\":%.0f,"
			 "\"quiet_ms\":%.0f,\"buffer_ms\":%.0f,\"late\":%u,\"stall_ms\":%.0f,\"live_s\":%.1f,\"got_s\":%.1f,\"sent_s\":%.1f,\"filled_ms\":%.0f,"
			 "\"send_ms\":%.0f,\"rtt_ms\":%.0f,\"rtt_max_ms\":%.0f}}",
			 tx_rate, po.gaps, po.dropped_s * 1000, po.squeezed_s * 1000, po.quiet_s * 1000, po.lead * 1000, late, stall_s * 1000, live_s, got_s,
			 (double)sent / RATE, filled_s * 1000, send_s * 1000, rtt, rtt_max);
		pthread_mutex_unlock(&mu);
		if (!ws_send(b, strlen(b), WS_TEXT)) {
			double until = now() + 2;
			while (!ended && now() < until) {
				size_t got = 0;
				const struct ws_frame *m = NULL;
				int r = c_ws_recv(curl, msg, sizeof msg - 1, &got, &m);
				if (r == CURLE_AGAIN) {
					usleep(20000);
					continue;
				}
				if (r || !m || (m->flags & WS_CLOSE))
					break;
				if ((m->flags & WS_TEXT) && !m->bytesleft && !m->offset) {
					msg[got] = 0;
					if (strstr((char *)msg, "\"ended\""))
						ended = 1;
				}
			}
		}
	}
	char over[500];   /* (to stderr, and as a `note` line: call.c writes it in the app's log) */
	snprintf(over, sizeof over, "call over: %s; %.0f s live (%.1f s heard, %.1f sent, %.0f ms of it filled), %u gaps, %u late frames (the longest %.0f ms), "
		 "%.0f ms cut, %.0f shortened, %.0f of quiet skipped, a lead of %.0f ms, round trip %.0f ms (%.0f at most), a send %.0f ms at most",
		 why_ended[0] ? why_ended : "hung up here", live_at ? now() - live_at : 0, got_s, (double)sent / RATE, filled_s * 1000, po.gaps, late, stall_s * 1000,
		 po.dropped_s * 1000, po.squeezed_s * 1000, po.quiet_s * 1000, po.lead * 1000, rtt, rtt_max, send_s * 1000);
	note("%s", over);
	if (live_at)
		say("note %s", over);
	quitting = 1;
	if (curl)
		c_cleanup(curl);
	pthread_mutex_lock(&mu);
	pthread_cond_broadcast(&cv);
	pthread_mutex_unlock(&mu);
	if (probe) {
		uint8_t h[44];
		pthread_join(rx, NULL);
		sco_wav_header(h, RATE, out_n);
		if (lseek(out_fd, 0, SEEK_SET) == 0 && write(out_fd, h, 44) == 44)
			note("%s: %.1f s", probe_out, (double)out_n / RATE);
		close(out_fd);
	} else {
		pthread_join(tx, NULL);
		pthread_join(rx, NULL);
		sco_dict_finish(&dict_rec, 0, NULL);
		sco_close(sco_fd, addr);   /* (the end's beeps) */
	}
	say("ended");
	return 0;
}
