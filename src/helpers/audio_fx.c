/*
 * audio_fx.c — Smart Speed and Voice Boost (2026-11-08; the user: "I like Overcast where it also removes silences").
 *
 * The audio is taken 10 ms at a time (a window). Its level (RMS, after an 80 Hz high-pass) is compared with a quiet
 * threshold that follows the recording: four times its noise floor (the floor falls at once to a quieter window and
 * creeps up ~10% a second), kept between −48 and −30 dBFS.
 *   Smart Speed: a pause is kept for its first 200 ms; the rest of it is left out (and counted: saved_ms). Words are
 *   never touched, and a short pause never shortened, so speech keeps its rhythm, only quicker between thoughts.
 *   Voice Boost: the level, smoothed (rising in ~30 ms, falling in ~500 ms), is brought toward −18 dBFS by a gain
 *   between −6 and +12 dB that moves a tenth of the way each window; in a pause the gain holds (noise isn't lifted);
 *   then a soft limiter above −2 dBFS. Off, the samples pass as they are.
 */
#include <math.h>
#include <string.h>

#include "audio_fx.h"

#define KEEP_MS 200
#define TARGET 0.125   /* ≈ −18 dBFS RMS */

void fx_init(AudioFx *f, int rate) {
	int smart = f->smart, boost = f->boost;
	memset(f, 0, sizeof(*f));
	f->smart = smart, f->boost = boost;
	f->rate = rate > 0 ? rate : 44100;
	f->win = f->rate / 100;
	if (f->win > FX_MAXWIN) f->win = FX_MAXWIN;
	f->floor = 0.003, f->env = TARGET, f->gain = 1;
	double rc = 1.0 / (2 * M_PI * 80), dt = 1.0 / f->rate;
	f->ha = (float)(rc / (rc + dt));
}
void fx_reset(AudioFx *f) { f->quiet_ms = 0, f->ncarry = 0; }

static float soft(float x) {   /* the limiter: as it is up to 0.8, then bending toward 1 */
	float a = fabsf(x);
	if (a <= 0.8f) return x;
	float y = 0.8f + 0.2f * tanhf((a - 0.8f) / 0.2f);
	return x < 0 ? -y : y;
}
/* one window W (stereo, f->win frames) → OUT; the frames written (0: left out) */
static int window(AudioFx *f, const int16_t *w, int16_t *out) {
	int n = f->win;
	float buf[2 * FX_MAXWIN];
	double sum = 0;
	for (int i = 0; i < n; i++)
		for (int c = 0; c < 2; c++) {   /* (the high-pass: rumble and hum don't count as speech) */
			float x = w[2 * i + c] / 32768.0f, y = f->ha * (f->hy[c] + x - f->hx[c]);
			f->hx[c] = x, f->hy[c] = y;
			buf[2 * i + c] = f->boost ? y : x;
			sum += (double)y * y;
		}
	double rms = sqrt(sum / (2 * n));
	if (rms < f->floor) f->floor = 0.9 * f->floor + 0.1 * rms;
	else f->floor *= 1.001;
	double thr = f->floor * 4;
	thr = thr < 0.004 ? 0.004 : thr > 0.03 ? 0.03 : thr;
	int quiet = rms < thr;
	f->quiet_ms = quiet ? f->quiet_ms + 10 : 0;
	if (f->smart && quiet && f->quiet_ms > KEEP_MS) { f->saved_ms += 1000.0 * n / f->rate; return 0; }
	if (!f->boost) { memcpy(out, w, sizeof(int16_t) * 2 * (size_t)n); return n; }
	double g0 = f->gain;
	if (!quiet) {   /* (the level: rising quickly, falling slowly; held in a pause) */
		double a = rms > f->env ? 0.3 : 0.02;
		f->env += (rms - f->env) * a;
		double want = TARGET / (f->env > 0.003 ? f->env : 0.003);
		want = want < 0.5 ? 0.5 : want > 4 ? 4 : want;
		f->gain += (want - f->gain) * 0.1;
	}
	float g = (float)g0, dg = (float)((f->gain - g0) / n);   /* (gliding across the window: no steps) */
	for (int i = 0; i < n; i++, g += dg) {
		out[2 * i] = (int16_t)lrintf(soft(buf[2 * i] * g) * 32767.0f);
		out[2 * i + 1] = (int16_t)lrintf(soft(buf[2 * i + 1] * g) * 32767.0f);
	}
	return n;
}
int fx_run(AudioFx *f, const int16_t *in, int n, int16_t *out) {
	if (!f->smart && !f->boost && !f->ncarry) { memcpy(out, in, sizeof(int16_t) * 2 * (size_t)n); return n; }
	int got = 0, i = 0;
	if (f->ncarry) {   /* (the window begun last time, filled first) */
		int need = f->win - f->ncarry, k = n < need ? n : need;
		memcpy(f->carry + 2 * f->ncarry, in, sizeof(int16_t) * 2 * (size_t)k);
		f->ncarry += k, i = k;
		if (f->ncarry < f->win) return 0;
		got += window(f, f->carry, out);
		f->ncarry = 0;
	}
	for (; i + f->win <= n; i += f->win) got += window(f, in + 2 * i, out + 2 * got);
	if (i < n) memcpy(f->carry, in + 2 * i, sizeof(int16_t) * 2 * (size_t)(n - i)), f->ncarry = n - i;
	return got;
}
