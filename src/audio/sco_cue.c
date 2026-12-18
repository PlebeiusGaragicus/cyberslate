/*
 * sco_cue.c — the microphone session's cues (sco_cue.h): the table of their notes and the one tone generator.
 */
#include <math.h>

#include "sco_cue.h"

typedef struct { double hz; int ms; } Note;   /* hz 0: silence */
static const struct { Note n[6]; int count; double amp; } CUES[CUE_COUNT] = {
	[CUE_START]      = {{{523.25, 70}, {0, 20}, {783.99, 90}, {0, 20}}, 4, 7000},
	[CUE_PAUSE]      = {{{783.99, 70}, {0, 20}, {523.25, 90}, {0, 20}}, 4, 7000},
	[CUE_SENT]       = {{{659.25, 55}, {0, 15}, {783.99, 55}, {0, 15}, {1046.50, 95}}, 5, 7000},
	[CUE_END]        = {{{660, 180}, {0, 70}, {440, 200}}, 3, 4500},
	[CUE_OFF_RECORD] = {{{783.99, 80}, {0, 25}, {659.25, 80}, {0, 25}, {523.25, 80}, {0, 25}}, 6, 7000},
	[CUE_ON_RECORD]  = {{{523.25, 80}, {0, 25}, {659.25, 80}, {0, 25}, {783.99, 80}, {0, 25}}, 6, 7000},
	[CUE_HERE]       = {{{659.25, 80}, {0, 25}, {659.25, 80}, {0, 25}}, 4, 7000},
};

size_t sco_cue_pcm(int cue, int rate, int16_t *out, size_t cap)
{
	size_t len = 0;

	if (cue < 0 || cue >= CUE_COUNT || rate <= 0)
		return 0;
	for (int k = 0; k < CUES[cue].count; k++) {
		const Note *nt = &CUES[cue].n[k];
		size_t n = (size_t)((double)rate * nt->ms / 1000.0), fade = (size_t)(rate * 0.008);   /* (8 ms in and out: no click) */

		if (fade * 2 > n)
			fade = n / 2;
		for (size_t i = 0; i < n && len < cap; i++) {
			double s = 0;

			if (nt->hz > 0) {
				double env = i < fade ? 0.5 - 0.5 * cos(M_PI * (double)i / (double)fade)
					   : i >= n - fade ? 0.5 - 0.5 * cos(M_PI * (double)(n - 1 - i) / (double)fade)
					   : 1.0;

				s = CUES[cue].amp * env * sin(2.0 * M_PI * nt->hz * (double)i / (double)rate);
			}
			out[len++] = (int16_t)s;
		}
	}
	return len;
}

void sco_cue_push(int16_t *q, size_t qcap, size_t head, size_t *len, int rate, size_t per, int cue)
{
	int16_t pcm[SCO_CUE_MAX];
	size_t n = sco_cue_pcm(cue, rate, pcm, SCO_CUE_MAX);

	for (size_t i = 0; i < n && *len < qcap; i++)
		q[(head + (*len)++) % qcap] = pcm[i];
	while (per && *len % per && *len < qcap)
		q[(head + (*len)++) % qcap] = 0;
}
