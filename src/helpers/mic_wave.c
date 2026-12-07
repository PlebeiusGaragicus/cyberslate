/*
 * mic_wave.c — the microphone's sound as a line of numbers (mic_wave.h): how loud, and where in the voice's range.
 *
 * Every 512 samples (32 ms) are looked at once: a Hann window, an FFT, the energy in each quarter octave from 200 Hz
 * to 6.4 kHz. Between two lines a band keeps its loudest look and the sound its loudest sample.
 *
 * How loud is measured against the room: the headset's own noise is the floor (the quietest line so far, let up
 * 1 dB in 3 s so a noisy start is forgotten), 0 is 6 dB over it and 99 is 34 dB over that. (The OpenRun,
 * recon/bt-mic/read-2026-11-30.s16: 36–40 dB of noise, speech at 60–80, as 20·log10 of the sample.)
 * The bands share that out: each is the loudness × (its part of the loudest band's) ^ 0.6, so a quiet word is a small
 * shape and a loud one a big one, whatever the headset's gain. A band falls back to 55 % a line, not at once.
 */
#include "mic_wave.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

#define RATE 16000.0
#define F_LO 200.0
#define OCTAVES 5.0	/* 200 Hz … 6.4 kHz */
#define FLOOR_START 40.0
#define ABOVE_FLOOR 6.0	/* dB over the room's noise: nothing shows below it */
#define RANGE 34.0	/* dB from nothing to full */
#define FALL 0.55

void mic_wave_init(MicWave *w)
{
	memset(w, 0, sizeof *w);
	w->a = exp(-2 * M_PI * 150.0 / RATE);
	w->floor_db = FLOOR_START;
}

static void fft(float *re, float *im, int n)	/* in place, n a power of two */
{
	for (int i = 1, j = 0; i < n; i++) {
		int bit = n >> 1;

		for (; j & bit; bit >>= 1)
			j ^= bit;
		j ^= bit;
		if (i < j) {
			float t = re[i];

			re[i] = re[j], re[j] = t;
			t = im[i], im[i] = im[j], im[j] = t;
		}
	}
	for (int len = 2; len <= n; len <<= 1) {
		double ang = -2 * M_PI / len;
		float wr = (float)cos(ang), wi = (float)sin(ang);

		for (int i = 0; i < n; i += len) {
			float cr = 1, ci = 0;

			for (int k = 0; k < len / 2; k++) {
				float ur = re[i + k], ui = im[i + k];
				float vr = re[i + k + len / 2] * cr - im[i + k + len / 2] * ci;
				float vi = re[i + k + len / 2] * ci + im[i + k + len / 2] * cr;
				float nr = cr * wr - ci * wi;

				re[i + k] = ur + vr, im[i + k] = ui + vi;
				re[i + k + len / 2] = ur - vr, im[i + k + len / 2] = ui - vi;
				ci = cr * wi + ci * wr, cr = nr;
			}
		}
	}
}

static void look(MicWave *w)
{
	static float hann[WAVE_WIN];
	float re[WAVE_WIN], im[WAVE_WIN];
	double hz = RATE / WAVE_WIN;

	if (hann[1] == 0)
		for (int i = 0; i < WAVE_WIN; i++)
			hann[i] = (float)(0.5 - 0.5 * cos(2 * M_PI * i / WAVE_WIN));
	for (int i = 0; i < WAVE_WIN; i++)
		re[i] = w->win[i] * hann[i], im[i] = 0;
	fft(re, im, WAVE_WIN);
	for (int b = 0; b < WAVE_BANDS; b++) {
		int k0 = (int)(F_LO * pow(2, OCTAVES * b / WAVE_BANDS) / hz + 0.5);
		int k1 = (int)(F_LO * pow(2, OCTAVES * (b + 1) / WAVE_BANDS) / hz + 0.5);
		double e = 0;

		if (k1 <= k0)
			k1 = k0 + 1;
		for (int k = k0; k < k1 && k < WAVE_WIN / 2; k++)
			e += (double)re[k] * re[k] + (double)im[k] * im[k];
		e = sqrt(e);
		if (e > w->band[b])
			w->band[b] = e;
	}
}

void mic_wave_feed(MicWave *w, const int16_t *pcm, size_t n)
{
	for (size_t i = 0; i < n; i++) {
		w->y1 = w->a * (w->y1 + pcm[i] - w->x1);
		w->x1 = pcm[i];
		if (fabs(w->y1) > w->peak)
			w->peak = fabs(w->y1);
		w->win[w->have++] = (float)w->y1;
		if (w->have == WAVE_WIN)
			look(w), w->have = 0;
	}
}

int mic_wave_line(MicWave *w, char *out, size_t cap)
{
	double db = 20 * log10(w->peak + 1), top = 0, loud;
	int n;

	if (w->peak > 0) {	/* (a line with no samples in it says nothing of the room) */
		w->floor_db = fmin(w->floor_db + WAVE_S / 3, db);
		if (w->floor_db < 20)
			w->floor_db = 20;
	}
	loud = fmax(0, fmin(1, (db - w->floor_db - ABOVE_FLOOR) / RANGE));
	for (int b = 0; b < WAVE_BANDS; b++)
		if (w->band[b] > top)
			top = w->band[b];
	n = snprintf(out, cap, "wave %d", (int)(loud * 99 + 0.5));
	for (int b = 0; b < WAVE_BANDS; b++) {
		double v = top > 0 ? loud * pow(w->band[b] / top, 0.6) : 0;

		if (v < w->shown[b] * FALL)
			v = w->shown[b] * FALL;
		w->shown[b] = v;
		w->band[b] = 0;
		if (n > 0 && (size_t)n < cap)
			n += snprintf(out + n, cap - (size_t)n, " %d", (int)(v * 99 + 0.5));
	}
	w->peak = 0;
	return n;
}
