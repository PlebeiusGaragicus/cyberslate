/* sco_session.c: see sco_session.h */
#define _GNU_SOURCE
#include "sco_session.h"

#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <sys/ioctl.h>
#include <time.h>
#include <unistd.h>

#define SCO_BAND _IOW('S', 1, int)

int sco_wide;


double sco_now(void)
{
	struct timespec t;

	clock_gettime(CLOCK_MONOTONIC, &t);
	return t.tv_sec + t.tv_nsec / 1e9;
}

int sco_hfp(const char *line)
{
	int fd = open(HFP_CMD, O_WRONLY | O_NONBLOCK);	/* no reader: ENXIO at once, never a hang */
	char b[96];
	int n;

	if (fd < 0)
		return -1;
	n = snprintf(b, sizeof b, "%s\n", line);
	n = write(fd, b, n) == n ? 0 : -1;
	close(fd);
	return n;
}

long sco_log_size(void)
{
	FILE *f = fopen(HFP_LOG, "r");
	long n;

	if (!f)
		return 0;
	fseek(f, 0, SEEK_END);
	n = ftell(f);
	fclose(f);
	return n;
}

int sco_log_has(const char *what, long from)
{
	FILE *f = fopen(HFP_LOG, "r");
	char l[256];
	int hit = 0;

	if (!f)
		return 0;
	fseek(f, from, SEEK_SET);
	while (fgets(l, sizeof l, f))
		if (strstr(l, what))
			hit = 1;
	fclose(f);
	return hit;
}

/* the headset Hands-Free last connected (conn 3) and hasn't dropped since (conn 0) */
int sco_last_addr(char *out)
{
	FILE *f = fopen(HFP_LOG, "r");
	char l[256], *p;
	int ok = 0;

	if (!f)
		return -1;
	while (fgets(l, sizeof l, f)) {
		if ((p = strstr(l, " conn 3 ")) && strlen(p + 8) >= 17) {
			memcpy(out, p + 8, 17);
			out[17] = 0;
			ok = 1;
		} else if (ok && (p = strstr(l, " conn 0 ")) && !strncmp(p + 8, out, 17))
			ok = 0;
	}
	fclose(f);
	return ok ? 0 : -1;
}

/* ---- the link's codec: CVSD or mSBC ------------------------------------------------------------------------------ */
void sco_rx_init(ScoRx *r)
{
	memset(r, 0, sizeof *r);
	r->wide = sco_wide && !msbc_dec_init(&r->msbc);
	cvsd_dec_init(&r->cvsd);
	cvsd_dec_rate(&r->cvsd, 16000);
}

size_t sco_rx(ScoRx *r, const uint8_t *b, int16_t *out)
{
	return r->wide ? msbc_decode(&r->msbc, b, b[30] | b[31], out) : sco_packet(&r->cvsd, &r->plc, b, out);
}

int sco_tx_rate(void) { return sco_wide ? 16000 : 8000; }
int sco_tx_samples(void) { return sco_wide ? MSBC_SAMPLES : 60; }

void sco_tx_init(ScoTx *t)
{
	memset(t, 0, sizeof *t);
	t->wide = sco_wide && !msbc_enc_init(&t->msbc);
	cvsd_enc_init(&t->cvsd);
}

void sco_tx_packet(ScoTx *t, const int16_t *pcm, uint8_t air[60])
{
	if (t->wide)
		msbc_encode(&t->msbc, pcm, air);
	else
		cvsd_encode(&t->cvsd, pcm, 60, air);
}

/* a cue in the headset: tones (0: a 0.1 s gap), written as 60-byte packets in the link's codec */
void sco_cue(int fd, const double *freq, int ntones)
{
	ScoTx tx;
	int rate = sco_tx_rate(), per = sco_tx_samples();

	sco_tx_init(&tx);
	for (int t = 0; t < ntones; t++) {
		int n = (freq[t] > 0 ? 3 : 1) * rate / 10;	/* 0.3 s, 0.1 s */

		for (int i = 0; i + per <= n; i += per) {
			int16_t pcm[MSBC_SAMPLES];
			uint8_t air[60];

			for (int k = 0; k < per; k++) {
				double env = fmin(1.0, fmin(i + k, n - i - k) / (rate / 100.0));

				pcm[k] = freq[t] > 0 ? (int16_t)(3000 * env * sin(2 * M_PI * freq[t] * (i + k) / rate)) : 0;
			}
			sco_tx_packet(&tx, pcm, air);
			if (write(fd, air, 60) != 60)
				return;
		}
	}
	if (tx.wide)
		msbc_enc_free(&tx.msbc);
}

double sco_skip_s;
/* a short tone (MS long, faded in and out) */
static void tick(int fd, double freq, int ms)
{
	ScoTx tx;
	int rate = sco_tx_rate(), per = sco_tx_samples(), n = rate * ms / 1000;

	sco_tx_init(&tx);
	for (int i = 0; i + per <= n + per - 1; i += per) {
		int16_t pcm[MSBC_SAMPLES];
		uint8_t air[60];

		for (int k = 0; k < per; k++) {
			int j = i + k;
			double env = j >= n ? 0 : fmin(1.0, fmin(j, n - j) / (rate / 200.0));

			pcm[k] = (int16_t)(3000 * env * sin(2 * M_PI * freq * j / rate));
		}
		sco_tx_packet(&tx, pcm, air);
		if (write(fd, air, 60) != 60)
			break;
	}
	if (tx.wide)
		msbc_enc_free(&tx.msbc);
}
/* One program at a time has the call audio (2026-11-30): the recorder says `done` as soon as the memo is whole and
 * goes on to play the end beeps and close the link, and a call begun in that moment (the card's Start a
 * conversation) would find the audio up, then have it closed under it. So: a lock held from before the open until
 * after the close (or the program's end); the next one waits for it, 8 s at most */
#define SCO_LOCK "/var/tmp/rossini-sco.lock"
static int lock_fd = -1;
static void sco_lock(void)
{
	if (lock_fd < 0)
		lock_fd = open(SCO_LOCK, O_RDWR | O_CREAT | O_CLOEXEC, 0600);
	for (double t0 = sco_now(); lock_fd >= 0 && flock(lock_fd, LOCK_EX | LOCK_NB) && sco_now() - t0 < 8;)
		usleep(50000);
}
static void sco_unlock(void)
{
	if (lock_fd >= 0)
		close(lock_fd);
	lock_fd = -1;
}

/* A2DP suspended, SCO opened, the device opened, the start's beep: the fd, or -1 (SCO closed again) */
static int open_(char *addr, const char *addr_arg, int beep);
static int open_locked(char *addr, const char *addr_arg, int beep)
{
	sco_lock();
	int fd = open_(addr, addr_arg, beep);

	if (fd < 0)
		sco_unlock();
	return fd;
}
static int open_(char *addr, const char *addr_arg, int beep)
{
	char line[64];
	const char *mode;
	long mark;
	int fd;

	if (addr_arg)
		snprintf(addr, 18, "%s", addr_arg);
	else if (sco_last_addr(addr)) {
		/* not connected for calls: rossini-hfp asks the headset that is here for music (it does so by itself within
		 * seconds of one arriving; this is for a recording started before that) */
		mark = sco_log_size();
		sco_hfp("connect");
		for (double t0 = sco_now(); !sco_log_has(" conn 3 ", mark); usleep(100000))
			if (sco_log_has("err connect: no headset", mark)) {
				dprintf(1, "err no headset connected for calls\n");
				return -1;
			} else if (sco_now() - t0 > 10) {
				dprintf(1, "err the headphones didn't connect for calls: are they on?\n");
				return -1;
			}
		if (sco_last_addr(addr)) {
			dprintf(1, "err no headset connected for calls\n");
			return -1;
		}
	}
	mark = sco_log_size();
	/* the lab's (2026-11-30, the level): SCO_MODE=call opens it as a phone call would, =vr as voice recognition */
	mode = getenv("SCO_MODE");
	if (mode && !strcmp(mode, "vr")) {
		snprintf(line, sizeof line, "vr %s", addr);
		sco_hfp(line);
		usleep(300000);
	}
	snprintf(line, sizeof line, "%s %s", mode && !strcmp(mode, "call") ? "call" : "audio", addr);
	if (sco_hfp("a2dp-suspend") || sco_hfp(line)) {
		dprintf(1, "err our Bluetooth stack isn't running\n");
		return -1;
	}
	for (double t0 = sco_now(); !sco_log_has("audio 2 ", mark); usleep(20000))
		if (sco_now() - t0 > 6) {
			dprintf(1, "err the headset didn't open its microphone\n");
			goto fail;
		}
	fd = open(SCO_DEV, O_RDWR);
	if (fd < 0) {
		dprintf(1, "err %s: %s\n", SCO_DEV, strerror(errno));
		goto fail;
	}
	sco_wide = sco_log_has(" codec 2 ", mark);	/* rossini-hfp agreed mSBC with the headset for this link */
	ioctl(fd, SCO_BAND, sco_wide);
	sco_skip_s = 0;
	if (beep) {
		/* What a start sounds like (2026-12-03, the user: "The 'beep' is good so we can keep it instead of
		 * 'Recording'"): one beep, which says "talk", when the headset's microphone really sends: 16 packets in a
		 * row marked valid (60 ms), or 3 s after the link at most. The OpenMove sends within 0.2 s of the link, the
		 * OpenRun only after 1.3 s, and plays nothing until then either: "Recording", written as the link came up,
		 * was never heard on it (and said after the microphone was there, until that day, it cost 0.5 s more) */
		uint8_t b[32 * 8];
		int good = 0;
		double t0 = sco_now();

		while (good < 16 && sco_now() - t0 < 3) {
			ssize_t r = read(fd, b, sizeof b);

			if (r <= 0 && errno != ETIMEDOUT && errno != EINTR)
				break;
			for (ssize_t i = 0; i + 32 <= r; i += 32)
				good = b[i + 30] | b[i + 31] ? good + 1 : 0;
		}
		if (getenv("SCO_DEBUG"))	/* (by hand: where a start's time went) */
			dprintf(2, "start: the microphone %s, the beep %.2f s after the device opened\n",
				good >= 16 ? "sending" : "never valid", sco_now() - t0);
		tick(fd, 880, 120);
		/* the beep back through the microphone: written in one go (the driver takes 18 packets, 135 ms, before a
		 * write waits), it is in what the OpenRun's microphone sends from 0.12 s after this to 0.28 s, loud, and
		 * rings on to 0.42 s (a 0.15 s beep, three takes, 2026-12-03); this one is 0.03 s shorter */
		sco_skip_s = 0.38;
	}
	return fd;
fail:
	snprintf(line, sizeof line, "noaudio %s", addr);
	sco_hfp(line);
	return -1;
}

int sco_open(char *addr, const char *addr_arg) { return open_locked(addr, addr_arg, 1); }
int sco_open_quiet(char *addr, const char *addr_arg) { return open_locked(addr, addr_arg, 0); }

static void close_(int fd, const char *addr, int beep)
{
	char line[64];
	static const double end_tones[] = {660, 0, 440};

	if (beep)
		sco_cue(fd, end_tones, 3);
	/* what is still in the driver plays out before the device closes: 18 packets at most (rossini_sco.c's
	 * SCO_TX_PACKER_BUF_NUM: 135 ms of mSBC), since a write waits for room, so the cue has been heard as it was
	 * written. Until 2026-11-30 this slept the cue's whole length again: Stop to "done" took 4.4 s (18:52: a 2.7 s
	 * memo stopped at :41, `done` at :45.4) */
	usleep(250000);
	close(fd);
	snprintf(line, sizeof line, "noaudio %s", addr);
	sco_hfp(line);
	/* voice recognition off as well (+BVRA: 0), whoever turned it on: a hold of the headset's voice button turns it on
	 * in the headset, and closing the audio alone left it on there, so its next hold sent AT+BVRA=0, "off", and only
	 * the hold after that started anything (2026-11-30, rossini-hfp.log: "button voice 0" after every call) */
	snprintf(line, sizeof line, "%s %s", getenv("SCO_MODE") && !strcmp(getenv("SCO_MODE"), "call") ? "endcall" : "novr", addr);
	sco_hfp(line);
	sco_unlock();
}
void sco_close(int fd, const char *addr) { close_(fd, addr, 1); }
void sco_close_quiet(int fd, const char *addr) { close_(fd, addr, 0); }

/* ---- a packet: decoded, or, when the chip marked it bad (~5 %: 2026-11-28 19:25 had 91 clicks in 14 s), the last
 * good one again, half as loud each time in a row (phones conceal lost packets so; decoding the bad bits is a click).
 * The decoder skips the bad bits: it carries on from the last good packet ------------------------------------------ */

size_t sco_packet(cvsd_dec *d, Plc *p, const uint8_t *b, int16_t *out)
{
	size_t m;

	if (b[30] || b[31]) {
		m = cvsd_decode(d, b, 30, out);
		memcpy(p->last, out, m * sizeof *out);
		p->nlast = m, p->fade = 1;
		return m;
	}
	p->fade *= 0.5f;
	m = p->nlast ? p->nlast : (size_t)(d->every == 4 ? 60 : 30);
	for (size_t i = 0; i < m; i++)
		out[i] = p->nlast ? (int16_t)(p->last[i] * p->fade) : 0;
	return m;
}

/* ---- WAV files: 16-bit mono --------------------------------------------------------------------------------- */
static void le32(uint8_t *p, uint32_t v)
{
	p[0] = (uint8_t)v, p[1] = (uint8_t)(v >> 8), p[2] = (uint8_t)(v >> 16), p[3] = (uint8_t)(v >> 24);
}

void sco_wav_header(uint8_t *h, int rate, uint32_t samples)
{
	memcpy(h, "RIFF\0\0\0\0WAVEfmt \x10\0\0\0\x01\0\x01\0\0\0\0\0\0\0\0\0\x02\0\x10\0data\0\0\0\0", 44);
	le32(h + 4, 36 + samples * 2);
	le32(h + 24, (uint32_t)rate);
	le32(h + 28, (uint32_t)rate * 2);
	le32(h + 40, samples * 2);
}
