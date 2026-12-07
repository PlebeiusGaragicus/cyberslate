/*
 * mp4.h — an MP4/M4B/M4A's audio track, tags, cover and chapters (mp4.c, 2026-11-08: Audiobooks' phase 3). Plain C;
 * abook.c reads the tags, length and chapters, rossini-play the samples (decoded there by FAAD2).
 */
#ifndef KAPPS_MP4_H
#define KAPPS_MP4_H

#include <stdint.h>

typedef struct { double ms; char title[200]; } Mp4Chap;
typedef struct {
	uint32_t timescale;
	uint64_t duration;          /* the audio track's, in timescale units (mdhd) */
	int rate, channels;         /* as the sample description says (an HE-AAC decoder may double the rate) */
	unsigned char asc[64];      /* AudioSpecificConfig (esds), for the decoder */
	int asc_len;
	uint32_t nsamples, *size;   /* with samples asked for: each sample's size … */
	uint32_t nchunks, *chunk_first;   /* … each chunk's first sample and its offset in the file */
	uint64_t *chunk_off;
	uint32_t nstts, *stts_count, *stts_delta;
	char title[256], artist[256], album_artist[256], album[256];
	int64_t covr_off, covr_len; /* the cover's bytes in the file (0: none) */
	int covr_png;
	Mp4Chap *chap;
	int nchap;
} Mp4;

int mp4_open(Mp4 *m, const char *path, int samples);   /* 0 ok, else -1; SAMPLES 0: no sample tables */
void mp4_close(Mp4 *m);
double mp4_ms(const Mp4 *m);                               /* the audio's length */
uint32_t mp4_sample_at(const Mp4 *m, double ms);           /* the sample heard at MS */
double mp4_sample_ms(const Mp4 *m, uint32_t s);            /* where sample S begins */
uint64_t mp4_sample_off(const Mp4 *m, uint32_t s);         /* its offset in the file */

#endif
