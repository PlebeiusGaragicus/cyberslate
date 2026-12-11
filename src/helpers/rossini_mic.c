/*
 * rossini_mic.c → rossini/bin/rossini-mic (2026-11-28, docs/plan-bt-mic.md): a Bluetooth headset's microphone,
 * recorded: Journal's voice memos (slate's App.record, pyapp.c) and dictation (dictate.c).
 *
 *   rossini-mic record OUT.wav|@FD [MAX_S [COPY.wav|@FD2]]   the app's: lines out on stdout, `stop` (or EOF) on stdin
 *       ends it. The WAV is written as it records (live_*, below): at most 2 s of it lost to a power cut, nothing to
 *       wait for at Stop. With COPY: OUT as heard (levelled, not cleaned: for the transcriber), COPY cleaned (to listen to).
 *       out: `rec` (listening: the start's beep has played) · `level N` (0–100, the loudest of the last 0.25 s, four
 *            times a second) · `wave L B0 … B19` (with MIC_WAVE set, dictation's: how loud and the sound's twenty
 *            bands, 0–99, every 0.18 s: mic_wave.h) · `time S` (seconds recorded, once a second) · `done S` (OUT.wav whole) · `err TEXT`
 *            (nothing recorded)
 *   rossini-mic rec OUT.wav SECONDS [ADDR]   by hand (tools/hfp-lab.sh mic): the same, for SECONDS
 *   rossini-mic clean IN.wav OUT.wav   a memo from before the cleaning (2026-11-28 19:40) through it
 *   rossini-mic live IN.wav OUT.wav    the lab's: a 16 kHz WAV through `record`'s processing, as if it came from the air
 *   rossini-mic raw OUT.raw SECONDS [HZ [SNAP]]   the lab's (tools/hfp-lab.sh raw): the packets as the driver gives them
 *       (32 bytes each), no beeps; HZ > 0: a steady tone of that pitch goes to the headset meanwhile (its echo in the
 *       mic is a signal whose phase shows any slip between packets); SNAP: the driver keeps that many interrupts'
 *       SRAM (/proc/rossini_sco_snap)
 *
 * Needs our Bluetooth stack (rossini/btstack.sh: btmanagerd with rossini-hfp.so, /dev/rossini_sco) and the headset
 * connected over Hands-Free (the address: the last "conn 3" in /var/tmp/rossini-hfp.log). It suspends A2DP (the
 * headset sends nothing on SCO while a stream is started), opens SCO, beeps once the headset's microphone sends
 * (sco_session.c), records, beeps twice and
 * closes SCO again (never left open: connsys would replay the last packets as a loud buzz). The air is mSBC when the
 * headset has it (16 kHz, a 7 kHz band: msbc.c) and CVSD otherwise (cvsd.c: a 3.4 kHz band, kept at 16 kHz all the same:
 * the players and the transcriber take either as it is).
 * The first 0.38 s go (the start beep comes back through the headset's mic; `rec`: 0.6 s); packets the chip marks bad are concealed
 * (the last good one again, fading); then the rumble comes out (a high-pass at ~150 Hz), the level goes up (+36 dB at
 * most: quiet headset mics like the OpenMove and Beats Studio Pro sit 30–40 dB below full scale), RNNoise takes the hiss out (memo_clean.c, `record`'s 16 kHz
 * only: it brought the noise between words from 14 to 35 dB under the voice on the 19:25 memo) and the peak goes to
 * -1 dBFS.
 * Lines go out with write() only (no stdio data symbols: the glibc helpers' rule, tools/build-rossini.sh).
 */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <poll.h>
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
	/* (MIC_NO_CLEAN: dictation's, which wants its words soon: the cleaning takes a third of the recording's length and
	 * changes nothing in a transcript, 2026-11-30) */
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

/* ---- live: what `record` writes as it records (2026-11-30, the user: "Saving should be **instant** because it should
 * always be saving … even if we run out of power, we'll never lose any audio") ----------------------------------------
 * Until then `record` kept the raw samples and made the memo after Stop in passes over them (finish): a third of its
 * length (101 s after a 4:47 memo), and SIGTERM or a power cut lost it all. Now each packet goes through as it comes:
 * the high-pass, a gain that only comes down (the peak held at -6 dBFS before RNNoise, as finish's pass 1 did over
 * the whole memo; back up 0.5 dB a second after a loud sound), RNNoise, up to about -1 dBFS; the WAV's header says how much
 * there is and the file goes to the disk every 2 s, so a cut loses at most that; Stop closes it. */
#define LV_TARGET 16384.0	/* the peak before the cleaning: -6 dBFS (room for what RNNoise does) */
#define LV_KNEE (0.85 * LV_TARGET)	/* soft-limiter knee before RNNoise; tanh bends smoothly toward LV_TARGET */
#define LV_HEAD (LV_TARGET - LV_KNEE)
#define LV_ENV_TARGET (0.20 * LV_TARGET)	/* ~30 ms envelope target for AGC: ignores brief earcup button clicks */
#define LV_ENV_ALPHA 0.00208116	/* 1 - exp(-1 / (0.030 * 16000)): 30 ms absolute envelope */
#define LV_ATTACK 0.99956817	/* 10^(-60 / (20 * 16000)): -60 dB/s gain reduction on sustained loud speech */
#define LV_POST 1.6		/* after it: to about -1 dBFS (RNNoise lifts some peaks: a 5:46 memo through it, 2026-11-30) */
#define LV_RELEASE 1.00000720	/* 10^(1.0 / (20 * 16000)): +1.0 dB/s gain recovery */
#define LV_SYNC_S 2.0
/* With a copy (2026-12-04, the user: "keep the raw audio for use in transcription" and a cleaned one "just for my
 * listening"): OUT gets the voice levelled but not cleaned (the transcriber does better with it: docs/eval-2026-12-04-
 * voice-isolation.md), the copy FD2 the same through RNNoise, both at the same level */
typedef struct {
	int fd, fd2;		/* the memo; its cleaned copy (-1: none: the memo itself is cleaned, unless MIC_NO_CLEAN) */
	MemoClean *mc;
	double a, x1, y1, env, gain, synced;
	long long in, skip, n, n2;	/* samples in (with the skipped start), the first kept, samples written (the copy's) */
} Live;

static void wav_head(int fd, long long n, int final)
{
	uint8_t h[44];

	sco_wav_header(h, 16000, (uint32_t)n);
	if (pwrite(fd, h, 44, 0) != 44)
		dprintf(2, "rossini-mic: the header: %s\n", strerror(errno));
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

static int out_to(int fd, long long *n, const int16_t *s, size_t m)	/* up to about -1 dBFS, written */
{
	int16_t o[SCO_RX_MAX * 16 + 1024];

	for (size_t i = 0; i < m; i++)
		o[i] = (int16_t)lrint(fmax(-32767, fmin(32767, s[i] * LV_POST)));
	if (m && write(fd, o, m * 2) != (ssize_t)(m * 2))
		return -1;
	*n += (long long)m;
	return 0;
}

static int live_out(Live *L, const int16_t *s, size_t m)	/* to the memo (or, with a copy, to the copy) */
{
	if (out_to(L->fd2 >= 0 ? L->fd2 : L->fd, L->fd2 >= 0 ? &L->n2 : &L->n, s, m) < 0)
		return -1;
	if (sco_now() - L->synced >= LV_SYNC_S)
		live_head(L, 0);
	return 0;
}

static int live_feed(Live *L, const int16_t *pcm, size_t m)
{
	int16_t w[SCO_RX_MAX * 16], c[SCO_RX_MAX * 16 + 480];
	size_t k = 0;

	for (size_t i = 0; i < m; i++) {
		L->y1 = L->a * (L->y1 + pcm[i] - L->x1);
		L->x1 = pcm[i];
		if (L->in++ < L->skip)	/* (the start beep, back through the headset's mic) */
			continue;
		/* Envelope-driven AGC (~30 ms) ignores brief earcup button clicks (2–10 ms) that used to slam L->gain
		 * down for 10–15 s; sustained loud speech pulls gain down at -60 dB/s while the soft-knee limiter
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
	if (!L->mc)
		return live_out(L, w, k);
	if (L->fd2 >= 0 && out_to(L->fd, &L->n, w, k) < 0)   /* (with a copy: the memo as heard, the copy cleaned) */
		return -1;
	return live_out(L, c, memo_clean(L->mc, w, k, c));
}

static long long live_end(Live *L)	/* what RNNoise still holds (no further than what came in), the header, closed */
{
	if (L->mc) {
		int16_t c[1024];
		long long want = L->in - L->skip - (L->fd2 >= 0 ? L->n2 : L->n);
		size_t m = memo_clean_flush(L->mc, c);

		if (want > 0)
			live_out(L, c, (size_t)(want < (long long)m ? want : (long long)m));
		memo_clean_free(L->mc);
		L->mc = NULL;
	}
	live_head(L, 1);
	close(L->fd);
	if (L->fd2 >= 0)
		close(L->fd2);
	return L->n;
}

/* ---- record: the app's ------------------------------------------------------------------------------------------ */
/* OUT is a path, or @N: a file the caller opened (rossini: in the app's folder, walked with no symlink followed) and
 * left open as fd N. SIGTERM (the app gone, a deploy) or the headset going quiet end it as Stop does: what was
 * recorded is kept. Killed outright, the file has all but its last 2 s, and rossini-hfp.so closes the call audio
 * within 6 s (its sco_watch) */
static volatile sig_atomic_t term;
static void on_term(int sig) { (void)sig; term = 1; }

static int record(const char *out, double max_s, const char *copy)
{
	char addr[18], line[64];
	const char *why = NULL;
	int fd, t = out[0] == '@' ? atoi(out + 1) : open(out, O_RDWR | O_CREAT | O_TRUNC, 0644), stop = 0, peak = 0;
	int t2 = !copy ? -1 : copy[0] == '@' ? atoi(copy + 1) : open(copy, O_RDWR | O_CREAT | O_TRUNC, 0644);
	ScoRx rx;
	Live L;
	double t0, last_level = 0, last_time = 0, last_wave = 0;
	MicWave wave;
	int waves = getenv("MIC_WAVE") != NULL;
	unsigned long packets = 0, valid = 0;
	long long n;

	{
		struct sigaction sa = {.sa_handler = on_term};	/* (no SA_RESTART: poll and read come back) */

		sigaction(SIGTERM, &sa, NULL);
		signal(SIGPIPE, SIG_IGN);	/* (the app's end of the pipe closes just before its SIGTERM) */
	}
	if (t < 0 || (copy && t2 < 0) || live_init(&L, t, t2) < 0) {
		dprintf(1, "err the memo couldn't be written (%s)\n", strerror(errno));
		return 1;
	}
	fd = sco_open(addr, NULL);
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
	mic_wave_init(&wave);
	dprintf(1, "rec\n");
	t0 = sco_now();
	while (!stop && !term && (max_s <= 0 || sco_now() - t0 < max_s)) {
		struct pollfd p[2] = {{fd, POLLIN, 0}, {0, POLLIN, 0}};

		if (poll(p, 2, 1500) <= 0) {
			if (!term)
				why = "the headset stopped sending";
			break;
		}
		if (p[1].revents) {	/* `stop`, or the app gone (EOF) */
			ssize_t r = read(0, line, sizeof line - 1);

			if (r <= 0 || (line[r] = 0, strstr(line, "stop")))
				stop = 1;
		}
		if (p[0].revents & POLLIN) {
			uint8_t b[32 * 16];
			int16_t pcm[SCO_RX_MAX * 16];
			ssize_t r = read(fd, b, sizeof b);
			size_t m = 0;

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
			for (size_t i = 0; i < m; i++)
				if (abs(pcm[i]) > peak)
					peak = abs(pcm[i]);
			if (waves)
				mic_wave_feed(&wave, pcm, m);
			if (live_feed(&L, pcm, m) < 0) {
				why = "the memo couldn't be written";
				break;
			}
		}
		if (sco_now() - last_level >= 0.25) {	/* 0–100: -60 … 0 dB of what +36 dB would make of it */
			double db = 20 * log10((peak * MAX_GAIN + 1) / 32768.0);

			dprintf(1, "level %.0f\n", fmax(0, fmin(100, (db + 60) / 60 * 100)));
			last_level = sco_now(), peak = 0;
		}
		if (waves && sco_now() - last_wave >= WAVE_S) {
			char wl[160];
			int wn = mic_wave_line(&wave, wl, sizeof wl - 1);

			wl[wn++] = '\n';
			if (write(1, wl, (size_t)wn) != wn)
				stop = 1;	/* (the app's end is closed) */
			last_wave = sco_now();
		}
		if (sco_now() - last_time >= 1) {
			dprintf(1, "time %.0f\n", (double)L.n / 16000);
			last_time = sco_now();
		}
	}
	n = live_end(&L);
	/* `done` at once: the memo is whole and closed. The end beeps and the headset's close
	 * come after it (2026-11-30: they were before it, and the app showed "Saving…" for 2–4 s over a memo already
	 * saved); whoever opens the call audio next waits for this to finish (sco_session.c's lock) */
	if (valid && n > 0)
		dprintf(1, "done %.1f\n", (double)n / 16000);
	if (term)
		sco_close_quiet(fd, addr);
	else
		sco_close(fd, addr);
	dprintf(2, "rossini-mic: %lu packets, %lu valid, %s, %.1f s%s%s%s\n", packets, valid, rx.wide ? "mSBC" : "CVSD",
		(double)n / 16000, term ? " (SIGTERM)" : "", why ? ": " : "", why ? why : "");
	if (!valid || n <= 0) {	/* (nothing to keep: the caller removes an @N file) */
		dprintf(1, "err %s\n", why ? why : "nothing came from the headset");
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
	dprintf(2, "rossini-mic: %lu packets, %lu valid, %s\n", packets, valid, rx.wide ? "mSBC" : "CVSD");
	s = valid ? finish(tmp, out, 16000) : -1;
	if (!getenv("MIC_KEEP_RAW"))	/* (the lab's: OUT.wav.raw, the 16 kHz samples before the levelling) */
		unlink(tmp);
	if (s < 0) {
		dprintf(2, "rossini-mic: nothing written\n");
		return 1;
	}
	dprintf(2, "rossini-mic: %.1f s\n", s);
	return 0;
}

/* ---- raw: the lab's capture, with a tone out if asked ------------------------------------------------------------- */
static int raw(const char *out, double secs, double hz, int snap)
{
	char addr[18];
	int fd = sco_open_quiet(addr, NULL), t;
	ScoTx tx;
	unsigned long packets = 0, valid = 0, sent = 0, k = 0;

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
	dprintf(2, "rossini-mic: %lu packets, %lu valid, %lu sent, %s\n", packets, valid, sent, sco_wide ? "mSBC" : "CVSD");
	return packets ? 0 : 1;
}

/* ---- clean: a memo recorded before the cleaning, through it again (its WAV replaced only when all went well) ------ */
static int clean(const char *in, const char *out)
{
	uint8_t h[44];
	int16_t b[CHUNK];
	char tmp[1100];
	int f = open(in, O_RDONLY), t;
	ssize_t r;
	double s;

	if (f < 0 || read(f, h, 44) != 44 || memcmp(h, "RIFF", 4) || memcmp(h + 36, "data", 4) || h[22] != 1 || h[34] != 16) {
		dprintf(2, "rossini-mic: %s: not one of our WAVs\n", in);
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
		dprintf(2, "rossini-mic: %s: not written\n", out);
		return 1;
	}
	dprintf(2, "rossini-mic: %s: %.1f s\n", out, s);
	return 0;
}

/* ---- live: the lab's: a 16 kHz WAV through what `record` does to each packet, in packet-sized pieces ---------------- */
static int live(const char *in, const char *out)
{
	uint8_t h[44];
	int16_t b[480];
	int f = open(in, O_RDONLY), o = open(out, O_RDWR | O_CREAT | O_TRUNC, 0644);
	ssize_t r;
	Live L;
	double t0 = sco_now();

	if (f < 0 || o < 0 || read(f, h, 44) != 44 || memcmp(h, "RIFF", 4) || (h[24] | h[25] << 8) != 16000) {
		dprintf(2, "rossini-mic: %s: not a 16 kHz WAV of ours\n", in);
		return 1;
	}
	if (live_init(&L, o, -1) < 0)
		return 1;
	while ((r = read(f, b, sizeof b)) > 0)
		if (live_feed(&L, b, (size_t)r / 2) < 0)
			return 1;
	close(f);
	dprintf(2, "rossini-mic: %s: %.1f s in %.2f s\n", out, (double)live_end(&L) / 16000, sco_now() - t0);
	return 0;
}

int main(int argc, char **argv)
{
	if (argc == 4 && !strcmp(argv[1], "live"))
		return live(argv[2], argv[3]);
	if (argc == 4 && !strcmp(argv[1], "clean"))
		return clean(argv[2], argv[3]);
	if (argc >= 3 && !strcmp(argv[1], "record"))
		return record(argv[2], argc > 3 ? atof(argv[3]) : 0, argc > 4 ? argv[4] : NULL);
	if (argc >= 4 && !strcmp(argv[1], "rec"))
		return rec(argv[2], atof(argv[3]), argc > 4 ? argv[4] : NULL);
	if (argc >= 4 && !strcmp(argv[1], "raw"))
		return raw(argv[2], atof(argv[3]), argc > 4 ? atof(argv[4]) : 0, argc > 5 ? atoi(argv[5]) : 0);
	dprintf(2, "usage: rossini-mic record OUT.wav|@FD [MAX_S] | live IN.wav OUT.wav | rec OUT.wav SECONDS [AA:BB:CC:DD:EE:FF] | clean IN.wav OUT.wav | raw OUT.raw SECONDS [HZ [SNAP]]\n");
	return 2;
}
