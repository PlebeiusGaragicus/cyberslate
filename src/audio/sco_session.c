/* sco_session.c: see sco_session.h */
#define _GNU_SOURCE
#include "btd_ctl.h"
#include "sco_session.h"
#include "sco_cue.h"

#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#define SCO_BAND _IOW('S', 1, int)

int sco_wide;
int sco_nocall;
volatile sig_atomic_t sco_abort;
static int sco_ctl_fd = -1;

double sco_now(void)
{
	struct timespec t;

	clock_gettime(CLOCK_MONOTONIC, &t);
	return t.tv_sec + t.tv_nsec / 1e9;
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

void sco_vol_pip_push(int16_t *ring, size_t cap, size_t head, size_t *len, int rate, size_t per, int vol127)
{
	if (!ring || !cap || !len || rate <= 0)
		return;
	if (vol127 < 0)
		vol127 = 0;
	if (vol127 > 127)
		vol127 = 127;
	double hz = 440.0 + (260.0 * (double)vol127) / 127.0;
	/* Lead pad lets the headset apply HFP +VGS gain and wake its SCO RX jitter buffer before the pop plays */
	size_t lead = (size_t)(rate * 100 / 1000);
	for (size_t i = 0; i < lead && *len < cap; i++)
		ring[(head + (*len)++) % cap] = 0;
	size_t n = (size_t)(rate * 110 / 1000);
	for (size_t i = 0; i < n && *len < cap; i++) {
		double u = (double)i / (double)n;
		double env = u < 0.09 ? 0.5 * (1.0 - cos(M_PI * u / 0.09))
			   : u < 0.41 ? 1.0
			   : 0.5 * (1.0 + cos(M_PI * (u - 0.41) / 0.59));
		double ph = 2.0 * M_PI * hz * (double)i / (double)rate;
		ring[(head + (*len)++) % cap] = (int16_t)(7500.0 * env * (0.85 * sin(ph) + 0.15 * sin(2.0 * ph)));
	}
	size_t trail = (size_t)(rate * 20 / 1000);
	for (size_t i = 0; i < trail && *len < cap; i++)
		ring[(head + (*len)++) % cap] = 0;
	if (per > 0) {
		while (*len % per && *len < cap)
			ring[(head + (*len)++) % cap] = 0;
	}
}

void sco_wav_scale_tx(const int16_t *src, int step, int16_t *dst, size_t per)
{
	for (size_t i = 0; i < per; i++)
		dst[i] = (int16_t)(src[i * (size_t)step] * 0.45);
}

double sco_skip_s;
/* A cue (sco_cue.h) written into the headset in one go, as 60-byte packets in the link's codec. */
static void cue_play(int fd, int cue)
{
	ScoTx tx;
	int rate = sco_tx_rate(), per = sco_tx_samples();
	int16_t buf[SCO_CUE_MAX + MSBC_SAMPLES];
	size_t len = sco_cue_pcm(cue, rate, buf, SCO_CUE_MAX);

	while (per > 0 && len % (size_t)per)
		buf[len++] = 0;
	sco_tx_init(&tx);
	for (size_t i = 0; per > 0 && i + (size_t)per <= len; i += (size_t)per) {
		uint8_t air[60];

		sco_tx_packet(&tx, buf + i, air);
		if (write(fd, air, 60) != 60)
			break;
	}
	if (tx.wide)
		msbc_enc_free(&tx.msbc);
}
/* One program at a time has the call audio: the recorder says `done` as soon as the memo is whole and
 * goes on to play the end beeps and close the link, and a call begun in that moment (the card's Start a
 * conversation) would find the audio up, then have it closed under it. So: a lock held from before the open until
 * after the close (or the program's end); the next one waits up to 8 s and refuses if the lock never frees. */
#define SCO_LOCK "/tmp/cyberslate/sco.lock"
static int lock_fd = -1;
static int sco_lock(void)
{
	if (lock_fd < 0) {
		if (mkdir("/tmp/cyberslate", 0777) == 0) chmod("/tmp/cyberslate", 01777);
		lock_fd = open(SCO_LOCK, O_RDWR | O_CREAT | O_CLOEXEC, 0600);
	}
	if (lock_fd < 0) return -1;
	int locked = 0;
	for (double t0 = sco_now(); !sco_abort; ) {
		if (flock(lock_fd, LOCK_EX | LOCK_NB) == 0) { locked = 1; break; }
		if (sco_now() - t0 >= 8.0) break;
		usleep(50000);
	}
	if (!locked) {
		if (!sco_abort) dprintf(1, "err another microphone session is active\n");
		close(lock_fd);
		lock_fd = -1;
		return -1;
	}
	return 0;
}
static void sco_unlock(void)
{
	if (lock_fd >= 0)
		close(lock_fd);
	lock_fd = -1;
}

/* A2DP suspended, SCO opened, the device opened, the start's beep: the fd, or -1 (SCO closed again) */
static int open_btd(char *addr, const char *addr_arg, int beep);
static int open_locked(char *addr, const char *addr_arg, int beep)
{
	if (sco_lock() < 0)
		return -1;
	int fd = open_btd(addr, addr_arg, beep);
	if (fd < 0)
		sco_unlock();
	return fd;
}
static int open_btd(char *addr, const char *addr_arg, int beep)
{
	int s = btd_ctl_dial(200);
	if (s < 0) {
		dprintf(1, "err our Bluetooth stack isn't running\n");
		return -1;
	}
	if (write(s, "dump\n", 5) != 5) {
		close(s);
		return -1;
	}
	int slot_hfp[2] = {0, 0};
	int cur_sco_slot = 0, cur_sco_codec = 0;
	char slot_addr[2][24] = {"", ""};
	char buf[2048];
	size_t len = 0;
	int done = 0;
	double td = sco_now();
	while (!done && !sco_abort && sco_now() - td < 2.0) {
		ssize_t n = read(s, buf + len, sizeof buf - 1 - len);
		if (n <= 0) {
			if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR))
				continue;
			break;
		}
		len += (size_t)n;
		buf[len] = 0;
		char *nl;
		while ((nl = strchr(buf, '\n')) != NULL) {
			*nl = 0;
			int sid = 0, conn = 0, a2dp = 0, hfp = 0;
			char a[32] = "";
			if (buf[0] == 'M' && buf[1] == ' ') {
				int ms = 0, mc = 0;
				if (sscanf(buf + 2, "%d %d", &ms, &mc) == 2) {
					cur_sco_slot = ms;
					cur_sco_codec = mc;
				}
			} else if (buf[0] == 'L' && buf[1] == ' ' &&
			    sscanf(buf + 2, "%d %31s %d %d %d", &sid, a, &conn, &a2dp, &hfp) == 5 &&
			    (sid == 1 || sid == 2)) {
				slot_hfp[sid - 1] = hfp > 0;
				if (strcmp(a, "-") != 0)
					snprintf(slot_addr[sid - 1], sizeof slot_addr[0], "%s", a);
			} else if (!strcmp(buf, "END")) {
				done = 1;
			}
			size_t rem = len - (size_t)(nl - buf + 1);
			memmove(buf, nl + 1, rem);
			len = rem;
			buf[len] = 0;
		}
	}

	int want_slot = 0;
	const char *env_slot = getenv("SCO_SLOT");
	if (addr_arg && (!strcmp(addr_arg, "1") || !strcmp(addr_arg, "2")))
		want_slot = atoi(addr_arg);
	else if (addr_arg && strlen(addr_arg) >= 17) {
		if (!strcasecmp(slot_addr[0], addr_arg)) want_slot = 1;
		else if (!strcasecmp(slot_addr[1], addr_arg)) want_slot = 2;
	}
	if (!want_slot && env_slot && (env_slot[0] == '1' || env_slot[0] == '2'))
		want_slot = env_slot[0] - '0';
	if (!want_slot)
		want_slot = slot_hfp[0] ? 1 : slot_hfp[1] ? 2 : 0;

	if (!want_slot || !slot_hfp[want_slot - 1]) {
		close(s);
		dprintf(1, "err no headset connected for calls\n");
		return -1;
	}
	snprintf(addr, 18, "%s", slot_addr[want_slot - 1]);

	int got_open = 0, codec = (cur_sco_slot == want_slot && cur_sco_codec > 0) ? cur_sco_codec : 2;
	const char *narrow = getenv("SCO_NARROW");
	char cmd[80];
	int cn = snprintf(cmd, sizeof cmd, "subscribe\nmic open %d %s hold%s\n",
			  want_slot, (narrow && narrow[0] && narrow[0] != '0') ? "narrow" : "wide",
			  sco_nocall ? " nocall" : "");
	if (write(s, cmd, (size_t)cn) != cn) {
		close(s);
		dprintf(1, "err our Bluetooth stack isn't running\n");
		return -1;
	}

	len = 0;
	double t0 = sco_now();
	while (!sco_abort && !got_open && sco_now() - t0 < 6.0) {
		ssize_t n = read(s, buf + len, sizeof buf - 1 - len);
		if (n <= 0) {
			if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR))
				continue;
			break;
		}
		len += (size_t)n;
		buf[len] = 0;
		char *nl;
		while ((nl = strchr(buf, '\n')) != NULL) {
			*nl = 0;
			int sid = 0, c = 0;
			if (sscanf(buf, "event sco open %d %d", &sid, &c) == 2 && sid == want_slot) {
				codec = c;
				got_open = 1;
			} else if (!strcmp(buf, "ok sco open")) {
				got_open = 1;
			} else if (!strncmp(buf, "event sco err", 13)) {
				close(s);
				dprintf(1, "err the headset didn't open its microphone\n");
				return -1;
			}
			size_t rem = len - (size_t)(nl - buf + 1);
			memmove(buf, nl + 1, rem);
			len = rem;
			buf[len] = 0;
		}
	}
	if (sco_abort || !got_open) {
		if (!sco_abort)
			dprintf(1, "err the headset didn't open its microphone\n");
		if (write(s, "mic close\n", 10) < 0) {}
		close(s);
		return -1;
	}
	/* Stop receiving broadcasts on the held control socket; keeping it open ensures cyberslate-btd releases SCO
	 * automatically if this helper is killed or exits unexpectedly. */
	if (write(s, "unsubscribe\n", 12) < 0) {}

	int fd = open(SCO_DEV, O_RDWR);
	if (fd < 0) {
		dprintf(1, "err %s: %s\n", SCO_DEV, strerror(errno));
		if (write(s, "mic close\n", 10) < 0) {}
		close(s);
		return -1;
	}
	sco_ctl_fd = s;
	sco_wide = (codec == 2);
	ioctl(fd, SCO_BAND, sco_wide);
	sco_skip_s = 0;
	if (beep) {
		uint8_t b[32 * 8];
		int good = 0;
		double tb = sco_now();
		while (!sco_abort && good < 16 && sco_now() - tb < 3) {
			ssize_t r = read(fd, b, sizeof b);
			if (r <= 0 && errno != ETIMEDOUT && errno != EINTR)
				break;
			for (ssize_t i = 0; i + 32 <= r; i += 32)
				good = b[i + 30] | b[i + 31] ? good + 1 : 0;
		}
		if (sco_abort) {
			close(fd);
			if (write(sco_ctl_fd, "mic close\n", 10) < 0) {}
			close(sco_ctl_fd);
			sco_ctl_fd = -1;
			return -1;
		}
		if (beep == 1) {
			cue_play(fd, CUE_START);
			sco_skip_s = 0.48;
		}
	}
	return fd;
}

int sco_open(char *addr, const char *addr_arg) { return open_locked(addr, addr_arg, 1); }
int sco_open_warm(char *addr, const char *addr_arg) { return open_locked(addr, addr_arg, 2); }
int sco_open_quiet(char *addr, const char *addr_arg) { return open_locked(addr, addr_arg, 0); }

static void close_(int fd, const char *addr, int beep)
{
	(void)addr;
	if (beep == 1)
		cue_play(fd, CUE_END);
	else if (beep == 2)
		cue_play(fd, CUE_SENT);
	/* what is still in the driver plays out before the device closes: 18 packets at most (monza_sco.ko's
	 * SCO_TX_PACKER_BUF_NUM: 135 ms of mSBC), since a write waits for room, so the cue has almost finished by the
	 * time cue_play returns */
	usleep(250000);
	close(fd);
	const char *cmd = (beep == 2) ? "mic close keep" : "mic close";
	if (sco_ctl_fd >= 0) {
		btd_ctl_write_line(sco_ctl_fd, cmd);
		char r[64];
		btd_ctl_read_line(sco_ctl_fd, r, sizeof r, 200);
		close(sco_ctl_fd);
		sco_ctl_fd = -1;
	} else {
		btd_ctl_rpc(cmd, NULL, 0, 1000);
	}
	sco_unlock();
}
void sco_close(int fd, const char *addr) { close_(fd, addr, 1); }
void sco_close_quiet(int fd, const char *addr) { close_(fd, addr, 0); }
void sco_close_sent(int fd, const char *addr) { close_(fd, addr, 2); }

/* ---- a packet: decoded, or, when the chip marks it bad (~5 % of packets), the last good one again, half as loud each
 * time in a row (decoding the bad bits produces a click). The decoder skips bad bits and carries on from the last good
 * packet ----------------------------------------------------------------------------------------------------------- */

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
