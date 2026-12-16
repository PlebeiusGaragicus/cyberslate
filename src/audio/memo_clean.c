/* memo_clean.c: see memo_clean.h */
#include "memo_clean.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "rnnoise.h"

#define FRAME 480          /* RNNoise's: 10 ms at 48 kHz */
#define TAPS 72            /* the up and down filters (48 kHz, cut at 7.2 kHz), a multiple of 3 */
#define DELAY (TAPS / 2)   /* … their delay, at 48 kHz */

struct MemoClean {
	DenoiseState *st;
	float fir[TAPS];
	float up[TAPS];        /* the 48 kHz input history (zeros between the 16 kHz samples), for the up filter */
	int up_pos;
	float frame[FRAME];    /* the 48 kHz frame being filled */
	int nframe;
	float dn[TAPS];        /* the denoised 48 kHz history, for the down filter */
	int dn_pos, dn_phase;
	long skip;             /* the filters' delay, not yet passed: those outputs aren't the signal yet */
	float vad;             /* RNNoise's voice probability for the last frame */
};

MemoClean *memo_clean_new(void)
{
	MemoClean *c = calloc(1, sizeof(*c));
	double g = 0;

	if (!c || !(c->st = rnnoise_create())) {
		free(c);
		return NULL;
	}
	for (int n = 0; n < TAPS; n++) {   /* windowed sinc, 7.2 kHz at 48 kHz (Hamming), unity at DC */
		double t = n - (TAPS - 1) / 2.0, fc = 7200.0 / 48000.0;
		double s = fabs(t) < 1e-9 ? 2 * fc : sin(2 * M_PI * fc * t) / (M_PI * t);

		c->fir[n] = (float)(s * (0.54 - 0.46 * cos(2 * M_PI * n / (TAPS - 1))));
		g += c->fir[n];
	}
	for (int n = 0; n < TAPS; n++)
		c->fir[n] = (float)(c->fir[n] / g);
	c->skip = 2L * DELAY / 3;   /* (in 16 kHz samples, both filters) */
	return c;
}

void memo_clean_free(MemoClean *c)
{
	if (!c)
		return;
	rnnoise_destroy(c->st);
	free(c);
}

static float conv(const float *hist, int pos, const float *fir)   /* the newest sample at pos - 1 */
{
	float acc = 0;

	for (int t = 0; t < TAPS; t++)
		acc += fir[t] * hist[(pos + t) % TAPS];
	return acc;
}

/* one 48 kHz sample into the frame; a full frame denoised and taken down to 16 kHz into OUT */
static size_t push48(MemoClean *c, float x, int16_t *out)
{
	size_t k = 0;

	c->frame[c->nframe++] = x;
	if (c->nframe < FRAME)
		return 0;
	c->nframe = 0;
	c->vad = rnnoise_process_frame(c->st, c->frame, c->frame);
	for (int i = 0; i < FRAME; i++) {
		c->dn[c->dn_pos] = c->frame[i];
		c->dn_pos = (c->dn_pos + 1) % TAPS;
		if (++c->dn_phase == 3) {
			float y = conv(c->dn, c->dn_pos, c->fir);

			c->dn_phase = 0;
			if (c->skip > 0) {
				c->skip--;
				continue;
			}
			out[k++] = (int16_t)lrintf(fmaxf(-32767.f, fminf(32767.f, y)));
		}
	}
	return k;
}

static size_t feed(MemoClean *c, float x, int16_t *out)
{
	size_t k = 0;

	for (int z = 0; z < 3; z++) {   /* up 3×: the sample, two zeros, filtered (×3 keeps the level) */
		c->up[c->up_pos] = z == 0 ? 3 * x : 0;
		c->up_pos = (c->up_pos + 1) % TAPS;
		k += push48(c, conv(c->up, c->up_pos, c->fir), out + k);
	}
	return k;
}

size_t memo_clean(MemoClean *c, const int16_t *in, size_t n, int16_t *out)
{
	size_t k = 0;

	for (size_t i = 0; i < n; i++)
		k += feed(c, in[i], out + k);
	return k;
}

size_t memo_clean_flush(MemoClean *c, int16_t *out)
{
	size_t k = 0;

	for (int i = 0; i < FRAME / 3 + TAPS; i++)
		k += feed(c, 0, out + k);
	return k;
}

float memo_clean_vad(const MemoClean *c) { return c->vad; }
