/*
 * cvsd.h: Bluetooth's CVSD (Core spec Vol 2 Part B §9.2), 64 kbit/s ↔ 8 kHz PCM, for the headset mic
 * (2026-11-28, docs/plan-bt-mic.md). The air bits come lowest bit first in each byte off /dev/rossini_sco, as
 * Bluetooth sends every byte. Until 2026-11-30 this read the highest first: speech still came through, under
 * distortion about as loud as itself. The proof is in the captures (docs/review-2026-11-30-bt-audio.md): read lowest
 * first, a bit follows the one before it across a byte's edge exactly as it does inside a byte, and the decoded sound
 * stops at 4 kHz as an 8 kHz codec's must. Decoding runs the spec's decoder at 64 kHz, low-passes at 3.4 kHz and
 * keeps every 8th sample; encoding takes 8 kHz PCM up 8× (linear) and runs the spec's encoder.
 */
#ifndef CVSD_H
#define CVSD_H
#include <stddef.h>
#include <stdint.h>

#define CVSD_TAPS 63

typedef struct {
	double delta, xhat;
	unsigned hist;
	double ring[CVSD_TAPS];	/* the 64 kHz signal, for the low-pass */
	int pos, phase, every;	/* every: 64 kHz samples per output sample (8: 8 kHz, the default; 4: 16 kHz) */
} cvsd_dec;

typedef struct {
	double delta, xhat;
	unsigned hist;
	double last;		/* the previous 8 kHz sample, for the up-sampling */
} cvsd_enc;

void cvsd_dec_init(cvsd_dec *d);
void cvsd_dec_rate(cvsd_dec *d, int rate);	/* 8000 (the default) or 16000: the same 3.4 kHz band, sampled twice as often */
/* n bytes of air → n samples at 8 kHz (one byte is 8 bits is one sample), 2n at 16 kHz; returns the samples written */
size_t cvsd_decode(cvsd_dec *d, const uint8_t *in, size_t n, int16_t *out);

void cvsd_enc_init(cvsd_enc *e);
/* n 8 kHz samples → n bytes of air */
size_t cvsd_encode(cvsd_enc *e, const int16_t *in, size_t n, uint8_t *out);

#endif
