/*
 * audio_fx.h — Overcast's two effects for rossini-play (audio_fx.c, 2026-11-08; docs/proposal-podcasts.md):
 * Smart Speed (pauses shortened) and Voice Boost (loudness evened). Plain C: tools/fx-test.c runs it on the Mac.
 */
#ifndef ROSSINI_AUDIO_FX_H
#define ROSSINI_AUDIO_FX_H

#include <stdint.h>

#define FX_MAXWIN 960   /* frames in a 10 ms window, up to 96 kHz */
typedef struct {
	int smart, boost, rate, win;
	double floor, env, gain;       /* the quiet floor, the level, the gain applied (Voice Boost) */
	int quiet_ms;                  /* the pause so far */
	double saved_ms;               /* source time left out (Smart Speed), since fx_init */
	float hx[2], hy[2], ha;        /* the high-pass's state */
	int16_t carry[2 * FX_MAXWIN];  /* less than a window, kept for the next call */
	int ncarry;
} AudioFx;

void fx_init(AudioFx *f, int rate);
void fx_reset(AudioFx *f);   /* a new place: the pause and what's carried go (the levels stay) */
/* N stereo frames IN → OUT (room for N + a window): pauses shortened, loudness evened; the frames written */
int fx_run(AudioFx *f, const int16_t *in, int n, int16_t *out);

#endif
