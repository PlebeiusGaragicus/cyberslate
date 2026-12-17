/*
 * sco_dict.c — live 16 kHz dictation WAV recorder (150 Hz high-pass, envelope AGC, soft limiter) and SCO TX tone
 * synthesis. Matches cyberslate_mic.c's MIC_NO_CLEAN path without importing any stdio data symbols.
 */
#define _GNU_SOURCE
#include "sco_dict.h"
#include "sco_session.h"

#include <fcntl.h>
#include <math.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#define SD_MAX_GAIN 63.1                 /* +36 dB */
#define SD_TARGET 16384.0                /* -6 dBFS before post-gain */
#define SD_KNEE (0.85 * SD_TARGET)
#define SD_HEAD (SD_TARGET - SD_KNEE)
#define SD_ENV_TARGET (0.20 * SD_TARGET)
#define SD_ENV_ALPHA 0.00208116          /* ~30 ms envelope at 16 kHz */
#define SD_ATTACK 0.99956817             /* -60 dB/s on sustained loud speech */
#define SD_RELEASE 1.00000720            /* +1.0 dB/s recovery */
#define SD_POST 1.6                      /* post-gain to ~-1 dBFS */
#define SD_SYNC_S 2.0

static void sd_header(int fd, long long n, int final)
{
	uint8_t h[44];

	sco_wav_header(h, 16000, (uint32_t)n);
	if (pwrite(fd, h, 44, 0) != 44)
		return;
	if (final)
		fsync(fd);
	else
		fdatasync(fd);
}

int sco_dict_start(ScoDict *d, const char *path, double max_s, double skip_s)
{
	int fd = open(path, O_RDWR | O_CREAT | O_TRUNC, 0600);

	if (fd < 0)
		return -1;
	memset(d, 0, sizeof *d);
	d->fd = fd;
	snprintf(d->path, sizeof d->path, "%s", path);
	d->a = exp(-2 * M_PI * 150.0 / 16000.0);
	d->gain = SD_MAX_GAIN;
	d->skip = (long long)(skip_s * 16000.0);
	d->max_s = max_s > 0 ? max_s : 120.0;
	d->t0 = d->synced = sco_now();
	mic_wave_init(&d->wave);
	if (ftruncate(fd, 0) || lseek(fd, 44, SEEK_SET) != 44) {
		close(fd);
		unlink(path);
		d->fd = -1;
		return -1;
	}
	sd_header(fd, 0, 0);
	d->on = 1;
	return 0;
}

int sco_dict_feed(ScoDict *d, const int16_t *pcm, size_t m, char *wave_out, size_t wave_cap)
{
	int16_t out[SCO_RX_MAX * 16];
	size_t k = 0;

	if (wave_out && wave_cap)
		wave_out[0] = 0;
	if (!d->on || d->fd < 0)
		return 0;
	mic_wave_feed(&d->wave, pcm, m);
	if (wave_out && wave_cap > 1 && sco_now() - d->last_wave >= WAVE_S) {
		int wn = mic_wave_line(&d->wave, wave_out, wave_cap - 1);

		if (wn >= 0)
			wave_out[wn] = 0;
		d->last_wave = sco_now();
	}
	for (size_t i = 0; i < m; i++) {
		d->y1 = d->a * (d->y1 + pcm[i] - d->x1);
		d->x1 = pcm[i];
		if (d->in++ < d->skip)
			continue;
		d->env += SD_ENV_ALPHA * (fabs(d->y1) - d->env);
		if (d->env * d->gain > SD_ENV_TARGET) {
			double want = SD_ENV_TARGET / d->env;

			d->gain = fmax(want, d->gain * SD_ATTACK);
		} else if (d->gain < SD_MAX_GAIN) {
			d->gain = fmin(SD_MAX_GAIN, d->gain * SD_RELEASE);
		}
		double v = d->y1 * d->gain, av = fabs(v);

		if (av > SD_KNEE)
			v = copysign(SD_KNEE + SD_HEAD * tanh((av - SD_KNEE) / SD_HEAD), v);
		out[k++] = (int16_t)lrint(fmax(-32767.0, fmin(32767.0, v * SD_POST)));
		if (k == sizeof out / sizeof out[0]) {
			if (write(d->fd, out, k * 2) != (ssize_t)(k * 2))
				return -1;
			d->n += (long long)k;
			k = 0;
		}
	}
	if (k) {
		if (write(d->fd, out, k * 2) != (ssize_t)(k * 2))
			return -1;
		d->n += (long long)k;
	}
	if (sco_now() - d->synced >= SD_SYNC_S) {
		sd_header(d->fd, d->n, 0);
		d->synced = sco_now();
	}
	return d->max_s > 0 && sco_now() - d->t0 >= d->max_s ? 1 : 0;
}

int sco_dict_finish(ScoDict *d, int keep, double *secs_out)
{
	if (secs_out)
		*secs_out = 0;
	if (!d->on)
		return 0;
	d->on = 0;
	if (keep && d->fd >= 0 && d->n > 0) {
		sd_header(d->fd, d->n, 1);
		close(d->fd);
		d->fd = -1;
		if (secs_out)
			*secs_out = (double)d->n / 16000.0;
		return 1;
	}
	if (d->fd >= 0) {
		close(d->fd);
		d->fd = -1;
	}
	if (d->path[0])
		unlink(d->path);
	return 0;
}

void sco_tone_push(int16_t *q, size_t qcap, size_t head, size_t *len, int rate, double hz, int ms, double amp)
{
	size_t n = (size_t)((double)rate * ms / 1000.0);
	size_t fade = (size_t)(rate * 0.008);

	if (fade * 2 > n)
		fade = n / 2;
	for (size_t i = 0; i < n && *len < qcap; i++) {
		double s = 0;

		if (hz > 0) {
			double env = i < fade ? 0.5 - 0.5 * cos(M_PI * (double)i / (double)fade)
				   : i >= n - fade ? 0.5 - 0.5 * cos(M_PI * (double)(n - 1 - i) / (double)fade)
				   : 1.0;

			s = amp * env * sin(2.0 * M_PI * hz * (double)i / (double)rate);
		}
		q[(head + (*len)++) % qcap] = (int16_t)s;
	}
}

void sco_tone_pad(int16_t *q, size_t qcap, size_t head, size_t *len, size_t per)
{
	if (!per)
		return;
	while (*len % per && *len < qcap)
		q[(head + (*len)++) % qcap] = 0;
}

void sco_dict_cue_start(int16_t *q, size_t qcap, size_t head, size_t *len, int rate, size_t per)
{
	/* Rising C5->G5 chime: unified active-recording signal across voice chat, Journal, record(), and dictation. */
	sco_tone_push(q, qcap, head, len, rate, 523.25, 70, 7000.0);
	sco_tone_push(q, qcap, head, len, rate, 0.0, 20, 0.0);
	sco_tone_push(q, qcap, head, len, rate, 783.99, 90, 7000.0);
	sco_tone_push(q, qcap, head, len, rate, 0.0, 20, 0.0);
	sco_tone_pad(q, qcap, head, len, per);
}

void sco_dict_cue_end(int16_t *q, size_t qcap, size_t head, size_t *len, int rate, size_t per)
{
	sco_tone_push(q, qcap, head, len, rate, 660.0, 180, 4500.0);
	sco_tone_push(q, qcap, head, len, rate, 0.0, 70, 0.0);
	sco_tone_push(q, qcap, head, len, rate, 440.0, 200, 4500.0);
	sco_tone_pad(q, qcap, head, len, per);
}
