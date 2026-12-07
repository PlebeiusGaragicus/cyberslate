/*
 * mic_wave.h — what the microphone hears, as a picture's numbers (2026-12-02): dictation's glyph (dictate.c) moves
 * with them. rossini-mic's `record` feeds it the samples as they come and, with MIC_WAVE set, writes a line of it
 * WAVE_S apart:
 *
 *   wave L B0 … B19     L: how loud, 0–99 (0: the room's own noise, 99: a raised voice);
 *                       B: the sound's 20 bands, 200 Hz … 6.4 kHz a quarter octave each, 0–99: L shared out by how
 *                       much of the sound is in each (the loudest band is L), falling back over a few lines
 */
#ifndef ROSSINI_MIC_WAVE_H
#define ROSSINI_MIC_WAVE_H
#include <stddef.h>
#include <stdint.h>

#define WAVE_BANDS 20
#define WAVE_WIN 512	/* samples a look (32 ms at 16 kHz) */
#define WAVE_S 0.18	/* a line this often: as fast as the panel takes a frame (A2 ~120–160 ms) */

typedef struct {
	float win[WAVE_WIN];
	int have;
	double a, x1, y1;		/* the rumble out (150 Hz), as the recording's */
	double peak;			/* the loudest sample since the last line */
	double band[WAVE_BANDS];	/* each band's loudest look since the last line */
	double floor_db;		/* the quietest the room has been */
	double shown[WAVE_BANDS];
} MicWave;

void mic_wave_init(MicWave *w);
void mic_wave_feed(MicWave *w, const int16_t *pcm, size_t n);	/* 16 kHz */
int mic_wave_line(MicWave *w, char *out, size_t cap);	/* the line (no newline) since the last one; its length */
#endif
