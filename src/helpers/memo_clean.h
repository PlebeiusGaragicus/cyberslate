/*
 * memo_clean.h: noise suppression for the headset mic (2026-11-28; the user, hearing a memo: "the background static is
 * insane"). RNNoise 0.1 (Xiph/Mozilla, BSD-3; fetched and checksummed by tools/build-rossini.sh) works on 48 kHz in
 * 10 ms frames: 16 kHz audio goes up 3× (a windowed-sinc FIR), through it, and down 3× again. Streaming: feed any
 * number of samples, they come back 30 ms + the filters' delay later (memo_clean_flush gives the rest).
 * Input at a speaking level (RNNoise is trained at normal levels: level the audio before, not after).
 */
#ifndef MEMO_CLEAN_H
#define MEMO_CLEAN_H
#include <stddef.h>
#include <stdint.h>

typedef struct MemoClean MemoClean;
MemoClean *memo_clean_new(void);
void memo_clean_free(MemoClean *c);
/* N samples at 16 kHz in; returns how many were written to OUT (room for N + 480) */
size_t memo_clean(MemoClean *c, const int16_t *in, size_t n, int16_t *out);
/* what is still inside (zeros pushed through): returns the samples written to OUT (room for 960) */
size_t memo_clean_flush(MemoClean *c, int16_t *out);
float memo_clean_vad(const MemoClean *c);   /* RNNoise's voice probability (0–1) for the last 10 ms frame: the Butler's VAD */
#endif
