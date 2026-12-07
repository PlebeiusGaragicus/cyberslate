/*
 * tone_synth.c — the instrument's sounds, made as they play (2026-12-03; tone_synth.h). 44.1 kHz mono floats.
 *
 * A voice is one of the waves below with its envelope, gliding to a new pitch or loudness in ~15 ms (a finger sliding
 * across the screen bends the note, no steps heard). Held voices (ts_on/ts_off) belong to the app; one-shots (ts_note)
 * come from a pool where the oldest gives way; queued notes start on their own sample, and the loop's steps are counted
 * here in samples, so its beat doesn't wander with the app's timers or the pipes.
 *   sine triangle   plain; square saw: band-limited (PolyBLEP), a little rounded off (a one-pole filter)
 *   organ           four harmonics            pad: two saws a hair apart, a slow swell and a long release
 *   pluck           Karplus-Strong: a string  bell: FM (3.5:1), its brightness dying away
 *   kick snare hat clap   drums: their own pitch and decay (HZ tunes the kick's and the snare's body)
 * With -DTONE_WAV (tools/tone-preview.sh) this file is also the Mac's preview: a demo of every wave into a WAV.
 */
#include "tone_synth.h"

#include <math.h>
#include <stddef.h>
#include <stdlib.h>
#include <string.h>

const char *const ts_wave_names[TS_NWAVES] = {"sine", "triangle", "square", "saw", "pluck", "bell", "organ", "pad",
					       "kick", "snare", "hat", "clap"};
int ts_wave(const char *name) {
	for (int i = 0; i < TS_NWAVES; i++)
		if (!strcmp(name, ts_wave_names[i])) return i;
	return TS_SINE;
}

#define TWO_PI 6.28318530718f
#define KS_MAX 2400   /* (a string down to ~18 Hz) */
struct TsVoice {
	int wave, on, released;
	float hz, hz_to, vol, vol_to;
	float ph, ph2;        /* phases, 0–1 */
	float env, att;       /* the envelope (0–1) and its rise a sample */
	float decay, rel;     /* a sample's multipliers: the wave's own dying away (1: none) and after the let-go */
	int64_t left;         /* a one-shot: samples until its let-go (-1: held) */
	int64_t age;          /* samples since it began */
	float lp, lp2, hp;    /* filters' states */
	float ks[KS_MAX];
	int kspos;
	uint32_t rnd;
};

static float rnd1(uint32_t *s) {   /* xorshift: −1…1 */
	uint32_t x = *s;
	x ^= x << 13, x ^= x >> 17, x ^= x << 5;
	*s = x;
	return (float)(int32_t)x / 2147483648.0f;
}
static float per_s(float secs) { return secs <= 0 ? 0 : expf(-1.0f / (secs * TS_RATE)); }   /* (to 1/e in SECS) */
static float clampf(float v, float a, float b) { return v < a ? a : v > b ? b : v; }
static float blep(float t, float dt) {   /* PolyBLEP: the step's corner smoothed (T: the phase, DT: a sample's step) */
	if (t < dt) { t /= dt; return t + t - t * t - 1; }
	if (t > 1 - dt) { t = (t - 1) / dt; return t * t + t + t + 1; }
	return 0;
}

static void v_start(TsVoice *v, int wave, float hz, float vol, uint32_t seed) {
	int keep_rnd = v->rnd != 0;
	uint32_t r = keep_rnd ? v->rnd : seed | 1;
	memset(v, 0, offsetof(TsVoice, ks));
	v->rnd = r;
	v->wave = wave, v->on = 1, v->left = -1;
	v->hz = v->hz_to = clampf(hz, 16, 12000);
	v->vol = v->vol_to = clampf(vol, 0, 1);
	float a = 0.004f, d = 0, rl = 0.08f;   /* attack, natural decay (0: none), release: seconds */
	switch (wave) {
	case TS_PLUCK: a = 0.001f, d = 0, rl = 0.12f; break;   /* (the string dies by itself) */
	case TS_BELL: a = 0.002f, d = 1.4f, rl = 0.4f; break;
	case TS_ORGAN: a = 0.01f, rl = 0.06f; break;
	case TS_PAD: a = 0.18f, rl = 0.9f; break;
	case TS_KICK: a = 0.001f, d = 0.18f, rl = 0.05f; break;
	case TS_SNARE: a = 0.001f, d = 0.09f, rl = 0.05f; break;
	case TS_HAT: a = 0.001f, d = 0.035f, rl = 0.02f; break;
	case TS_CLAP: a = 0.001f, d = 0.11f, rl = 0.05f; break;
	}
	v->att = 1.0f / (a * TS_RATE);
	v->decay = d > 0 ? per_s(d) : 1;
	v->rel = per_s(rl / 3);   /* (to −60 dB-ish over RL) */
	if (wave == TS_PLUCK) {   /* the string's first state: a burst of noise, darker for a low note */
		int n = (int)(TS_RATE / v->hz);
		if (n > KS_MAX) n = KS_MAX;
		float b = 0;
		float bright = clampf(v->hz / 800, 0.25f, 0.9f);
		for (int i = 0; i < n; i++) {
			b += (rnd1(&v->rnd) - b) * bright;
			v->ks[i] = b;
		}
		v->kspos = 0;
	}
}

static float v_sample(TsVoice *v) {   /* the next sample of V (its envelope and loudness applied), 0 when it's over */
	/* the glide: 1/e in ~7 ms for the pitch (a finger's moves come ~16 ms apart: one smooth bend, no steps), ~5 ms
	 * for the loudness (no zipper) */
	v->hz += (v->hz_to - v->hz) * 0.0032f;
	v->vol += (v->vol_to - v->vol) * 0.0045f;
	float dt = v->hz / TS_RATE, s = 0, t = (float)v->age / TS_RATE;
	switch (v->wave) {
	case TS_SINE: s = sinf(TWO_PI * v->ph); break;
	case TS_TRIANGLE: s = 1 - 4 * fabsf(v->ph - 0.5f); break;
	case TS_SQUARE: {
		float x = (v->ph < 0.5f ? 1 : -1) + blep(v->ph, dt);
		float p2 = v->ph + 0.5f;
		if (p2 >= 1) p2 -= 1;
		x -= blep(p2, dt);
		v->lp += (x - v->lp) * 0.35f;
		s = v->lp * 0.7f;
		break;
	}
	case TS_SAW: {
		float x = 2 * v->ph - 1 - blep(v->ph, dt);
		v->lp += (x - v->lp) * 0.4f;
		s = v->lp * 0.85f;
		break;
	}
	case TS_ORGAN:
		s = (sinf(TWO_PI * v->ph) + 0.5f * sinf(2 * TWO_PI * v->ph) + 0.28f * sinf(3 * TWO_PI * v->ph) +
		     0.14f * sinf(4 * TWO_PI * v->ph)) * 0.52f;
		break;
	case TS_PAD: {
		float p2 = v->ph2;
		float x = (2 * v->ph - 1 - blep(v->ph, dt)) + (2 * p2 - 1 - blep(p2, dt * 1.007f));
		v->lp += (x - v->lp) * 0.08f;
		v->lp2 += (v->lp - v->lp2) * 0.08f;
		s = v->lp2 * 0.7f;
		v->ph2 += dt * 1.007f;
		if (v->ph2 >= 1) v->ph2 -= 1;
		break;
	}
	case TS_PLUCK: {
		int n = (int)(TS_RATE / v->hz + 0.5f);
		if (n < 2) n = 2;
		if (n > KS_MAX) n = KS_MAX;
		int i = v->kspos % n, j = (i + 1) % n;
		s = v->ks[i];
		float damp = 0.996f - clampf(v->hz / 40000, 0, 0.02f);   /* (a high string dies sooner) */
		v->ks[i] = (v->ks[i] + v->ks[j]) * 0.5f * damp;
		v->kspos = j;
		s *= 1.6f;
		break;
	}
	case TS_BELL: {
		float idx = 0.6f + 3.4f * expf(-t * 2.5f);
		s = sinf(TWO_PI * v->ph + idx * sinf(TWO_PI * v->ph2)) * 0.8f;
		v->ph2 += dt * 3.5f;
		if (v->ph2 >= 1) v->ph2 -= floorf(v->ph2);
		break;
	}
	case TS_KICK: {
		float base = v->hz_to >= 30 && v->hz_to <= 160 ? v->hz : 52;
		float f = base + 120 * expf(-t / 0.035f);
		v->ph += f / TS_RATE;   /* (its own pitch: the phase moved here, not below) */
		if (v->ph >= 1) v->ph -= 1;
		s = sinf(TWO_PI * v->ph) * 1.2f;
		v->age++;
		goto env;
	}
	case TS_SNARE: {
		float body = v->hz_to >= 100 && v->hz_to <= 400 ? v->hz : 185;
		float n = rnd1(&v->rnd);
		v->hp += (n - v->hp) * 0.25f;
		s = (n - v->hp) * 0.9f + sinf(TWO_PI * v->ph) * 0.6f * expf(-t / 0.04f);
		v->ph += body / TS_RATE;
		if (v->ph >= 1) v->ph -= 1;
		v->age++;
		goto env;
	}
	case TS_HAT: {
		float n = rnd1(&v->rnd);
		v->hp += (n - v->hp) * 0.6f;
		s = (n - v->hp) * 1.1f;
		v->age++;
		goto env;
	}
	case TS_CLAP: {
		float n = rnd1(&v->rnd);
		v->lp += (n - v->lp) * 0.3f;
		v->hp += (v->lp - v->hp) * 0.05f;
		float bp = v->lp - v->hp;
		float burst = t < 0.03f ? (fmodf(t, 0.01f) < 0.004f ? 1.0f : 0.25f) : 0.8f;
		s = bp * 1.8f * burst;
		v->age++;
		goto env;
	}
	}
	v->ph += dt;
	if (v->ph >= 1) v->ph -= floorf(v->ph);
	v->age++;
env:
	if (!v->released) {
		if (v->env < 1 && v->age * v->att < 1) v->env = v->age * v->att;
		else v->env = v->env < 1 && v->decay == 1 ? 1 : v->env * v->decay;
		if (v->left > 0 && --v->left == 0) v->released = 1;
	} else v->env *= v->rel;
	if (v->wave == TS_PLUCK && v->age > TS_RATE * 6) v->released = 1;   /* (a string held long: let go) */
	if ((v->released || v->decay < 1) && v->env < 0.0005f && v->age > 64) { v->on = 0; return 0; }
	return s * v->env * v->vol;
}

void ts_init(TsSynth *s, uint32_t seed) {
	memset(s, 0, sizeof(*s));
	s->seed = seed ? seed : 0x9e3779b9u;
	s->gain = 0.55f;
}
static TsVoice *v_new(TsVoice **slot) {
	if (!*slot) *slot = calloc(1, sizeof(TsVoice));
	return *slot;
}
void ts_on(TsSynth *s, int i, float hz, float vol, int wave) {
	if (i < 0 || i >= TS_HELD) return;
	TsVoice *v = v_new(&s->held[i]);
	if (!v) return;
	int percussive = wave >= TS_KICK || wave == TS_PLUCK || wave == TS_BELL;
	if (v->on && !v->released && v->wave == wave && !percussive) {   /* sounding: it glides there */
		v->hz_to = clampf(hz, 16, 12000), v->vol_to = clampf(vol, 0, 1);
		return;
	}
	if (v->on && !v->released && v->wave == wave && wave == TS_PLUCK) {   /* (a string: the pitch bends, no new pluck) */
		v->hz_to = clampf(hz, 16, 12000), v->vol_to = clampf(vol, 0, 1);
		return;
	}
	s->seed = s->seed * 1664525u + 1013904223u;
	v_start(v, wave, hz, vol, s->seed);
}
void ts_off(TsSynth *s, int i) {
	if (i < 0 || i >= TS_HELD || !s->held[i]) return;
	s->held[i]->released = 1;
}
static void shot_start(TsSynth *s, TsNote n) {
	int k = -1;
	for (int i = 0; i < TS_SHOTS; i++)
		if (!s->shot[i] || !s->shot[i]->on) { k = i; break; }
	if (k < 0) k = s->next_shot, s->next_shot = (s->next_shot + 1) % TS_SHOTS;   /* (all busy: the oldest-ish goes) */
	TsVoice *v = v_new(&s->shot[k]);
	if (!v) return;
	s->seed = s->seed * 1664525u + 1013904223u;
	v_start(v, n.wave, n.hz, n.vol, s->seed);
	int ms = n.ms <= 0 ? 250 : n.ms > 20000 ? 20000 : n.ms;
	v->left = (int64_t)ms * TS_RATE / 1000;
}
void ts_note(TsSynth *s, TsNote n, int at_ms) {
	if (at_ms <= 0) { shot_start(s, n); return; }
	if (s->nq >= TS_QUEUE) return;
	int64_t at = s->pos + (int64_t)at_ms * TS_RATE / 1000;
	int k = s->nq++;
	while (k > 0 && s->q[k - 1].at > at) s->q[k] = s->q[k - 1], k--;   /* (kept in time order) */
	s->q[k].at = at, s->q[k].n = n;
}
void ts_loop(TsSynth *s, int step_ms, int nsteps, TsNote steps[][TS_STEP_NOTES], const int *nnotes) {
	if (nsteps <= 0) { s->looping = 0; return; }
	if (nsteps > TS_LOOP_MAX) nsteps = TS_LOOP_MAX;
	if (step_ms < 40) step_ms = 40;
	if (step_ms > 4000) step_ms = 4000;
	for (int i = 0; i < nsteps; i++) {
		s->step_notes[i] = nnotes[i] < 0 ? 0 : nnotes[i] > TS_STEP_NOTES ? TS_STEP_NOTES : nnotes[i];
		memcpy(s->steps[i], steps[i], sizeof(TsNote) * (size_t)s->step_notes[i]);
	}
	s->nsteps = nsteps;
	s->step_len = (int64_t)step_ms * TS_RATE / 1000;
	if (!s->looping) s->looping = 1, s->cur_step = 0, s->next_step_at = s->pos;   /* (a new loop starts now) */
	else s->cur_step %= nsteps;   /* (a changed one: from the next step, the beat kept) */
}
void ts_hush(TsSynth *s) {
	for (int i = 0; i < TS_HELD; i++) ts_off(s, i);
	for (int i = 0; i < TS_SHOTS; i++)
		if (s->shot[i]) s->shot[i]->released = 1;
	s->nq = 0, s->looping = 0;
}
int ts_render(TsSynth *s, float *out, int frames) {
	int stepped = -1;
	for (int f = 0; f < frames; f++, s->pos++) {
		while (s->nq && s->q[0].at <= s->pos) {
			shot_start(s, s->q[0].n);
			memmove(s->q, s->q + 1, sizeof(s->q[0]) * (size_t)--s->nq);
		}
		if (s->looping && s->pos >= s->next_step_at) {
			int k = s->cur_step;
			for (int i = 0; i < s->step_notes[k]; i++) shot_start(s, s->steps[k][i]);
			stepped = k;
			s->cur_step = (k + 1) % s->nsteps;
			s->next_step_at += s->step_len;
			if (s->next_step_at <= s->pos) s->next_step_at = s->pos + s->step_len;
		}
		float m = 0;
		for (int i = 0; i < TS_HELD; i++)
			if (s->held[i] && s->held[i]->on) m += v_sample(s->held[i]);
		for (int i = 0; i < TS_SHOTS; i++)
			if (s->shot[i] && s->shot[i]->on) m += v_sample(s->shot[i]);
		m *= s->gain;
		float a = fabsf(m);   /* (a soft knee: many voices at once don't clip) */
		if (a > 0.6f) m = (m > 0 ? 1 : -1) * (0.6f + 0.4f * tanhf((a - 0.6f) / 0.4f));
		out[f] = m;
	}
	return stepped;
}
int ts_sounding(const TsSynth *s) {
	int n = s->looping || s->nq ? 1 : 0;
	for (int i = 0; i < TS_HELD; i++) n += s->held[i] && s->held[i]->on;
	for (int i = 0; i < TS_SHOTS; i++) n += s->shot[i] && s->shot[i]->on;
	return n;
}

#ifdef TONE_WAV
/* tools/tone-preview.sh: tone-wav OUT.wav — every wave in turn (a rising phrase), a glide, two held notes, a loop */
#include <stdio.h>
static void wr32(FILE *f, uint32_t v) { fputc((int)(v & 255), f), fputc((int)(v >> 8 & 255), f), fputc((int)(v >> 16 & 255), f), fputc((int)(v >> 24), f); }
static void run(TsSynth *s, FILE *f, double secs, long *n) {
	static float b[4410];
	int left = (int)(secs * TS_RATE);
	while (left > 0) {
		int k = left < 4410 ? left : 4410;
		ts_render(s, b, k);
		for (int i = 0; i < k; i++) {
			int16_t v = (int16_t)(b[i] * 32000);
			fputc(v & 255, f), fputc((v >> 8) & 255, f);
		}
		left -= k, *n += k;
	}
}
int main(int argc, char **argv) {
	if (argc < 2) { fprintf(stderr, "usage: tone-wav OUT.wav\n"); return 2; }
	FILE *f = fopen(argv[1], "wb");
	if (!f) return 1;
	static TsSynth s;
	long n = 0;
	ts_init(&s, 7);
	fwrite("RIFF\0\0\0\0WAVEfmt \x10\0\0\0\x01\0\x01\0", 1, 24, f);
	wr32(f, TS_RATE), wr32(f, TS_RATE * 2);
	fwrite("\x02\0\x10\0data\0\0\0\0", 1, 12, f);
	const float sc[] = {261.63f, 293.66f, 329.63f, 392.0f, 440.0f, 523.25f};
	for (int w = 0; w < TS_NWAVES; w++) {   /* each wave: a phrase */
		for (int i = 0; i < 6; i++) ts_note(&s, (TsNote){sc[i], 0.7f, w, 160}, i * 180);
		run(&s, f, 1.6, &n);
	}
	ts_on(&s, 0, 220, 0.6f, TS_SAW);   /* a glide, held */
	run(&s, f, 0.5, &n);
	ts_on(&s, 0, 440, 0.6f, TS_SAW);
	run(&s, f, 0.6, &n);
	ts_on(&s, 1, 554.37f, 0.5f, TS_SAW);   /* a second finger: a third above */
	run(&s, f, 0.8, &n);
	ts_off(&s, 0), ts_off(&s, 1);
	run(&s, f, 0.4, &n);
	static TsNote st[8][TS_STEP_NOTES];   /* a beat: kick, hat, snare, hat … with a bass line */
	int nn[8];
	for (int i = 0; i < 8; i++) {
		nn[i] = 0;
		st[i][nn[i]++] = (TsNote){0, 0.5f, TS_HAT, 60};
		if (i % 4 == 0) st[i][nn[i]++] = (TsNote){0, 0.9f, TS_KICK, 200};
		if (i % 4 == 2) st[i][nn[i]++] = (TsNote){0, 0.7f, TS_SNARE, 150};
		if (i % 2 == 0) st[i][nn[i]++] = (TsNote){i < 4 ? 110 : 98, 0.6f, TS_PLUCK, 220};
	}
	ts_loop(&s, 150, 8, st, nn);
	run(&s, f, 4.8, &n);
	ts_hush(&s);
	run(&s, f, 1.0, &n);
	fseek(f, 4, SEEK_SET), wr32(f, (uint32_t)(36 + n * 2));
	fseek(f, 40, SEEK_SET), wr32(f, (uint32_t)(n * 2));
	fclose(f);
	printf("%s: %.1f s\n", argv[1], (double)n / TS_RATE);
	return 0;
}
#endif
