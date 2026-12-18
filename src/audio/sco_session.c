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
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <time.h>
#include <unistd.h>

#define SCO_BAND _IOW('S', 1, int)
#define BTD_SOCK "/var/run/cyberslate/btd.sock"

int sco_wide;
int sco_nocall;
volatile sig_atomic_t sco_abort;
static int sco_using_btd;
static int sco_ctl_fd = -1;

static int btd_connect_sock(void)
{
	if (access(BTD_SOCK, R_OK | W_OK) != 0)
		return -1;
	int s = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
	if (s < 0)
		return -1;
	struct sockaddr_un sa;
	memset(&sa, 0, sizeof sa);
	sa.sun_family = AF_UNIX;
	snprintf(sa.sun_path, sizeof sa.sun_path, "%s", BTD_SOCK);
	if (connect(s, (struct sockaddr *)&sa, sizeof sa) < 0) {
		close(s);
		return -1;
	}
	return s;
}

static int btd_send_oneshot(const char *cmd)
{
	int s = btd_connect_sock();
	if (s < 0)
		return -1;
	char b[128];
	int n = snprintf(b, sizeof b, "%s\n", cmd);
	int ok = write(s, b, (size_t)n) == n ? 0 : -1;
	struct timeval tv = {1, 0};
	setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);
	if (ok == 0) {
		char r[128];
		if (read(s, r, sizeof r) < 0) {}
	}
	close(s);
	return ok;
}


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
/* A short chime written into the headset in one go: N notes of HZ, MS long each, GAP_MS of silence after each. */
static void chime(int fd, const double *hz, const int *ms, int n, int gap_ms)
{
	ScoTx tx;
	int rate = sco_tx_rate(), per = sco_tx_samples();
	size_t fade = (size_t)(rate * 0.008), gap = (size_t)(rate * gap_ms / 1000);
	int16_t buf[4800];
	size_t len = 0;

	for (int k = 0; k < n; k++) {
		size_t m = (size_t)(rate * ms[k] / 1000);
		size_t fl = fade * 2 > m ? m / 2 : fade;

		for (size_t i = 0; i < m && len < sizeof buf / sizeof buf[0]; i++) {
			double env = i < fl ? 0.5 - 0.5 * cos(M_PI * (double)i / (double)fl)
				   : i >= m - fl ? 0.5 - 0.5 * cos(M_PI * (double)(m - 1 - i) / (double)fl)
				   : 1.0;

			buf[len++] = (int16_t)(7000.0 * env * sin(2.0 * M_PI * hz[k] * (double)i / (double)rate));
		}
		for (size_t i = 0; i < gap && len < sizeof buf / sizeof buf[0]; i++)
			buf[len++] = 0;
	}
	while (len % (size_t)per && len < sizeof buf / sizeof buf[0])
		buf[len++] = 0;
	sco_tx_init(&tx);
	for (size_t i = 0; i + (size_t)per <= len; i += (size_t)per) {
		uint8_t air[60];

		sco_tx_packet(&tx, buf + i, air);
		if (write(fd, air, 60) != 60)
			break;
	}
	if (tx.wide)
		msbc_enc_free(&tx.msbc);
}
/* Active-recording start chime: rising two-note C5->G5 matching cyberslate_call.c cue(1) and cyberslate_mic.c. */
static void start_chime(int fd)
{
	static const double HZ[2] = {523.25, 783.99};
	static const int MS[2] = {70, 90};

	chime(fd, HZ, MS, 2, 20);
}
/* "Sent": E5 -> G5 -> C6, cyberslate_call.c's cue_send. What was said goes on to another program, which listens next. */
static void sent_chime(int fd)
{
	static const double HZ[3] = {659.25, 783.99, 1046.50};
	static const int MS[3] = {55, 55, 95};

	chime(fd, HZ, MS, 3, 15);
}
/* One program at a time has the call audio: the recorder says `done` as soon as the memo is whole and
 * goes on to play the end beeps and close the link, and a call begun in that moment (the card's Start a
 * conversation) would find the audio up, then have it closed under it. So: a lock held from before the open until
 * after the close (or the program's end); the next one waits for it, 8 s at most */
#define SCO_LOCK "/tmp/cyberslate/sco.lock"
static int lock_fd = -1;
static int sco_lock(void)
{
	if (lock_fd < 0) {
		if (mkdir("/tmp/cyberslate", 0777) == 0) chmod("/tmp/cyberslate", 01777);
		lock_fd = open(SCO_LOCK, O_RDWR | O_CREAT | O_CLOEXEC, 0600);
	}
	for (double t0 = sco_now(); lock_fd >= 0 && !sco_abort && flock(lock_fd, LOCK_EX | LOCK_NB) && sco_now() - t0 < 8;)
		usleep(50000);
	return sco_abort ? -1 : 0;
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
	if (sco_lock() < 0) {
		sco_unlock();
		return -1;
	}
	int fd = open_(addr, addr_arg, beep);

	if (fd < 0)
		sco_unlock();
	return fd;
}
static int open_btd(char *addr, const char *addr_arg, int beep)
{
	int s = btd_connect_sock();
	if (s < 0)
		return -2;
	struct timeval tv = {0, 200000};
	setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);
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
	sco_using_btd = 1;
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
			sco_using_btd = 0;
			return -1;
		}
		if (beep == 1) {
			start_chime(fd);
			sco_skip_s = 0.48;
		}
	}
	return fd;
}

static int open_(char *addr, const char *addr_arg, int beep)
{
	if (access(BTD_SOCK, R_OK | W_OK) == 0) {
		int r = open_btd(addr, addr_arg, beep);
		if (r != -2)
			return r;
	}
	sco_using_btd = 0;
	char line[64];
	const char *mode;
	long mark;
	int fd;

	if (addr_arg)
		snprintf(addr, 18, "%s", addr_arg);
	else if (sco_last_addr(addr)) {
		/* not connected for calls: cyberslate-hfp asks the headset that is here for music (it does so by itself within
		 * seconds of one arriving; this is for a recording started before that) */
		mark = sco_log_size();
		sco_hfp("connect");
		for (double t0 = sco_now(); !sco_abort && !sco_log_has(" conn 3 ", mark); usleep(100000))
			if (sco_log_has("err connect: no headset", mark)) {
				dprintf(1, "err no headset connected for calls\n");
				return -1;
			} else if (sco_now() - t0 > 10) {
				dprintf(1, "err the headphones didn't connect for calls: are they on?\n");
				return -1;
			}
		if (sco_abort)
			return -1;
		if (sco_last_addr(addr)) {
			dprintf(1, "err no headset connected for calls\n");
			return -1;
		}
	}
	mark = sco_log_size();
	/* diagnostic override: SCO_MODE=call opens it as a phone call would, =vr as voice recognition */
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
	for (double t0 = sco_now(); !sco_abort && !sco_log_has("audio 2 ", mark); usleep(20000))
		if (sco_now() - t0 > 6) {
			dprintf(1, "err the headset didn't open its microphone\n");
			goto fail;
		}
	if (sco_abort)
		goto fail;
	fd = open(SCO_DEV, O_RDWR);
	if (fd < 0) {
		dprintf(1, "err %s: %s\n", SCO_DEV, strerror(errno));
		goto fail;
	}
	sco_wide = sco_log_has(" codec 2 ", mark);	/* cyberslate-hfp agreed mSBC with the headset for this link */
	ioctl(fd, SCO_BAND, sco_wide);
	sco_skip_s = 0;
	if (beep) {
		/* Wait for the headset's microphone to actually send before playing the start beep: 16 packets in a row
		 * marked valid (60 ms), or 3 s after the link at most. The OpenMove sends within 0.2 s of the link; the
		 * OpenRun only after 1.3 s, and plays nothing on the speaker until then either. */
		uint8_t b[32 * 8];
		int good = 0;
		double t0 = sco_now();

		while (!sco_abort && good < 16 && sco_now() - t0 < 3) {
			ssize_t r = read(fd, b, sizeof b);

			if (r <= 0 && errno != ETIMEDOUT && errno != EINTR)
				break;
			for (ssize_t i = 0; i + 32 <= r; i += 32)
				good = b[i + 30] | b[i + 31] ? good + 1 : 0;
		}
		if (sco_abort) {
			close(fd);
			goto fail;
		}
		if (getenv("SCO_DEBUG"))	/* (by hand: where a start's time went) */
			dprintf(2, "start: the microphone %s, the beep %.2f s after the device opened\n",
				good >= 16 ? "sending" : "never valid", sco_now() - t0);
		if (beep == 1) {
			start_chime(fd);
			/* the chime leaks back through the microphone: written in one go (the driver buffers 18 packets, 135 ms,
			 * before a write waits), it rings out ~0.48 s for the 0.20 s two-note chime */
			sco_skip_s = 0.48;
		}
	}
	return fd;
fail:
	snprintf(line, sizeof line, "noaudio %s", addr);
	sco_hfp(line);
	return -1;
}

int sco_open(char *addr, const char *addr_arg) { return open_locked(addr, addr_arg, 1); }
int sco_open_warm(char *addr, const char *addr_arg) { return open_locked(addr, addr_arg, 2); }
int sco_open_quiet(char *addr, const char *addr_arg) { return open_locked(addr, addr_arg, 0); }

static void close_(int fd, const char *addr, int beep)
{
	char line[64];
	static const double end_tones[] = {660, 0, 440};

	if (beep == 1)
		sco_cue(fd, end_tones, 3);
	else if (beep == 2)
		sent_chime(fd);
	/* what is still in the driver plays out before the device closes: 18 packets at most (rossini_sco.c's
	 * SCO_TX_PACKER_BUF_NUM: 135 ms of mSBC), since a write waits for room, so the cue has almost finished by the
	 * time sco_cue returns */
	usleep(250000);
	close(fd);
	if (sco_using_btd) {
		if (sco_ctl_fd >= 0) {
			if (write(sco_ctl_fd, "mic close\n", 10) < 0) {}
			close(sco_ctl_fd);
			sco_ctl_fd = -1;
		} else {
			btd_send_oneshot("mic close");
		}
		sco_using_btd = 0;
		sco_unlock();
		return;
	}
	snprintf(line, sizeof line, "noaudio %s", addr);
	sco_hfp(line);
	/* voice recognition off as well (+BVRA: 0), whoever turned it on: holding the headset's voice button latches VR
	 * on in the headset, and closing audio alone leaves it latched so the next hold sends AT+BVRA=0 ("off") instead
	 * of starting a new session */
	snprintf(line, sizeof line, "%s %s", getenv("SCO_MODE") && !strcmp(getenv("SCO_MODE"), "call") ? "endcall" : "novr", addr);
	sco_hfp(line);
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
