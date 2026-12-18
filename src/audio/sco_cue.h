/*
 * sco_cue.h — the sounds a microphone session makes in the headset: one table, one generator, for every program
 * that holds the session (cyberslate-mic, cyberslate-call, cyberslate-duplex, through sco_session.c too).
 * A cue says what the microphone does next, never what a program did.
 */
#ifndef CYBERSLATE_SCO_CUE_H
#define CYBERSLATE_SCO_CUE_H
#include <stddef.h>
#include <stdint.h>

enum {
	CUE_START,        /* C5 → G5, rising: words are being taken from now */
	CUE_PAUSE,        /* G5 → C5, falling: paused; the link stays, no words taken */
	CUE_SENT,         /* E5 G5 C6: what was said went on; something else listens or answers next */
	CUE_END,          /* 660 → 440 Hz: the session is over, nothing listens */
	CUE_OFF_RECORD,   /* G5 E5 C5: off the record */
	CUE_ON_RECORD,    /* C5 E5 G5: back on the record */
	CUE_HERE,         /* E5 E5: "I hear you" */
	CUE_COUNT
};
#define SCO_CUE_MAX 8192   /* samples: the longest cue at 16 kHz, with room */

/* CUE as samples at RATE into OUT (CAP samples at most): how many were written. */
size_t sco_cue_pcm(int cue, int rate, int16_t *out, size_t cap);
/* CUE onto the end of the ring Q (QCAP samples, HEAD its start, *LEN its length), then silence up to a multiple of
 * PER samples (a packet's worth: the sender takes whole packets; 0: none). */
void sco_cue_push(int16_t *q, size_t qcap, size_t head, size_t *len, int rate, size_t per, int cue);
#endif
