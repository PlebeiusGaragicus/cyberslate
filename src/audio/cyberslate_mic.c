/*
 * cyberslate_mic.c → cyberslate/bin/cyberslate-mic: a Bluetooth headset's microphone, recorded for Journal's voice memos
 * (slate's App.record, pyapp.c) and dictation (dictate.c).
 *
 *   cyberslate-mic record OUT.wav|@FD [MAX_S [COPY.wav|@FD2]]   the app's: lines out on stdout, `stop` (or EOF) on stdin
 *       ends it. The WAV is written as it records (live_*, below): at most 2 s of it lost to a power cut, nothing to
 *       wait for at Stop. With COPY: OUT as heard (levelled, not cleaned: for the transcriber), COPY cleaned (to listen to).
 *       out: `rec` (listening: the start's beep has played) · `level N` (0–100, the loudest of the last 0.25 s, four
 *            times a second) · `wave L B0 … B19` (with MIC_WAVE set, dictation's: how loud and the sound's twenty
 *            bands, 0–99, every 0.18 s: mic_wave.h) · `time S` (seconds recorded, once a second) · `done S` (OUT.wav whole) · `err TEXT`
 *            (nothing recorded)
 *       With MIC_STREAM and MIC_OFFRECORD (off_sync, below): "off the record" said stops the writing and the telling
 *       of words, the listening goes on; "on the record" said alone, a `pause` or `onrecord` on stdin brings them back.
 *       out: `off` · `cut MS` (the memo now ends there: what was said from "off the record" on is gone from it) · `on`.
 *       "Can you hear me" said alone is answered in the headset: the clip MIC_SAY_REC, or MIC_SAY_OFF when off the
 *       record (16 kHz WAVs).
 *   cyberslate-mic rec OUT.wav SECONDS [ADDR]   by hand (tools/hfp-lab.sh mic): the same, for SECONDS
 *   cyberslate-mic clean IN.wav OUT.wav   run noise suppression and levelling over an existing WAV
 *   cyberslate-mic live IN.wav OUT.wav [COPY.wav]   offline: a 16 kHz WAV through `record`'s processing, as if it came
 *       from the air; with MIC_STREAM at the speed it was spoken, its words streamed and told as `record` tells them
 *   cyberslate-mic raw OUT.raw SECONDS [HZ [SNAP]]   diagnostic (tools/hfp-lab.sh raw): the packets as the driver gives them
 *       (32 bytes each), no beeps; HZ > 0: a steady tone of that pitch goes to the headset meanwhile (its echo in the
 *       mic is a signal whose phase shows any slip between packets); SNAP: the driver keeps that many interrupts'
 *       SRAM (/proc/rossini_sco_snap)
 *
 * Needs our Bluetooth stack (cyberslate/btstack.sh: btmanagerd with cyberslate-hfp.so, /dev/rossini_sco) and the headset
 * connected over Hands-Free (the address: the last "conn 3" in /tmp/cyberslate/hfp.log). It suspends A2DP (the
 * headset sends nothing on SCO while a stream is started), opens SCO, beeps once the headset's microphone sends
 * (sco_session.c), records, beeps twice and closes SCO again (never left open: connsys would replay the last packets
 * as a loud buzz). The air is mSBC when the headset has it (16 kHz, a 7 kHz band: msbc.c) and CVSD otherwise (cvsd.c:
 * a 3.4 kHz band, kept at 16 kHz all the same: the players and the transcriber take either as it is).
 * The first 0.38 s go (the start beep comes back through the headset's mic; `rec`: 0.6 s); packets the chip marks bad
 * are concealed (the last good one again, fading); then the rumble comes out (a high-pass at ~150 Hz), the level goes
 * up (+36 dB at most: quiet headset mics like the OpenMove and Beats Studio Pro sit 30–40 dB below full scale),
 * RNNoise takes the hiss out (memo_clean.c, `record`'s 16 kHz only: brings noise between words from ~14 to ~35 dB
 * under speech) and the peak goes to -1 dBFS.
 * Lines go out with write() only (no stdio data symbols: the glibc helpers' rule, tools/build.sh).
 */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <poll.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdint.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <time.h>
#include <unistd.h>

#include "cvsd.h"
#include "sco_session.h"
#include "memo_clean.h"
#include "mic_wave.h"
#include "record_words.h"
#include "stt_ws.h"

#define SKIP_S 0.6
#define MAX_GAIN 63.1	/* +36 dB */

#define CHUNK 4096
static double skip_s = SKIP_S;   /* (`clean`: 0, the memo's start is already gone) */
static double peak_of(int fd, int rate, double *gain_out)   /* pass 1: the peak after the high-pass, past the skip */
{
	int16_t b[CHUNK];
	ssize_t r;
	double a = exp(-2 * M_PI * 150.0 / rate), x1 = 0, y1 = 0, peak = 1;
	long long n = 0, skip = (long long)(skip_s * rate);

	lseek(fd, 0, SEEK_SET);
	while ((r = read(fd, b, sizeof b)) > 0)
		for (ssize_t i = 0; i < r / 2; i++, n++) {
			y1 = a * (y1 + b[i] - x1);
			x1 = b[i];
			if (n > skip + rate / 20 && fabs(y1) > peak)
				peak = fabs(y1);
		}
	*gain_out = fmin(32767 * 0.5 / peak, MAX_GAIN);   /* (to -6 dBFS: room for what the cleaning does) */
	return (double)n;
}

static double finish(const char *tmp, const char *out, int rate)
{
	int in = open(tmp, O_RDONLY), mid = -1, o = -1;
	int16_t b[CHUNK], w[CHUNK + 1024], c[CHUNK + 1024];
	ssize_t r;
	double a = exp(-2 * M_PI * 150.0 / rate), x1 = 0, y1 = 0, gain, peak = 1, gain2;
	long long n = 0, k = 0, skip = (long long)(skip_s * rate);
	uint8_t h[44];
	char midp[1100], part[1100];
	/* (MIC_NO_CLEAN: dictation skips RNNoise, which takes ~1/3 of the recording's length and doesn't improve
	 * transcription) */
	MemoClean *mc = rate == 16000 && !getenv("MIC_NO_CLEAN") ? memo_clean_new() : NULL;

	if (in < 0)
		return -1;
	peak_of(in, rate, &gain);
	snprintf(midp, sizeof midp, "%s.mid", out);
	snprintf(part, sizeof part, "%s.part", out);
	mid = open(midp, O_RDWR | O_CREAT | O_TRUNC, 0644);
	if (mid < 0)
		goto bad;
	lseek(in, 0, SEEK_SET);
	while ((r = read(in, b, sizeof b)) > 0) {   /* pass 2: filtered, levelled, cleaned → MID; its peak */
		int m = 0;

		for (ssize_t i = 0; i < r / 2; i++, k++) {
			y1 = a * (y1 + b[i] - x1);
			x1 = b[i];
			if (k >= skip)
				w[m++] = (int16_t)lrint(fmax(-32767, fmin(32767, y1 * gain)));
		}
		int16_t *o2 = w;

		if (mc)   /* (into C: its output can run ahead of what it has read of W) */
			m = (int)memo_clean(mc, w, (size_t)m, c), o2 = c;
		for (int i = 0; i < m; i++)
			if (abs(o2[i]) > peak)
				peak = abs(o2[i]);
		if (m && write(mid, o2, (size_t)m * 2) != (ssize_t)m * 2)
			goto bad;
	}
	if (mc) {
		int m = (int)memo_clean_flush(mc, w);

		if (m && write(mid, w, (size_t)m * 2) != (ssize_t)m * 2)
			goto bad;
	}
	n = lseek(mid, 0, SEEK_CUR) / 2;
	if (n > k - skip && k > skip)
		n = k - skip;   /* (the flush's tail past the end: not written out) */
	gain2 = fmin(32767 * 0.89 / peak, 4.0);
	o = open(part, O_WRONLY | O_CREAT | O_TRUNC, 0644);
	if (o < 0)
		goto bad;
	sco_wav_header(h, rate, (uint32_t)n);
	if (write(o, h, 44) != 44)
		goto bad;
	lseek(mid, 0, SEEK_SET);
	for (long long left = n; left > 0 && (r = read(mid, b, sizeof b)) > 0;) {   /* pass 3: the peak to -1 dBFS */
		int m = (int)(r / 2 < left ? r / 2 : left);

		for (int i = 0; i < m; i++)
			b[i] = (int16_t)lrint(fmax(-32767, fmin(32767, b[i] * gain2)));
		if (write(o, b, (size_t)m * 2) != (ssize_t)m * 2)
			goto bad;
		left -= m;
	}
	close(in);
	close(mid);
	unlink(midp);
	memo_clean_free(mc);
	if (close(o) || rename(part, out))
		return -1;
	return (double)n / rate;
bad:
	close(in);
	if (mid >= 0)
		close(mid), unlink(midp);
	if (o >= 0)
		close(o), unlink(part);
	memo_clean_free(mc);
	return -1;
}

/* ---- live: what `record` writes as it records ----------------------------------------------------------------------
 * Each packet is processed and written as it arrives so Stop is instant and a power cut loses at most LV_SYNC_S (2 s):
 * 150 Hz high-pass, envelope-driven AGC with a soft limiter at -6 dBFS before RNNoise, RNNoise, and post-gain to
 * about -1 dBFS. The WAV header is updated and synced to disk every LV_SYNC_S seconds; Stop flushes and closes it. */
#define LV_TARGET 16384.0	/* the peak before the cleaning: -6 dBFS (room for what RNNoise does) */
#define LV_KNEE (0.85 * LV_TARGET)	/* soft-limiter knee before RNNoise; tanh bends smoothly toward LV_TARGET */
#define LV_HEAD (LV_TARGET - LV_KNEE)
#define LV_ENV_TARGET (0.20 * LV_TARGET)	/* ~30 ms envelope target for AGC: ignores brief earcup button clicks */
#define LV_ENV_ALPHA 0.00208116	/* 1 - exp(-1 / (0.030 * 16000)): 30 ms absolute envelope */
#define LV_ATTACK 0.99956817	/* 10^(-60 / (20 * 16000)): -60 dB/s gain reduction on sustained loud speech */
#define LV_POST 1.6		/* post-gain to about -1 dBFS (below 2x because RNNoise lifts some peaks) */
#define LV_RELEASE 1.00000720	/* 10^(1.0 / (20 * 16000)): +1.0 dB/s gain recovery */
#define LV_SYNC_S 2.0
/* With a copy: OUT gets the voice levelled but not cleaned (transcription is more accurate on uncleaned audio), and
 * the copy FD2 gets the same audio through RNNoise for listening, both at the same level. */
typedef struct {
	int fd, fd2;		/* the memo; its cleaned copy (-1: none: the memo itself is cleaned, unless MIC_NO_CLEAN) */
	MemoClean *mc;
	double a, x1, y1, env, gain, synced;
	long long in, skip, n, n2;	/* samples in (with the skipped start), the first kept, samples written (the copy's) */
	long long kept;		/* samples given to the files (the cleaner may still hold the last of them) */
	int mute;		/* off the record: levelled for whoever listens, written nowhere */
} Live;

static void wav_head(int fd, long long n, int final)
{
	uint8_t h[44];

	sco_wav_header(h, 16000, (uint32_t)n);
	if (pwrite(fd, h, 44, 0) != 44)
		dprintf(2, "cyberslate-mic: the header: %s\n", strerror(errno));
	if (final)
		fsync(fd);
	else
		fdatasync(fd);
}

static void live_head(Live *L, int final)	/* the headers say what is there; to the disk */
{
	wav_head(L->fd, L->n, final);
	if (L->fd2 >= 0)
		wav_head(L->fd2, L->n2, final);
	L->synced = sco_now();
}

static int live_init(Live *L, int fd, int fd2)
{
	*L = (Live){.fd = fd, .fd2 = fd2, .a = exp(-2 * M_PI * 150.0 / 16000), .gain = MAX_GAIN, .skip = (long long)(SKIP_S * 16000)};
	L->mc = getenv("MIC_NO_CLEAN") && fd2 < 0 ? NULL : memo_clean_new();   /* (dictation's: it wants its words soon) */
	if (ftruncate(fd, 0) || lseek(fd, 44, SEEK_SET) != 44)
		return -1;
	if (fd2 >= 0 && (ftruncate(fd2, 0) || lseek(fd2, 44, SEEK_SET) != 44))
		return -1;
	live_head(L, 0);
	return 0;
}

static int out_to(int fd, long long *n, const int16_t *s, size_t m, int16_t *scaled_out)	/* up to about -1 dBFS, written */
{
	int16_t o[SCO_RX_MAX * 16 + 1024];

	for (size_t i = 0; i < m; i++)
		o[i] = (int16_t)lrint(fmax(-32767, fmin(32767, s[i] * LV_POST)));
	if (scaled_out && m)
		memcpy(scaled_out, o, m * sizeof(int16_t));
	if (m && write(fd, o, m * 2) != (ssize_t)(m * 2))
		return -1;
	*n += (long long)m;
	return 0;
}

static int live_out(Live *L, const int16_t *s, size_t m, int16_t *scaled_out)	/* to the memo (or, with a copy, to the copy) */
{
	if (out_to(L->fd2 >= 0 ? L->fd2 : L->fd, L->fd2 >= 0 ? &L->n2 : &L->n, s, m, scaled_out) < 0)
		return -1;
	if (sco_now() - L->synced >= LV_SYNC_S)
		live_head(L, 0);
	return 0;
}

static int live_feed_ex(Live *L, const int16_t *pcm, size_t m, int16_t *lvl_out, size_t *lvl_n)
{
	int16_t w[SCO_RX_MAX * 16], c[SCO_RX_MAX * 16 + 480];
	size_t k = 0;

	if (lvl_n)
		*lvl_n = 0;
	for (size_t i = 0; i < m; i++) {
		L->y1 = L->a * (L->y1 + pcm[i] - L->x1);
		L->x1 = pcm[i];
		if (L->in++ < L->skip)	/* (the start beep, back through the headset's mic) */
			continue;
		/* Envelope-driven AGC (~30 ms) ignores brief earcup button clicks (2–10 ms) that would otherwise pull
		 * L->gain down for 10–15 s; sustained loud speech pulls gain down at -60 dB/s while the soft-knee limiter
		 * keeps instantaneous peaks (clicks, plosives) smoothly under LV_TARGET before RNNoise. */
		L->env += LV_ENV_ALPHA * (fabs(L->y1) - L->env);
		if (L->env * L->gain > LV_ENV_TARGET) {
			double want = LV_ENV_TARGET / L->env;

			L->gain = fmax(want, L->gain * LV_ATTACK);
		} else if (L->gain < MAX_GAIN)
			L->gain = fmin(MAX_GAIN, L->gain * LV_RELEASE);
		double v = L->y1 * L->gain, av = fabs(v);

		if (av > LV_KNEE)
			v = copysign(LV_KNEE + LV_HEAD * tanh((av - LV_KNEE) / LV_HEAD), v);
		w[k++] = (int16_t)lrint(v);
	}
	if (lvl_n)
		*lvl_n = k;
	if (L->mute) {
		for (size_t i = 0; lvl_out && i < k; i++)
			lvl_out[i] = (int16_t)lrint(fmax(-32767, fmin(32767, w[i] * LV_POST)));
		return 0;
	}
	L->kept += (long long)k;
	if (!L->mc)
		return live_out(L, w, k, lvl_out);
	if (L->fd2 >= 0 && out_to(L->fd, &L->n, w, k, lvl_out) < 0)   /* (with a copy: the memo as heard, the copy cleaned) */
		return -1;
	if (L->fd2 < 0 && lvl_out && k) {
		for (size_t i = 0; i < k; i++)
			lvl_out[i] = (int16_t)lrint(fmax(-32767, fmin(32767, w[i] * LV_POST)));
	}
	return live_out(L, c, memo_clean(L->mc, w, k, c), NULL);
}

static void live_discard(Live *L)	/* discarded recording: free cleaner and close fds immediately with no fsync */
{
	if (L->mc) {
		memo_clean_free(L->mc);
		L->mc = NULL;
	}
	close(L->fd);
	if (L->fd2 >= 0)
		close(L->fd2);
}

/* The memo ends at sample S: what was written after it is gone from both files, and what the cleaner still held of
 * it too (a new one: nothing of the old sound comes out into what is written next). */
static void live_cut(Live *L, long long s)
{
	if (s < 0)
		s = 0;
	if (s < L->n && !ftruncate(L->fd, (off_t)(44 + s * 2)) && lseek(L->fd, (off_t)(44 + s * 2), SEEK_SET) >= 0)
		L->n = s;
	if (L->fd2 >= 0) {
		static const int16_t zero[256];

		if (L->n < L->n2 && !ftruncate(L->fd2, (off_t)(44 + L->n * 2)) && lseek(L->fd2, (off_t)(44 + L->n * 2), SEEK_SET) >= 0)
			L->n2 = L->n;
		while (L->n2 < L->n) {	/* (the cleaner was behind: the copy as long as the memo all the same) */
			size_t m = (size_t)(L->n - L->n2 < 256 ? L->n - L->n2 : 256);

			if (write(L->fd2, zero, m * 2) != (ssize_t)(m * 2))
				break;
			L->n2 += (long long)m;
		}
	}
	if (L->mc) {
		memo_clean_free(L->mc);
		L->mc = memo_clean_new();
	}
	L->kept = L->n;
	live_head(L, 0);
}

static long long live_end(Live *L)	/* what RNNoise still holds (no further than what came in), the header, closed */
{
	if (L->mc) {
		int16_t c[1024];
		long long want = L->kept - (L->fd2 >= 0 ? L->n2 : L->n);
		size_t m = memo_clean_flush(L->mc, c);

		if (want > 0)
			live_out(L, c, (size_t)(want < (long long)m ? want : (long long)m), NULL);
		memo_clean_free(L->mc);
		L->mc = NULL;
	}
	live_head(L, 1);
	close(L->fd);
	if (L->fd2 >= 0)
		close(L->fd2);
	return L->n;
}

/* ---- thread-safe stdout writer & live streaming STT worker (MIC_STREAM=1) ------------------------------------------ */
static pthread_mutex_t out_mu = PTHREAD_MUTEX_INITIALIZER;

static int write_all_fd1(const char *s, size_t n)
{
	size_t off = 0;
	while (off < n) {
		ssize_t w = write(1, s + off, n - off);
		if (w < 0 && errno == EINTR)
			continue;
		if (w <= 0)
			return -1;
		off += (size_t)w;
	}
	return 0;
}

static int say_line(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
static int say_line(const char *fmt, ...)
{
	char b[4096];
	va_list ap;

	va_start(ap, fmt);
	int n = vsnprintf(b, sizeof b - 1, fmt, ap);
	va_end(ap);
	if (n < 0)
		return 0;
	if (n > (int)sizeof b - 2)
		n = sizeof b - 2;
	for (int i = 0; i < n; i++)
		if (b[i] == '\n' || b[i] == '\r')
			b[i] = ' ';
	b[n++] = '\n';
	pthread_mutex_lock(&out_mu);
	int r = write_all_fd1(b, (size_t)n);
	pthread_mutex_unlock(&out_mu);
	return r;
}

static int say_prefixed(const char *prefix, const char *body)
{
	size_t plen = prefix ? strlen(prefix) : 0;
	size_t blen = body ? strlen(body) : 0;
	char *buf = malloc(plen + blen + 1);
	if (!buf)
		return -1;
	if (plen)
		memcpy(buf, prefix, plen);
	for (size_t i = 0; i < blen; i++) {
		char c = body[i];
		buf[plen + i] = (c == '\n' || c == '\r') ? ' ' : c;
	}
	buf[plen + blen] = '\n';
	pthread_mutex_lock(&out_mu);
	int r = write_all_fd1(buf, plen + blen + 1);
	pthread_mutex_unlock(&out_mu);
	free(buf);
	return r;
}

#define MS_RING_CAP (16000u * 16u)   /* 16 s ring buffer absorbs TLS handshake and brief Wi-Fi jitter */

/* How an utterance ended: as ever (its final is told); at "off the record" (COMMIT_CUT: its final is told up to
 * those words, and where they began in the memo); or off the record itself (COMMIT_DROP: nothing of it is told). */
enum { COMMIT_TOLD, COMMIT_CUT, COMMIT_DROP };

typedef struct MicCommit {
	unsigned seq;
	long long start_ms, end_ms;
	int broken;
	int kind, cut_word;	/* COMMIT_CUT: the word where "off the record" began in the partial that said it */
	unsigned gen;		/* … and which stretch off the record it began */
	int16_t *pcm;
	size_t n;
	struct MicCommit *next;
} MicCommit;

typedef struct {
	int on;
	pthread_t thr;
	pthread_mutex_t mu;
	pthread_cond_t cv;
	char ws_url[320], api_key[300];
	unsigned seq;
	int16_t *ring;
	size_t rhead, rlen;
	int in_utt, utt_broken;
	long long utt_start_ms, utt_end_ms;
	MicCommit *cq_head, *cq_tail;
	volatile sig_atomic_t quit;
	/* Off the record (MIC_OFFRECORD; all under mu). The stream's thread hears the words and changes OFF; the
	 * recording loop reads what happened (off_sync) and does the rest: the files, the cues, the lines. */
	int offrec;		/* the words are acted on */
	int off;		/* off the record now: what is heard is neither written nor told */
	unsigned off_gen;	/* which stretch off the record (a cut belongs to one) */
	int asked_from;		/* this utterance's words up to the question last answered */
	int ev_off, ev_on, ev_ask, ev_cut;
	unsigned ev_cut_gen;
	long long ev_cut_ms;	/* where "off the record" began in the memo; -1: the final had no times */
	volatile sig_atomic_t ev_any;
} MicStream;

static volatile sig_atomic_t term;
static volatile sig_atomic_t stream_abort;

static void ring_push(MicStream *ms, const int16_t *pcm, size_t k)
{
	size_t tail = (ms->rhead + ms->rlen) % MS_RING_CAP;
	size_t first = MS_RING_CAP - tail;
	if (first > k)
		first = k;
	memcpy(ms->ring + tail, pcm, first * sizeof(int16_t));
	if (k > first)
		memcpy(ms->ring, pcm + first, (k - first) * sizeof(int16_t));
	ms->rlen += k;
}

static size_t ring_pop(MicStream *ms, int16_t *out, size_t max_n)
{
	size_t take = ms->rlen < max_n ? ms->rlen : max_n;
	if (!take)
		return 0;
	size_t first = MS_RING_CAP - ms->rhead;
	if (first > take)
		first = take;
	memcpy(out, ms->ring + ms->rhead, first * sizeof(int16_t));
	if (take > first)
		memcpy(out + first, ms->ring, (take - first) * sizeof(int16_t));
	ms->rhead = (ms->rhead + take) % MS_RING_CAP;
	ms->rlen -= take;
	return take;
}

static void stream_commit_as(MicStream *ms, int kind, int cut_word)
{
	if (!ms->in_utt)
		return;
	MicCommit *mc = calloc(1, sizeof *mc);
	if (mc) {
		mc->seq = ms->seq;
		mc->start_ms = ms->utt_start_ms;
		mc->end_ms = ms->utt_end_ms;
		mc->broken = ms->utt_broken;
		mc->kind = kind, mc->cut_word = cut_word, mc->gen = ms->off_gen;
		/* (only an utterance told whole sends what the ring still holds: at "off the record" the transcriber has
		 * those words already, and what was said after them isn't sent to be transcribed with them) */
		if (kind == COMMIT_TOLD && !ms->utt_broken && ms->rlen > 0 && ms->ring) {
			mc->pcm = malloc(ms->rlen * sizeof(int16_t));
			if (mc->pcm)
				mc->n = ring_pop(ms, mc->pcm, ms->rlen);
			else
				mc->broken = 1;
		}
		if (ms->cq_tail)
			ms->cq_tail->next = mc;
		else
			ms->cq_head = mc;
		ms->cq_tail = mc;
	}
	ms->rhead = 0;
	ms->rlen = 0;
	ms->in_utt = 0;
	ms->utt_broken = 0;
	ms->seq++;
	pthread_cond_broadcast(&ms->cv);
}

static void stream_commit_locked(MicStream *ms) { stream_commit_as(ms, ms->off ? COMMIT_DROP : COMMIT_TOLD, 0); }

/* The utterance can't be streamed any more (the link, a full ring). On the record it is marked broken, and its words
 * come after Stop from the memo. Off the record there is no memo: it is let go, and the next sound begins another, so
 * "on the record" is heard again once the link is back. */
static void stream_break_locked(MicStream *ms)
{
	if (ms->off) {
		stream_commit_as(ms, COMMIT_DROP, 0);
		return;
	}
	ms->utt_broken = 1;
	ms->rhead = 0;
	ms->rlen = 0;
}

static void stream_break(MicStream *ms, unsigned seq)
{
	pthread_mutex_lock(&ms->mu);
	if (ms->seq == seq && ms->in_utt)
		stream_break_locked(ms);
	pthread_mutex_unlock(&ms->mu);
}

static void stream_feed(MicStream *ms, const int16_t *pcm, size_t k, long long start_ms, long long end_ms)
{
	if (!ms->on || !k)
		return;
	pthread_mutex_lock(&ms->mu);
	if (!ms->in_utt) {
		ms->in_utt = 1;
		ms->utt_broken = 0;
		ms->utt_start_ms = start_ms;
		ms->rhead = 0;
		ms->rlen = 0;
		ms->asked_from = 0;
	}
	ms->utt_end_ms = end_ms;
	if (!ms->utt_broken && ms->ring) {
		if (ms->rlen + k > MS_RING_CAP) {
			stream_break_locked(ms);
			pthread_cond_broadcast(&ms->cv);
		} else {
			ring_push(ms, pcm, k);
			if (ms->rlen >= 1600)
				pthread_cond_broadcast(&ms->cv);
		}
	}
	pthread_mutex_unlock(&ms->mu);
}

static int stream_flush(MicStream *ms)
{
	if (!ms->on)
		return 0;
	pthread_mutex_lock(&ms->mu);
	int had = ms->in_utt;
	stream_commit_locked(ms);
	pthread_mutex_unlock(&ms->mu);
	return had;
}

/* A partial of utterance SEQ says TEXT so far (SETTLED: the speaker has paused, none of it is provisional). Returns
 * 0 when it is told as ever, 1 when it must not be: it is off the record, or its utterance is over; 2: it says "off
 * the record" (not told either: that utterance has just ended, and its final will be told up to those words). */
static int stream_words(MicStream *ms, unsigned seq, const char *text, int settled)
{
	int quiet = 0, w;

	if (!ms->offrec)
		return 0;
	pthread_mutex_lock(&ms->mu);
	if (ms->seq != seq || !ms->in_utt) {
		quiet = 1;
	} else if (ms->off) {
		int cmd = settled ? rw_said_alone(text, 0) : RW_NONE;

		quiet = 1;
		if (cmd == RW_ON)
			ms->off = 0, ms->ev_on = 1;
		else if (cmd == RW_ASK)
			ms->ev_ask = 1;
		if (settled)	/* (a pause: what was said is let go, so no stretch's words pile up at the transcriber) */
			stream_commit_as(ms, COMMIT_DROP, 0);
	} else if ((w = rw_off_at(text)) >= 0) {
		quiet = 2;
		ms->off = 1, ms->off_gen++, ms->ev_off = 1;
		stream_commit_as(ms, COMMIT_CUT, w);
	} else if (settled && rw_said_alone(text, ms->asked_from) == RW_ASK) {
		ms->ev_ask = 1;
		ms->asked_from = rw_count(text);
	}
	if (ms->ev_off || ms->ev_on || ms->ev_ask)
		ms->ev_any = 1;
	pthread_mutex_unlock(&ms->mu);
	return quiet;
}

#define OFF_BACK_MS 3000   /* "off the record" began at most this long before it was heard (when no final says when) */
#define OFF_QUIET_S 2.5    /* a partial that is still the last one after this long: the speaker has paused */

/* The utterance that ended at "off the record" (MC) is over: TXT, its final's words (or the last partial's when no
 * final came; NULL: none), is told up to those words, and the recording loop where they began in the memo (JSON: the
 * final with its words' times, or NULL). */
static void stream_cut_told(MicStream *ms, const MicCommit *mc, char *txt, const char *json)
{
	long long at = json ? rw_off_ms(json) : -1, cut_ms = at >= 0 ? mc->start_ms + at : -1;

	say_line("stream_miss");	/* (its words come without their times: the memo is asked for them after Stop) */
	if (txt) {
		int w = rw_off_at(txt);
		size_t n = rw_offset(txt, w >= 0 ? w : mc->cut_word);

		while (n > 0 && strchr(" ,;:-", txt[n - 1]))
			n--;
		txt[n] = 0;
	}
	if (txt && txt[0]) {
		long long end = cut_ms >= 0 ? cut_ms : mc->end_ms - OFF_BACK_MS;
		char fp[64];

		snprintf(fp, sizeof fp, "final %lld %lld ", mc->start_ms, end > mc->start_ms ? end : mc->start_ms);
		say_prefixed(fp, txt);
	}
	pthread_mutex_lock(&ms->mu);
	ms->ev_cut = 1, ms->ev_cut_gen = mc->gen, ms->ev_cut_ms = cut_ms, ms->ev_any = 1;
	pthread_mutex_unlock(&ms->mu);
}

static void *stream_main(void *arg)
{
	MicStream *ms = arg;
	SttWs ws = {.fd = -1};
	char *last_partial = NULL;
	/* The transcriber calls a pause by a partial with no provisional words. A last word it revised at the pause stays
	 * provisional until more is said, so a partial that is still the last one OFF_QUIET_S later is a pause too. */
	char *held = NULL;	/* the last partial's words, while they wait to be called a pause */
	unsigned held_seq = 0;
	double held_at = 0;

	/* Pre-warm the WebSocket connection so TLS overlaps with mic startup or PTT idle. */
	if (!stream_abort && !ms->quit)
		stt_ws_open_ex(&ws, ms->ws_url, ms->api_key, "cyberslate-mic", &ms->quit);

	for (;;) {
		if (stream_abort)
			break;
		pthread_mutex_lock(&ms->mu);
		MicCommit *mc = ms->cq_head;
		if (mc) {
			ms->cq_head = mc->next;
			if (!ms->cq_head)
				ms->cq_tail = NULL;
		}
		int quit = ms->quit;
		unsigned cur_seq = ms->seq;
		int active = !mc && ms->in_utt && !ms->utt_broken;
		int has_audio = active && ms->rlen >= 1600;
		if (!mc && !active && !quit) {
			struct timespec ts;
			clock_gettime(CLOCK_REALTIME, &ts);
			ts.tv_nsec += 200000000;
			if (ts.tv_nsec >= 1000000000)
				ts.tv_sec++, ts.tv_nsec -= 1000000000;
			pthread_cond_timedwait(&ms->cv, &ms->mu, &ts);
			pthread_mutex_unlock(&ms->mu);
			if (ws.curl && !stream_abort) {
				if (sco_now() - ws.ping_at >= 20.0) {
					if (stt_ws_send(&ws, "{\"type\":\"ping\"}", 15, STT_WS_TEXT, &stream_abort) != 0)
						stt_ws_close(&ws);
					else
						ws.ping_at = sco_now();
				}
				if (ws.curl && (stt_ws_recv_dyn(&ws, 0, &stream_abort) < 0 || stt_ws_stalled(&ws, STT_WS_STALL_S)))
					stt_ws_close(&ws);
			}
			continue;
		}
		pthread_mutex_unlock(&ms->mu);

		if (mc) {
			if (stream_abort) {
				free(mc->pcm);
				free(mc);
				break;
			}
			if (mc->broken || mc->kind == COMMIT_DROP) {
				if (mc->kind == COMMIT_TOLD)
					say_line("stream_miss");
				if (mc->kind == COMMIT_CUT)
					stream_cut_told(ms, mc, NULL, NULL);
				if (ws.curl && ws.seq == mc->seq) {
					stt_ws_send(&ws, "{\"type\":\"cancel\"}", 17, STT_WS_TEXT, &stream_abort);
					ws.seq = 0;
					ws.sent = 0;
				}
				free(last_partial);
				last_partial = NULL;
				free(mc->pcm);
				free(mc);
				continue;
			}
			if (!ws.curl && !stream_abort && !ms->quit)
				stt_ws_open_ex(&ws, ms->ws_url, ms->api_key, "cyberslate-mic", &ms->quit);
			int got_final = 0;
			if (ws.curl && !stream_abort) {
				int ok = 1;
				if (ws.seq != mc->seq) {
					char st[96];
					snprintf(st, sizeof st, "{\"type\":\"start\",\"rate\":16000,\"seq\":%u}", mc->seq);
					ok = stt_ws_send(&ws, st, strlen(st), STT_WS_TEXT, &stream_abort) == 0;
					ws.seq = mc->seq;
					ws.sent = 0;
					free(last_partial);
					last_partial = NULL;
				}
				size_t off = 0;
				while (ok && off < mc->n && !stream_abort) {
					size_t take = mc->n - off;
					if (take > 3200)
						take = 3200;
					if (stt_ws_send(&ws, mc->pcm + off, take * sizeof(int16_t), STT_WS_BINARY, &stream_abort) != 0)
						ok = 0;
					else
						off += take, ws.sent += take;
				}
				if (ok && !stream_abort) {
					char cm[96];
					snprintf(cm, sizeof cm, "{\"type\":\"commit\",\"seq\":%u}", mc->seq);
					ok = stt_ws_send(&ws, cm, strlen(cm), STT_WS_TEXT, &stream_abort) == 0;
				}
				if (ok && !stream_abort) {
					double dl = sco_now() + 15.0;
					while (sco_now() < dl && !stream_abort) {
						char typ[24];
						unsigned mseq = 0;
						int has_sents = 0;
						int rr = stt_ws_recv_dyn(&ws, 150, &stream_abort);
						if (rr < 0 || (rr == 0 && stt_ws_stalled(&ws, STT_WS_STALL_S))) {
							ok = 0;
							break;
						}
						if (rr == 0)
							continue;
						char *txt = stt_ws_parse_ex(ws.rbuf, typ, sizeof typ, &mseq, &has_sents);
						if (!strcmp(typ, "final") && (mseq == 0 || mseq == mc->seq) && mc->kind == COMMIT_CUT) {
							stream_cut_told(ms, mc, txt, has_sents ? ws.rbuf : NULL);
							free(txt);
							got_final = 1;
							break;
						}
						if (!strcmp(typ, "final") && (mseq == 0 || mseq == mc->seq)) {
							if (has_sents && ws.rbuf) {
								char wp[48];
								snprintf(wp, sizeof wp, "final_words %lld ", mc->start_ms);
								say_prefixed(wp, ws.rbuf);
							}
							{
								char fp[64];
								snprintf(fp, sizeof fp, "final %lld %lld ", mc->start_ms, mc->end_ms);
								say_prefixed(fp, (txt && txt[0]) ? txt : "");
							}
							free(txt);
							got_final = 1;
							break;
						}
						if (!strcmp(typ, "partial") && (mseq == 0 || mseq == mc->seq) && txt && txt[0]) {
							free(last_partial);
							last_partial = txt;
						} else {
							free(txt);
						}
						if (!strcmp(typ, "error") && (mseq == 0 || mseq == mc->seq)) {
							ok = 0;
							break;
						}
					}
				}
				if (!ok)
					stt_ws_close(&ws);
				else
					ws.seq = 0, ws.sent = 0;
			}
			if (!got_final && !stream_abort && mc->kind == COMMIT_CUT) {
				stream_cut_told(ms, mc, last_partial, NULL);
			} else if (!got_final && !stream_abort) {
				say_line("stream_miss");
				if (last_partial && last_partial[0]) {
					char fp[64];
					snprintf(fp, sizeof fp, "final %lld %lld ", mc->start_ms, mc->end_ms);
					say_prefixed(fp, last_partial);
				}
			}
			free(last_partial);
			last_partial = NULL;
			free(mc->pcm);
			free(mc);
			continue;
		}
		if (quit)
			break;
		if (held && (held_seq != cur_seq || !active)) {
			free(held);
			held = NULL;
		}
		if (active) {
			if (!ws.curl) {
				if (stt_ws_open_ex(&ws, ms->ws_url, ms->api_key, "cyberslate-mic", &ms->quit) != 0) {
					usleep(120000);
					continue;
				}
			}
			if (held && sco_now() - held_at >= OFF_QUIET_S) {
				stream_words(ms, cur_seq, held, 1);
				free(held);
				held = NULL;
			}
			if (ws.seq != cur_seq) {
				char st[96];
				snprintf(st, sizeof st, "{\"type\":\"start\",\"rate\":16000,\"seq\":%u}", cur_seq);
				if (stt_ws_send(&ws, st, strlen(st), STT_WS_TEXT, &stream_abort) != 0) {
					stt_ws_close(&ws);
					continue;
				}
				ws.seq = cur_seq;
				ws.sent = 0;
				free(last_partial);
				last_partial = NULL;
			}
			if (has_audio) {
				int16_t snap[4800];
				size_t snap_n = 0;
				pthread_mutex_lock(&ms->mu);
				if (ms->seq == cur_seq && ms->in_utt && !ms->utt_broken && ms->rlen >= 1600)
					snap_n = ring_pop(ms, snap, 4800);
				pthread_mutex_unlock(&ms->mu);
				if (snap_n > 0) {
					if (stt_ws_send(&ws, snap, snap_n * sizeof(int16_t), STT_WS_BINARY, &stream_abort) != 0) {
						stt_ws_close(&ws);
						stream_break(ms, cur_seq);
						continue;
					}
					ws.sent += snap_n;
				}
			}
			if (ws.curl && stt_ws_stalled(&ws, STT_WS_STALL_S)) {
				int had_sent = ws.sent > 0;
				stt_ws_close(&ws);
				if (had_sent) {
					stream_break(ms, cur_seq);
				}
				continue;
			}
			for (int k = 0; k < 4 && !stream_abort; k++) {
				char typ[24];
				unsigned mseq = 0;
				int rr = stt_ws_recv_dyn(&ws, k == 0 ? 40 : 0, &stream_abort);
				if (rr < 0) {
					int had_sent = ws.sent > 0;
					stt_ws_close(&ws);
					if (had_sent) {
						stream_break(ms, cur_seq);
					}
					break;
				}
				if (rr == 0)
					break;
				char *txt = stt_ws_parse_ex(ws.rbuf, typ, sizeof typ, &mseq, NULL);
				if (!strcmp(typ, "partial") && (mseq == 0 || mseq == cur_seq) && txt && txt[0]) {
					char *lk = NULL, *tl = NULL;
					int split = stt_ws_parse_split(ws.rbuf, &lk, &tl);
					int settled = split && !(tl && tl[0]);
					int quiet = stream_words(ms, cur_seq, txt, settled);

					free(held);
					held = ms->offrec && !settled && quiet != 2 ? strdup(txt) : NULL;
					held_seq = cur_seq, held_at = sco_now();
					free(last_partial);
					last_partial = txt;
					if (quiet == 1) {	/* (off the record: not kept either) */
						free(last_partial);
						last_partial = NULL;
					} else if (quiet) {
						/* (kept: the stand-in for the final of the utterance it ended) */
					} else if (split && tl && tl[0]) {
						size_t ll = lk ? strlen(lk) : 0, tl_len = strlen(tl);
						char *comb = malloc(ll + tl_len + 2);
						if (comb) {
							if (ll)
								memcpy(comb, lk, ll);
							comb[ll] = '\t';
							memcpy(comb + ll + 1, tl, tl_len + 1);
							say_prefixed("partial ", comb);
							free(comb);
						} else {
							say_prefixed("partial ", last_partial);
						}
					} else {
						say_prefixed("partial ", last_partial);
					}
					free(lk);
					free(tl);
					if (quiet == 2)	/* (that utterance is over: its final is next) */
						break;
				} else {
					free(txt);
				}
			}
		}
	}
	free(last_partial);
	free(held);
	if (ws.curl) {
		if (!stream_abort)
			stt_ws_send(&ws, "{\"type\":\"close\"}", 16, STT_WS_TEXT, &stream_abort);
		stt_ws_close(&ws);
	}
	return NULL;
}

static void stream_start(MicStream *ms)
{
	memset(ms, 0, sizeof *ms);
	stream_abort = 0;
	if (!getenv("MIC_STREAM"))
		return;
	if (stt_ws_config(ms->ws_url, sizeof ms->ws_url, ms->api_key, sizeof ms->api_key) != 0)
		return;
	ms->ring = malloc(MS_RING_CAP * sizeof(int16_t));
	if (!ms->ring)
		return;
	pthread_mutex_init(&ms->mu, NULL);
	pthread_cond_init(&ms->cv, NULL);
	ms->seq = 1;
	ms->on = 1;
	ms->offrec = getenv("MIC_OFFRECORD") != NULL;
	if (pthread_create(&ms->thr, NULL, stream_main, ms) != 0) {
		ms->on = 0;
		ms->offrec = 0;
		free(ms->ring);
		ms->ring = NULL;
	}
}

static void stream_stop(MicStream *ms, int discard)
{
	if (!ms->on)
		return;
	pthread_mutex_lock(&ms->mu);
	if (discard) {
		stream_abort = 1;
		ms->in_utt = 0;
		ms->rhead = ms->rlen = 0;
		while (ms->cq_head) {
			MicCommit *mc = ms->cq_head;
			ms->cq_head = mc->next;
			free(mc->pcm);
			free(mc);
		}
		ms->cq_tail = NULL;
	} else {
		stream_commit_locked(ms);
	}
	ms->quit = 1;
	pthread_cond_broadcast(&ms->cv);
	pthread_mutex_unlock(&ms->mu);
	pthread_join(ms->thr, NULL);
	free(ms->ring);
	ms->ring = NULL;
	while (ms->cq_head) {
		MicCommit *mc = ms->cq_head;
		ms->cq_head = mc->next;
		free(mc->pcm);
		free(mc);
	}
	ms->cq_tail = NULL;
	ms->in_utt = 0;
	ms->on = 0;	/* (its lock stays: off_sync reads what the thread found last) */
}

/* ---- off the record ------------------------------------------------------------------------------------------------
 * "Off the record" said (the stream's thread hears it in a partial, about a second later): from where those words
 * began, nothing is kept. The memo is cut back to there (by the final's word times; OFF_BACK_MS before it was heard
 * when there are none), the microphone's sound goes on to the transcriber and nowhere else, and none of its words are
 * told. "On the record" said alone as a sentence, a `pause` or `onrecord` ends it: the memo goes on from the cut, so
 * its times are the memo's own and nothing in it says how long the gap was (the app keeps that).
 * The lines: `off`, then (the final up to those words, if any, and) `cut MS`, the memo's length after the cut, then `on`.
 * A link that fails off the record leaves it off the record: nothing is written until one of those three. */
typedef struct {
	int off;		/* off the record: the memo isn't written */
	int cut_wait;		/* … and where it ends isn't known yet */
	unsigned gen;		/* which stretch (MicStream.off_gen) */
	long long heard_n;	/* the memo's length when "off the record" was heard: the words began before it */
	long long utt_n;	/* … and where the utterance they are in began: never cut before it */
} OffRec;

enum { OFF_WENT = 1, OFF_BACK = 2, OFF_ASKED = 4 };

static void off_cut(OffRec *o, Live *L, long long ms)	/* MS -1: not known */
{
	long long s = ms >= 0 ? ms * 16 : o->heard_n - OFF_BACK_MS * 16;

	if (s > o->heard_n)
		s = o->heard_n;
	if (s < o->utt_n)
		s = o->utt_n;
	live_cut(L, s);
	o->cut_wait = 0;
	say_line("cut %lld", L->n / 16);
}

/* What the stream found since the last call, done: the memo cut, the lines said. END: off the record ends here, if it
 * is on (a pause, a tap, the recording's end). Returns OFF_WENT | OFF_BACK | OFF_ASKED: what the caller plays. */
static int off_sync(OffRec *o, MicStream *ms, Live *L, int end)
{
	int went, back, asked, cut, did = 0;
	unsigned gen, cut_gen;
	long long cut_ms;

	if (!ms->offrec || (!end && !ms->ev_any))
		return 0;
	pthread_mutex_lock(&ms->mu);
	went = ms->ev_off, back = ms->ev_on, asked = ms->ev_ask, cut = ms->ev_cut, cut_gen = ms->ev_cut_gen, cut_ms = ms->ev_cut_ms;
	ms->ev_off = ms->ev_on = ms->ev_ask = ms->ev_cut = 0;
	ms->ev_any = 0;
	if (end && ms->off) {
		ms->off = 0;
		stream_commit_as(ms, COMMIT_DROP, 0);
		back = 1;
	}
	gen = ms->off_gen;
	pthread_mutex_unlock(&ms->mu);
	if (went) {
		o->off = 1, o->cut_wait = 1, o->gen = gen, o->heard_n = L->n;
		L->mute = 1;
		say_line("off");
		did |= OFF_WENT;
	}
	if (cut && o->cut_wait && cut_gen == o->gen)
		off_cut(o, L, cut_ms);
	if (back && o->off) {
		if (o->cut_wait)	/* (the final hasn't said where: nothing may be written before the cut is made) */
			off_cut(o, L, -1);
		o->off = 0;
		L->mute = 0;
		o->utt_n = L->n;
		say_line("on");
		did |= OFF_BACK;
	}
	if (asked)
		did |= OFF_ASKED;
	return did;
}

/* ---- record: the app's ------------------------------------------------------------------------------------------ */
/* OUT is a path, or @N: a file the caller opened (rossini: in the app's folder, walked with no symlink followed) and
 * left open as fd N. SIGTERM (the app gone, a deploy) or the headset going quiet end it as Stop does: what was
 * recorded is kept. Killed outright, the file has all but its last 2 s, and cyberslate-hfp.so closes the call audio
 * within 6 s (its sco_watch) */
static void on_term(int sig) { (void)sig; term = 1; stream_abort = 1; sco_abort = 1; }

/* ---- PTT cue chime over SCO TX: two short notes (rising C5->G5 on resume/PTT down, falling G5->C5 on pause/lift),
 * matching cyberslate-call's push-to-talk audio cue so muscle memory is identical across Journal and Assistant. ---- */
#define MIC_CUE_CAP 8192
static void mic_tone_push(int16_t *q, size_t head, size_t *len, int rate, double hz, int ms, double amp)
{
	int n = rate * ms / 1000, fade = rate * 5 / 1000;
	if (fade < 1)
		fade = 1;
	for (int i = 0; i < n && *len < MIC_CUE_CAP; i++) {
		double s = 0.0;
		if (hz > 0.0) {
			double e = i < fade ? (double)i / fade : (n - 1 - i) < fade ? (double)(n - 1 - i) / fade : 1.0;
			s = amp * e * sin(2.0 * M_PI * hz * i / rate);
		}
		q[(head + (*len)++) % MIC_CUE_CAP] = (int16_t)lrint(s);
	}
}

static void mic_cue_enqueue(int16_t *q, size_t head, size_t *len, int up)
{
	static const double HZ[2] = {523.25, 783.99};
	static const int MS[2] = {70, 90};
	int rate = sco_tx_rate();
	size_t per = (size_t)sco_tx_samples();
	for (int k = 0; k < 2; k++) {
		mic_tone_push(q, head, len, rate, HZ[up ? k : 1 - k], MS[k], 7000.0);
		mic_tone_push(q, head, len, rate, 0.0, 20, 0.0);
	}
	while (*len % per && *len < MIC_CUE_CAP)
		q[(head + (*len)++) % MIC_CUE_CAP] = 0;
}

/* Off the record's cues, three notes where push-to-talk's are two: G5 E5 C5 going off, C5 E5 G5 coming back; and
 * the same note twice for "I hear you" when there is no clip to say it. */
enum { CUE_OFF, CUE_ON, CUE_HERE };
static void mic_cue_record(int16_t *q, size_t head, size_t *len, int cue)
{
	static const double HZ[3][3] = {{783.99, 659.25, 523.25}, {523.25, 659.25, 783.99}, {659.25, 659.25, 0}};
	int rate = sco_tx_rate();
	size_t per = (size_t)sco_tx_samples();
	for (int k = 0; k < 3 && HZ[cue][k] > 0; k++) {
		mic_tone_push(q, head, len, rate, HZ[cue][k], 80, 7000.0);
		mic_tone_push(q, head, len, rate, 0.0, 25, 0.0);
	}
	while (*len % per && *len < MIC_CUE_CAP)
		q[(head + (*len)++) % MIC_CUE_CAP] = 0;
}

/* A few words to say in the headset: a 16 kHz mono 16-bit WAV of ours (a 44-byte header), at most CLIP_MAX_S of it. */
#define CLIP_MAX_S 8
typedef struct {
	int16_t *pcm;
	size_t n;
} Clip;
static Clip clip_load(const char *path)
{
	Clip c = {NULL, 0};
	uint8_t h[44];
	int f = path && path[0] ? open(path, O_RDONLY) : -1;

	if (f < 0)
		return c;
	if (read(f, h, 44) == 44 && !memcmp(h, "RIFF", 4) && !memcmp(h + 36, "data", 4) && h[22] == 1 && h[34] == 16 &&
	    (h[24] | h[25] << 8 | h[26] << 16) == 16000 && (c.pcm = malloc(CLIP_MAX_S * 16000 * sizeof(int16_t))) != NULL) {
		ssize_t r, got = 0;

		while (got < CLIP_MAX_S * 16000 * 2 && (r = read(f, (char *)c.pcm + got, (size_t)(CLIP_MAX_S * 16000 * 2 - got))) > 0)
			got += r;
		c.n = (size_t)got / 2;
	}
	close(f);
	return c;
}

static void stream_note(MicStream *ms, Live *L, const int16_t *lvl, size_t lk)	/* what was just levelled, to the stream */
{
	if (ms->on && lk > 0) {
		long long end_ms = (long long)(L->n * 1000 / 16000);
		long long start_ms = L->n > (long long)lk ? (long long)((L->n - (long long)lk) * 1000 / 16000) : 0;

		stream_feed(ms, lvl, lk, start_ms, end_ms);
	}
}

static int record(const char *out, double max_s, const char *copy)
{
	char addr[18], inbuf[256];
	size_t inlen = 0;
	const char *why = NULL;
	int fd, t = out[0] == '@' ? atoi(out + 1) : open(out, O_RDWR | O_CREAT | O_TRUNC, 0644), stop = 0, discard = 0, sent = 0, peak = 0;
	int t2 = !copy ? -1 : copy[0] == '@' ? atoi(copy + 1) : open(copy, O_RDWR | O_CREAT | O_TRUNC, 0644);
	ScoRx rx;
	ScoTx tx;
	Live L;
	MicStream ms;
	double t0, last_level = 0, last_time = 0, last_wave = 0, last_ppos = 0;
	MicWave wave;
	int waves = getenv("MIC_WAVE") != NULL;
	int paused = getenv("MIC_PAUSED") != NULL && strcmp(getenv("MIC_PAUSED"), "0") != 0;
	int play_active = 0, play_tail = 0;
	long long play_sample = 0, play_end = 0;
	int16_t cue_q[MIC_CUE_CAP];
	size_t cue_head = 0, cue_len = 0;
	int cue_tail = 0, cue_is_pip = 0;
	unsigned long packets = 0, valid = 0;
	long long n;
	OffRec off = {0};
	Clip say_rec = clip_load(getenv("MIC_SAY_REC")), say_off = clip_load(getenv("MIC_SAY_OFF"));
	const Clip *saying = NULL;	/* the clip being said in the headset ("I'm here") */
	size_t say_pos = 0;
	int did;

	{
		struct sigaction sa = {.sa_handler = on_term};	/* (no SA_RESTART: poll and read come back) */

		sigaction(SIGTERM, &sa, NULL);
		signal(SIGPIPE, SIG_IGN);	/* (the app's end of the pipe closes just before its SIGTERM) */
	}
	if (t < 0 || (copy && t2 < 0) || live_init(&L, t, t2) < 0) {
		say_line("err the memo couldn't be written (%s)", strerror(errno));
		return 1;
	}
	/* Silent warmup when starting paused (no misleading "talk now" chime); rising C5->G5 when recording starts immediately. */
	fd = paused ? sco_open_warm(addr, NULL) : sco_open(addr, NULL);
	/* the beep back through the headset's mic */
	if (fd >= 0)
		L.skip = (long long)(sco_skip_s * 16000);
	if (fd < 0 || term) {
		if (fd >= 0)
			sco_close_quiet(fd, addr);
		live_end(&L);
		if (out[0] != '@')
			unlink(out);
		if (copy && copy[0] != '@')
			unlink(copy);
		return 1;	/* (sco_open said why) */
	}
	sco_rx_init(&rx);
	sco_tx_init(&tx);
	mic_wave_init(&wave);
	stream_start(&ms);
	say_line("rec");
	if (ms.on)
		say_line("stream_on");
	if (paused)
		say_line("paused");
	t0 = sco_now();
	while (!stop && !term && (max_s <= 0 || sco_now() - t0 < max_s)) {
		int want_tx = cue_len > 0 || cue_tail > 0 || play_active || play_tail > 0 || saying;
		struct pollfd p[2] = {{fd, POLLIN | (want_tx ? POLLOUT : 0), 0}, {0, POLLIN, 0}};

		if (poll(p, 2, 1500) <= 0) {
			if (!term)
				why = "the headset stopped sending";
			break;
		}
		if ((did = off_sync(&off, &ms, &L, 0)) != 0) {
			const Clip *c = off.off ? &say_off : &say_rec;

			if (did & (OFF_WENT | OFF_BACK)) {
				cue_head = cue_len = 0, cue_tail = 0, cue_is_pip = 0;
				sco_tx_init(&tx);
				mic_cue_record(cue_q, cue_head, &cue_len, off.off ? CUE_OFF : CUE_ON);
			}
			if ((did & OFF_ASKED) && !paused && !saying && !cue_len) {	/* ("can you hear me": yes, and what it does) */
				sco_tx_init(&tx);
				if (c->n)
					saying = c, say_pos = 0;
				else
					cue_head = 0, cue_tail = 0, cue_is_pip = 0, mic_cue_record(cue_q, cue_head, &cue_len, CUE_HERE);
			}
		}
		if (p[1].revents) {	/* stdin commands: `pause`, `resume`, `play MS`, `play_stop`, `stop`, `sent`, `abort`, or EOF */
			ssize_t r = read(0, inbuf + inlen, sizeof inbuf - 1 - inlen);

			if (r <= 0) {
				stop = 1;
			} else {
				inlen += (size_t)r;
				inbuf[inlen] = 0;
				char *nl;
				while ((nl = strchr(inbuf, '\n')) != NULL) {
					*nl = 0;
					if (nl > inbuf && nl[-1] == '\r')
						nl[-1] = 0;
					if (!strcmp(inbuf, "stop") || !strcmp(inbuf, "abort") || !strcmp(inbuf, "sent")) {
						if (play_active) {
							play_active = 0;
							play_tail = 0;
							say_line("play_done");
						}
						if (!strcmp(inbuf, "abort")) {
							discard = 1;
							stream_abort = 1;
						}
						sent = !strcmp(inbuf, "sent");	/* (kept, and handed on: the "sent" chime, no end beeps) */
						stop = 1;
					} else if (!strcmp(inbuf, "pause")) {
						if (!paused) {
							/* (a pause ends off the record: the next `resume` is a wish to record) */
							int was_off = off_sync(&off, &ms, &L, 1) & OFF_BACK;

							paused = 1;
							peak = 0;
							saying = NULL;
							live_head(&L, 0);
							if (!stream_flush(&ms) && ms.on && !was_off)
								say_line("final 0 0 ");
							cue_head = cue_len = 0;
							cue_tail = 0;
							cue_is_pip = 0;
							sco_tx_init(&tx);
							mic_cue_enqueue(cue_q, cue_head, &cue_len, 0);
							say_line("paused");
						}
					} else if (!strcmp(inbuf, "resume")) {
						if (play_active) {
							play_active = 0;
							play_tail = 0;
							say_line("play_done");
						}
						if (paused) {
							paused = 0;
							peak = 0;
							off.utt_n = L.n;
							mic_wave_init(&wave);
							cue_head = cue_len = 0;
							cue_tail = 0;
							cue_is_pip = 0;
							sco_tx_init(&tx);
							mic_cue_enqueue(cue_q, cue_head, &cue_len, 1);
							say_line("resumed");
						}
					} else if (!strncmp(inbuf, "play ", 5)) {
						char *ep = NULL;
						long long start_ms = strtoll(inbuf + 5, &ep, 10);
						long long end_ms = (ep && *ep) ? strtoll(ep, NULL, 10) : 0;
						if (start_ms < 0)
							start_ms = 0;
						if (paused && L.n > 0) {
							live_head(&L, 0);
							play_sample = start_ms * 16;   /* 16 samples/ms at 16 kHz */
							if (play_sample >= L.n)
								play_sample = L.n > 1600 ? L.n - 1600 : 0;
							play_end = (end_ms > start_ms) ? end_ms * 16 : L.n;
							if (play_end > L.n)
								play_end = L.n;
							play_active = 1;
							play_tail = 0;
							last_ppos = 0;
							sco_tx_init(&tx);
							say_line("play_pos %lld", play_sample / 16);
						} else {
							say_line("play_done");
						}
					} else if (!strcmp(inbuf, "onrecord")) {
						if (off_sync(&off, &ms, &L, 1) & OFF_BACK) {
							cue_head = cue_len = 0, cue_tail = 0, cue_is_pip = 0;
							sco_tx_init(&tx);
							mic_cue_record(cue_q, cue_head, &cue_len, CUE_ON);
						}
					} else if (!strncmp(inbuf, "pip ", 4)) {
						if (paused && !play_active && !saying && (!cue_len || cue_is_pip)) {
							cue_head = cue_len = 0;
							cue_tail = 0;
							cue_is_pip = 1;
							sco_tx_init(&tx);
							sco_vol_pip_push(cue_q, MIC_CUE_CAP, cue_head, &cue_len,
									 sco_tx_rate(), (size_t)sco_tx_samples(), atoi(inbuf + 4));
						}
					} else if (!strcmp(inbuf, "play_stop")) {
						if (play_active) {
							play_active = 0;
							play_end = 0;
							play_tail = 10;
							say_line("play_done");
						}
					}
					size_t rem = inlen - (size_t)(nl + 1 - inbuf);
					memmove(inbuf, nl + 1, rem);
					inlen = rem;
					inbuf[inlen] = 0;
				}
				if (inlen >= sizeof inbuf - 2)
					inlen = 0;
			}
		}
		if ((p[0].revents & POLLOUT) && (cue_len > 0 || cue_tail > 0 || play_active || play_tail > 0 || saying)) {
			int16_t out_pcm[SCO_RX_MAX];
			uint8_t air[60];
			int per = sco_tx_samples();
			if (cue_len > 0) {
				for (int i = 0; i < per; i++) {
					if (cue_len > 0) {
						out_pcm[i] = cue_q[cue_head];
						cue_head = (cue_head + 1) % MIC_CUE_CAP;
						cue_len--;
					} else {
						out_pcm[i] = 0;
					}
				}
				sco_tx_packet(&tx, out_pcm, air);
				if (write(fd, air, 60) == 60 && cue_len == 0) {
					cue_is_pip = 0;
					cue_tail = 8;
				}
			} else if (cue_tail > 0) {
				memset(out_pcm, 0, (size_t)per * sizeof out_pcm[0]);
				sco_tx_packet(&tx, out_pcm, air);
				if (write(fd, air, 60) == 60)
					cue_tail--;
			} else if (saying) {
				int step = sco_tx_rate() == 16000 ? 1 : 2;

				for (int i = 0; i < per; i++, say_pos += (size_t)step)
					out_pcm[i] = say_pos < saying->n ? (int16_t)(saying->pcm[say_pos] * 0.5) : 0;
				sco_tx_packet(&tx, out_pcm, air);
				if (write(fd, air, 60) == 60 && say_pos >= saying->n)
					saying = NULL, play_tail = 10;
			} else if (play_active) {
				int rfd = L.fd2 >= 0 ? L.fd2 : L.fd;
				int step = sco_tx_rate() == 16000 ? 1 : 2;
				int need = per * step;
				int16_t src[SCO_RX_MAX * 2];
				long long lim = (play_end > 0 && play_end < L.n) ? play_end : L.n;
				long long avail = lim > play_sample ? lim - play_sample : 0;
				int take = avail < need ? (int)avail : need;
				memset(src, 0, sizeof src);
				if (take > 0) {
					ssize_t got = pread(rfd, src, (size_t)take * 2, (off_t)(44 + play_sample * 2));
					if (got < 0)
						take = 0;
					else
						take = (int)(got / 2);
				}
				sco_wav_scale_tx(src, step, out_pcm, (size_t)per);
				sco_tx_packet(&tx, out_pcm, air);
				if (write(fd, air, 60) == 60) {
					play_sample += take;
					double now_p = sco_now();
					if (now_p - last_ppos >= 0.25) {
						say_line("play_pos %lld", play_sample / 16);
						last_ppos = now_p;
					}
					if (play_sample >= lim || take < need) {
						play_active = 0;
						play_end = 0;
						play_tail = 10;
						say_line("play_done");
					}
				}
			} else if (play_tail > 0) {
				memset(out_pcm, 0, (size_t)per * sizeof out_pcm[0]);
				sco_tx_packet(&tx, out_pcm, air);
				if (write(fd, air, 60) == 60)
					play_tail--;
			}
		}
		if (p[0].revents & POLLIN) {
			uint8_t b[32 * 16];
			int16_t pcm[SCO_RX_MAX * 16], lvl[SCO_RX_MAX * 16];
			ssize_t r = read(fd, b, sizeof b);
			size_t m = 0, lk = 0;

			if (r <= 0) {
				if (!term)
					why = "the call audio ended";
				break;
			}
			for (ssize_t i = 0; i + 32 <= r; i += 32) {
				packets++;
				valid += b[i + 30] != 0;
				m += sco_rx(&rx, b + i, pcm + m);
			}
			if (paused) {
				/* Keep SCO warm while draining packets; advance past initial beep skip once. */
				if (L.in < L.skip)
					L.in += (long long)m;
				continue;
			}
			for (size_t i = 0; i < m; i++)
				if (abs(pcm[i]) > peak)
					peak = abs(pcm[i]);
			if (waves)
				mic_wave_feed(&wave, pcm, m);
			if (live_feed_ex(&L, pcm, m, ms.on ? lvl : NULL, &lk) < 0) {
				why = "the memo couldn't be written";
				break;
			}
			stream_note(&ms, &L, lvl, lk);
		}
		if (!paused && sco_now() - last_level >= 0.25) {	/* 0–100: -60 … 0 dB of what +36 dB would make of it */
			double db = 20 * log10((peak * MAX_GAIN + 1) / 32768.0);

			say_line("level %.0f", fmax(0, fmin(100, (db + 60) / 60 * 100)));
			last_level = sco_now(), peak = 0;
		}
		if (!paused && waves && sco_now() - last_wave >= WAVE_S) {
			char wl[160];
			int wn = mic_wave_line(&wave, wl, sizeof wl - 1);

			wl[wn++] = '\n';
			pthread_mutex_lock(&out_mu);
			ssize_t wr = write(1, wl, (size_t)wn);
			pthread_mutex_unlock(&out_mu);
			if (wr != wn)
				stop = 1;	/* (the app's end is closed) */
			last_wave = sco_now();
		}
		if (!paused && sco_now() - last_time >= 1) {
			say_line("time %.0f", (double)L.n / 16000);
			last_time = sco_now();
		}
	}
	stream_stop(&ms, discard);
	if (!discard)
		off_sync(&off, &ms, &L, 1);	/* (off the record to the end: cut where it began, by the final if it came) */
	if (discard) {
		live_discard(&L);
		say_line("done 0.0");
		sco_close_quiet(fd, addr);
		dprintf(2, "cyberslate-mic: %lu packets, %lu valid, %s (discarded)\n", packets, valid, rx.wide ? "mSBC" : "CVSD");
		if (out[0] != '@')
			unlink(out);
		if (copy && copy[0] != '@')
			unlink(copy);
		return 0;
	}
	n = live_end(&L);
	/* Emit `done` as soon as the WAV is closed so the UI doesn't wait 2–4 s on the end beeps and SCO teardown; the
	 * next call audio user waits for teardown to finish via sco_session.c's lock. */
	if (valid && !why)
		say_line("done %.1f", (double)n / 16000);
	if (term)
		sco_close_quiet(fd, addr);
	else if (sent)
		sco_close_sent(fd, addr);
	else
		sco_close(fd, addr);
	dprintf(2, "cyberslate-mic: %lu packets, %lu valid, %s, %.1f s%s%s%s\n", packets, valid, rx.wide ? "mSBC" : "CVSD",
		(double)n / 16000, term ? " (SIGTERM)" : "", why ? ": " : "", why ? why : "");
	if (!valid || why) {	/* (nothing to keep: the caller removes an @N file) */
		say_line("err %s", why ? why : "nothing came from the headset");
		if (out[0] != '@')
			unlink(out);
		if (copy && copy[0] != '@')
			unlink(copy);
		return 1;
	}
	return 0;
}

/* ---- rec: by hand, SECONDS -------------------------------------------------------------------------------------- */
static int rec(const char *out, double secs, const char *addr_arg)
{
	char addr[18], tmp[1024];
	int fd, t;
	ScoRx rx;
	unsigned long packets = 0, valid = 0;
	double s;

	fd = sco_open(addr, addr_arg);
	if (fd < 0)
		return 1;
	snprintf(tmp, sizeof tmp, "%s.raw", out);
	t = open(tmp, O_WRONLY | O_CREAT | O_TRUNC, 0644);
	sco_rx_init(&rx);
	for (double t0 = sco_now(); t >= 0 && sco_now() - t0 < secs;) {
		uint8_t b[32 * 16];
		int16_t pcm[SCO_RX_MAX * 16];
		ssize_t r = read(fd, b, sizeof b);
		size_t m = 0;

		if (r <= 0)
			break;
		for (ssize_t i = 0; i + 32 <= r; i += 32) {
			packets++;
			valid += b[i + 30] != 0;
			m += sco_rx(&rx, b + i, pcm + m);
		}
		if (write(t, pcm, m * 2) != (ssize_t)(m * 2))
			break;
	}
	if (t >= 0)
		close(t);
	if (term) {
		sco_close_quiet(fd, addr);
		unlink(tmp);
		return 1;
	}
	sco_close(fd, addr);
	dprintf(2, "cyberslate-mic: %lu packets, %lu valid, %s\n", packets, valid, rx.wide ? "mSBC" : "CVSD");
	s = valid ? finish(tmp, out, 16000) : -1;
	if (!getenv("MIC_KEEP_RAW"))	/* (diagnostic: keep OUT.wav.raw, the 16 kHz samples before levelling) */
		unlink(tmp);
	if (s < 0) {
		dprintf(2, "cyberslate-mic: nothing written\n");
		return 1;
	}
	dprintf(2, "cyberslate-mic: %.1f s\n", s);
	return 0;
}

/* ---- raw: raw packet capture, with an optional tone out ---------------------------------------------------------- */
static int raw(const char *out, double secs, double hz, int snap)
{
	char addr[18];
	int fd, t;
	ScoTx tx;
	unsigned long packets = 0, valid = 0, sent = 0, k = 0;

	sco_nocall = 1;
	fd = sco_open_quiet(addr, NULL);

	if (fd < 0)
		return 1;
	t = open(out, O_WRONLY | O_CREAT | O_TRUNC, 0644);
	if (snap > 0)
		ioctl(fd, _IOW('S', 2, int), snap);
	fcntl(fd, F_SETFL, fcntl(fd, F_GETFL) | O_NONBLOCK);
	sco_tx_init(&tx);
	for (double t0 = sco_now(); t >= 0 && sco_now() - t0 < secs;) {
		struct pollfd p = {.fd = fd, .events = POLLIN | (hz > 0 ? POLLOUT : 0)};
		uint8_t b[32 * 16];
		ssize_t r;

		if (poll(&p, 1, 1000) <= 0)
			break;
		if (p.revents & POLLOUT) {
			int16_t pcm[SCO_RX_MAX];
			uint8_t air[60];

			for (int i = 0; i < sco_tx_samples(); i++, k++)
				pcm[i] = (int16_t)(3000 * fmin(1.0, k / 800.0) * sin(2 * M_PI * hz * k / sco_tx_rate()));
			sco_tx_packet(&tx, pcm, air);
			if (write(fd, air, 60) == 60)
				sent++;
		}
		if (p.revents & POLLIN && (r = read(fd, b, sizeof b)) > 0) {
			for (ssize_t i = 0; i + 32 <= r; i += 32)
				packets++, valid += b[i + 30] != 0;
			if (write(t, b, (size_t)r) != r)
				break;
		}
		if (p.revents & (POLLERR | POLLHUP))
			break;
	}
	if (t >= 0)
		close(t);
	sco_close_quiet(fd, addr);
	dprintf(2, "cyberslate-mic: %lu packets, %lu valid, %lu sent, %s\n", packets, valid, sent, sco_wide ? "mSBC" : "CVSD");
	return packets ? 0 : 1;
}

/* ---- clean: run noise suppression and levelling over an existing WAV (replaced atomically on success) ------------ */
static int clean(const char *in, const char *out)
{
	uint8_t h[44];
	int16_t b[CHUNK];
	char tmp[1100];
	int f = open(in, O_RDONLY), t;
	ssize_t r;
	double s;

	if (f < 0 || read(f, h, 44) != 44 || memcmp(h, "RIFF", 4) || memcmp(h + 36, "data", 4) || h[22] != 1 || h[34] != 16) {
		dprintf(2, "cyberslate-mic: %s: not one of our WAVs\n", in);
		return 1;
	}
	snprintf(tmp, sizeof tmp, "%s.raw", out);
	t = open(tmp, O_WRONLY | O_CREAT | O_TRUNC, 0644);
	while (t >= 0 && (r = read(f, b, sizeof b)) > 0)
		if (write(t, b, (size_t)r) != r)
			break;
	close(f);
	if (t >= 0)
		close(t);
	skip_s = 0;
	s = finish(tmp, out, (int)(h[24] | h[25] << 8 | h[26] << 16));
	unlink(tmp);
	if (s < 0) {
		dprintf(2, "cyberslate-mic: %s: not written\n", out);
		return 1;
	}
	dprintf(2, "cyberslate-mic: %s: %.1f s\n", out, s);
	return 0;
}

/* ---- live: run a 16 kHz WAV through `record`'s per-packet pipeline offline --------------------------------------- */
/* With MIC_STREAM it goes at the speed it was spoken and its words are streamed, told and acted on as `record`
 * does (off the record too: tests/offrecord-device.py), with no headset: nothing is played. */
static int live(const char *in, const char *out, const char *copy)
{
	uint8_t h[44];
	int16_t b[160], lvl[160];
	int f = open(in, O_RDONLY), o = open(out, O_RDWR | O_CREAT | O_TRUNC, 0644);
	int o2 = copy ? open(copy, O_RDWR | O_CREAT | O_TRUNC, 0644) : -1;
	ssize_t r;
	Live L;
	MicStream ms;
	OffRec off = {0};
	long long fed = 0;
	double t0 = sco_now();

	if (f < 0 || o < 0 || (copy && o2 < 0) || read(f, h, 44) != 44 || memcmp(h, "RIFF", 4) || (h[24] | h[25] << 8) != 16000) {
		dprintf(2, "cyberslate-mic: %s: not a 16 kHz WAV of ours\n", in);
		return 1;
	}
	if (live_init(&L, o, o2) < 0)
		return 1;
	signal(SIGPIPE, SIG_IGN);
	stream_start(&ms);
	if (ms.on)
		L.skip = 0, say_line("stream_on");
	while ((r = read(f, b, sizeof b)) > 0) {
		size_t lk = 0;

		if (off_sync(&off, &ms, &L, 0) & OFF_ASKED)	/* (`record` answers in the headset) */
			dprintf(2, "cyberslate-mic: asked whether it hears, %s the record\n", off.off ? "off" : "on");
		if (live_feed_ex(&L, b, (size_t)r / 2, ms.on ? lvl : NULL, &lk) < 0)
			return 1;
		stream_note(&ms, &L, lvl, lk);
		fed += r / 2;
		while (ms.on && (double)fed / 16000 > sco_now() - t0)
			usleep(2000);
	}
	close(f);
	stream_stop(&ms, 0);
	off_sync(&off, &ms, &L, 1);
	long long n = live_end(&L);
	if (getenv("MIC_STREAM"))
		say_line("done %.1f", (double)n / 16000);
	dprintf(2, "cyberslate-mic: %s: %.1f s in %.2f s\n", out, (double)n / 16000, sco_now() - t0);
	return 0;
}

int main(int argc, char **argv)
{
	if ((argc == 4 || argc == 5) && !strcmp(argv[1], "live"))
		return live(argv[2], argv[3], argc > 4 ? argv[4] : NULL);
	if (argc == 4 && !strcmp(argv[1], "clean"))
		return clean(argv[2], argv[3]);
	if (argc >= 3 && !strcmp(argv[1], "record"))
		return record(argv[2], argc > 3 ? atof(argv[3]) : 0, argc > 4 ? argv[4] : NULL);
	if (argc >= 4 && !strcmp(argv[1], "rec"))
		return rec(argv[2], atof(argv[3]), argc > 4 ? argv[4] : NULL);
	if (argc >= 4 && !strcmp(argv[1], "raw"))
		return raw(argv[2], atof(argv[3]), argc > 4 ? atof(argv[4]) : 0, argc > 5 ? atoi(argv[5]) : 0);
	dprintf(2, "usage: cyberslate-mic record OUT.wav|@FD [MAX_S] | live IN.wav OUT.wav [COPY.wav] | rec OUT.wav SECONDS [AA:BB:CC:DD:EE:FF] | clean IN.wav OUT.wav | raw OUT.raw SECONDS [HZ [SNAP]]\n");
	return 2;
}
