/*
 * tone_synth.h — the instrument's sounds (2026-12-03, the user's music app: "touch on certain spots on the screen and
 * you get music out of it"). Notes made as they play: held voices an app starts and stops (a finger on the screen),
 * one-shot notes (a tap, a step), and a loop of steps kept in time here, not by the app. tone_synth.c; rossini-tone
 * (rossini_tone.c) plays it; tools/tone-preview.sh renders a demo to a WAV on the Mac.
 */
#ifndef TONE_SYNTH_H
#define TONE_SYNTH_H
#include <stdint.h>

#define TS_RATE 44100
#define TS_HELD 10       /* held voices, numbered by the app (0–9: a finger, a key) */
#define TS_SHOTS 24      /* one-shot notes sounding at once (the oldest gives way) */
#define TS_LOOP_MAX 64   /* steps in a loop */
#define TS_STEP_NOTES 8  /* notes on one step */
#define TS_QUEUE 256     /* notes waiting for their time */

enum { TS_SINE, TS_TRIANGLE, TS_SQUARE, TS_SAW, TS_PLUCK, TS_BELL, TS_ORGAN, TS_PAD, TS_KICK, TS_SNARE, TS_HAT, TS_CLAP, TS_NWAVES };
extern const char *const ts_wave_names[TS_NWAVES];
int ts_wave(const char *name);   /* its index; unknown: TS_SINE */

typedef struct { float hz, vol; int wave, ms; } TsNote;

typedef struct TsVoice TsVoice;
typedef struct {
	TsVoice *held[TS_HELD], *shot[TS_SHOTS];
	int next_shot;
	struct { int64_t at; TsNote n; } q[TS_QUEUE];   /* (at: the sample it starts on) */
	int nq;
	/* the loop: steps of STEP samples, from loop_t0; a new pattern takes over at the next step (the beat kept) */
	TsNote steps[TS_LOOP_MAX][TS_STEP_NOTES];
	int nsteps, step_notes[TS_LOOP_MAX], looping, cur_step;
	int64_t step_len, next_step_at;
	int pending_len_ms;   /* (a change of tempo waits for the next step too) */
	int64_t pos;          /* samples made so far */
	float gain;
	uint32_t seed;
} TsSynth;

void ts_init(TsSynth *s, uint32_t seed);
void ts_on(TsSynth *s, int v, float hz, float vol, int wave);   /* held voice V: sounds, or glides to HZ/VOL if it does */
void ts_off(TsSynth *s, int v);                                /* let go: its release */
void ts_note(TsSynth *s, TsNote n, int at_ms);                  /* a note of n.ms, AT ms after what's made so far */
void ts_loop(TsSynth *s, int step_ms, int nsteps, TsNote steps[][TS_STEP_NOTES], const int *nnotes);   /* 0 steps: stops */
void ts_hush(TsSynth *s);                                      /* everything let go, the loop and the queue gone */
/* FRAMES mono samples into OUT (±1, a soft knee). Returns the loop's step that began in them (-1: none) */
int ts_render(TsSynth *s, float *out, int frames);
int ts_sounding(const TsSynth *s);                             /* voices still making sound, the loop counted as one */
#endif
