/*
 * fx-test.c — rossini-play's Smart Speed and Voice Boost (rossini/src/helpers/audio_fx.c) run on an MP3, on the Mac
 * (2026-11-08): how much time Smart Speed leaves out, and Voice Boost's levels (speech RMS spread, peaks, clipping).
 *
 *   cc -O2 -I rossini/src/helpers -o BUILD/fx-test tools/fx-test.c rossini/src/helpers/audio_fx.c -lm
 *   BUILD/fx-test EPISODE.mp3 [smart] [boost] [OUT.wav]
 */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MINIMP3_IMPLEMENTATION
#include "third_party/minimp3_ex.h"
#include "../rossini/src/helpers/audio_fx.h"

#define MAXSEC 40000
typedef struct { double sum2; long n; int peak; long hot; float sec[MAXSEC]; int nsec; double wsum; long wn; } Stat;
static void stat_add(Stat *s, const int16_t *p, int frames, int rate) {
	for (int i = 0; i < 2 * frames; i++) {
		int a = abs(p[i]);
		s->sum2 += (double)p[i] * p[i], s->n++;
		if (a > s->peak) s->peak = a;
		if (a > 29204) s->hot++;   /* above −1 dBFS */
		s->wsum += (double)p[i] * p[i], s->wn++;
		if (s->wn >= 2 * rate) {   /* (each second's level: the spread between quiet and loud speech) */
			double r = sqrt(s->wsum / s->wn) / 32768.0, db = 20 * log10(r + 1e-9);
			if (db > -45 && s->nsec < MAXSEC) s->sec[s->nsec++] = (float)db;
			s->wsum = 0, s->wn = 0;
		}
	}
}
static int fcmp(const void *a, const void *b) { float x = *(const float *)a, y = *(const float *)b; return (x > y) - (x < y); }
static void stat_print(const char *what, Stat *s) {
	qsort(s->sec, (size_t)s->nsec, sizeof(float), fcmp);
	float *v = s->sec;
	int n = s->nsec ? s->nsec : 1;
	printf("  %s RMS %.1f dBFS; seconds of sound: 10%% %.1f, 50%% %.1f, 90%% %.1f dBFS (spread %.1f dB); peak %d, %.3f%% above -1 dBFS\n",
	       what, 20 * log10(sqrt(s->sum2 / s->n) / 32768), v[n / 10], v[n / 2], v[n * 9 / 10], v[n * 9 / 10] - v[n / 10], s->peak,
	       100.0 * s->hot / s->n);
}
static void wav_header(FILE *f, int rate, long frames) {
	unsigned char h[44];
	long data = frames * 4;
	memcpy(h, "RIFF", 4), *(uint32_t *)(h + 4) = (uint32_t)(36 + data), memcpy(h + 8, "WAVEfmt ", 8);
	*(uint32_t *)(h + 16) = 16, *(uint16_t *)(h + 20) = 1, *(uint16_t *)(h + 22) = 2, *(uint32_t *)(h + 24) = (uint32_t)rate;
	*(uint32_t *)(h + 28) = (uint32_t)rate * 4, *(uint16_t *)(h + 32) = 4, *(uint16_t *)(h + 34) = 16;
	memcpy(h + 36, "data", 4), *(uint32_t *)(h + 40) = (uint32_t)data;
	fwrite(h, 1, 44, f);
}
int main(int argc, char **argv) {
	if (argc < 2) { fprintf(stderr, "usage: fx-test EPISODE.mp3 [smart] [boost] [OUT.wav]\n"); return 2; }
	mp3dec_ex_t d;
	if (mp3dec_ex_open(&d, argv[1], MP3D_SEEK_TO_BYTE)) { fprintf(stderr, "can't open %s\n", argv[1]); return 1; }
	AudioFx fx;
	memset(&fx, 0, sizeof(fx));
	for (int i = 2; i < argc; i++) fx.smart |= !strcmp(argv[i], "smart"), fx.boost |= !strcmp(argv[i], "boost");
	int rate = d.info.hz, ch = d.info.channels;
	fx_init(&fx, rate);
	const char *wav = argc > 2 && strstr(argv[argc - 1], ".wav") ? argv[argc - 1] : NULL;
	FILE *w = wav ? fopen(wav, "wb") : NULL;
	if (w) wav_header(w, rate, 0);
	static int16_t raw[4096 * 2], in[4096 * 2], out[(4096 + FX_MAXWIN) * 2];
	long fin = 0, fout = 0;
	static Stat si, so;
	double glo = 99, ghi = 0;
	size_t got;
	while ((got = mp3dec_ex_read(&d, raw, (size_t)2205 * ch) / ch) > 0) {
		for (size_t i = 0; i < got; i++) in[2 * i] = raw[i * ch], in[2 * i + 1] = raw[i * ch + (ch > 1)];
		int n = fx_run(&fx, in, (int)got, out);
		stat_add(&si, in, (int)got, rate), stat_add(&so, out, n, rate);
		if (fin > (long)rate * 10) glo = fx.gain < glo ? fx.gain : glo, ghi = fx.gain > ghi ? fx.gain : ghi;
		if (w) fwrite(out, 4, (size_t)n, w);
		fin += (long)got, fout += n;
	}
	if (w) fseek(w, 0, SEEK_SET), wav_header(w, rate, fout), fclose(w);
	double din = (double)fin / rate, dout = (double)fout / rate;
	printf("%s: smart %d boost %d\n", argv[1], fx.smart, fx.boost);
	printf("  length %.1f min → %.1f min: %.1f min left out (%.1f%%), saved_ms %.0f\n", din / 60, dout / 60, (din - dout) / 60,
	       100 * (din - dout) / din, fx.saved_ms);
	stat_print("in: ", &si), stat_print("out:", &so);
	printf("  floor %.1f dBFS at the end; boost's gain %.1f…%.1f dB\n", 20 * log10(fx.floor), 20 * log10(glo), 20 * log10(ghi));
	mp3dec_ex_close(&d);
	return 0;
}
