/*
 * sco_dict.h — live 16 kHz dictation WAV recorder and SCO TX beep synthesis, shared by cyberslate-call and
 * cyberslate-duplex so keyboard dictation can borrow an already-open SCO call link without tearing down Bluetooth audio.
 */
#ifndef SCO_DICT_H
#define SCO_DICT_H
#include <stddef.h>
#include <stdint.h>

#include "mic_wave.h"

typedef struct {
	int on;              /* 1 while actively recording */
	int fd;              /* output WAV file descriptor (-1 when closed) */
	char path[256];      /* output WAV path (unlinked on cancel/error) */
	double t0, max_s;    /* start time (sco_now) and recording limit */
	double a, x1, y1, env, gain, synced;
	long long in, skip, n;
	MicWave wave;
	double last_wave;
} ScoDict;

/* Start recording 16 kHz mono WAV to PATH (at most MAX_S seconds; first SKIP_S seconds skipped for the start beep).
 * Returns 0 on success, -1 on error. */
int sco_dict_start(ScoDict *d, const char *path, double max_s, double skip_s);

/* Feed M decoded 16 kHz PCM samples. If WAVE_OUT is non-NULL, writes a "wave L B0 … B19" line into it every WAVE_S
 * seconds (otherwise sets WAVE_OUT[0] = 0). Returns 0 to continue, 1 if max_s reached, -1 on write error. */
int sco_dict_feed(ScoDict *d, const int16_t *pcm, size_t m, char *wave_out, size_t wave_cap);

/* Stop recording: KEEP=1 finalizes and fsyncs the WAV (returns 1 if >0 samples kept, 0 otherwise, setting *SECS_OUT);
 * KEEP=0 closes and unlinks the file (returns 0). */
int sco_dict_finish(ScoDict *d, int keep, double *secs_out);
#endif
