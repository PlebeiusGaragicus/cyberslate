/*
 * noise_synth.c — Pink Noise's sounds, made as they play (2026-11-14; noise_synth.h). 44.1 kHz stereo floats.
 *
 * The parts: a xorshift noise source per sound, Paul Kellet's pink filter, a leaky integrator for brown, Simper's
 * state-variable filter (cheap to sweep: wind, waves, voices), slow random drifts (a new target every few seconds,
 * smoothstepped), a cheap sine (cycles in, two parabolas), and events from a pool (rain drops, crackles, bubbles,
 * clinks, thunder's rolls) spawned at random intervals (exponential: Poisson). The textured sounds:
 *   Rain       filtered pink (the hiss) + drops (noise bursts through a resonant band, a few ms) + a few plinks
 *   Thunder    a far rumble, and every 20–50 s a storm's roll: brown noise, its band falling as the rolls die away
 *   Ocean      two waves out of step: a band that opens as each rises and breaks, foam after, a low wash under
 *   Stream     bubbles (rising sines that die in a few ms, ~90 a second) over a soft rush
 *   Fireplace  a low roar, a hiss, crackles (sub-ms clicks, some in bursts), now and then a log's thump
 *   Wind       a band sweeping slowly through 300–1000 Hz in gusts, a faint whistle in the strong ones
 *   Fan        brown and pink under 900 Hz, the blades' slow beat, a faint mains hum
 *   Train      the rumble, the wheels' roar, clack-clack over the rail joints
 *   Crickets   five crickets (4–5 kHz chirps of 2–4 pulses, each its own pace, now and then resting), a far chorus
 *   Birds      five birds, each its own song (whistles, chirps, trills, warbles) repeated with small changes, an echo
 *   Café       seven voices (a sawtooth through two gliding formants, syllables, talk and pauses) in a room's
 *              reverb, cups and spoons, the steam wand now and then
 *   Purr       a cat: 25 Hz pulses of low noise, breathing in and out
 * Levels: NORM below evens them out (RMS by tools/noise-preview.sh, then by ear). With noise_wav_main (NOISE_WAV) this
 * file is also the Mac's preview tool.
 */
#include "noise_synth.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

const NsSound ns_sounds[NS_N] = {
	{"white", "White"},      {"pink", "Pink"},       {"brown", "Brown"},     {"green", "Green"},
	{"rain", "Rain"},        {"thunder", "Thunder"}, {"ocean", "Ocean"},     {"stream", "Stream"},
	{"fire", "Fireplace"},   {"wind", "Wind"},       {"fan", "Fan"},         {"train", "Train"},
	{"crickets", "Crickets"}, {"birds", "Birds"},    {"cafe", "Café"},       {"purr", "Purr"},
};
const NsPreset ns_presets[NS_NPRESETS] = {
	{"Cozy cabin", "fire:70,rain:45,wind:20"},
	{"Campfire night", "fire:65,crickets:50"},
	{"Thunderstorm", "rain:80,thunder:70,wind:30"},
	{"Beach", "ocean:85,wind:25"},
	{"Forest morning", "birds:60,stream:45,wind:15"},
	{"Rainy café", "cafe:60,rain:45"},
	{"Night train", "train:70,rain:35"},
	{"Deep sleep", "brown:70,fan:35"},
};
int ns_find(const char *id) {
	for (int i = 0; i < NS_N; i++)
		if (!strcmp(ns_sounds[i].id, id)) return i;
	return -1;
}
/* each sound's level at 100 (its own output is roughly ±1) */
static const float NORM[NS_N] = {   /* (2026-11-14: about -22 dB(A) for the steady ones, a little under for the rest) */
	[NS_WHITE] = 0.17f, [NS_PINK] = 0.37f, [NS_BROWN] = 1.26f, [NS_GREEN] = 0.575f,
	[NS_RAIN] = 1.07f, [NS_THUNDER] = 2.0f, [NS_OCEAN] = 1.2f, [NS_STREAM] = 1.6f,
	[NS_FIRE] = 2.0f, [NS_WIND] = 2.6f, [NS_FAN] = 1.5f, [NS_TRAIN] = 2.2f,
	[NS_CRICKETS] = 2.0f, [NS_BIRDS] = 1.2f, [NS_CAFE] = 2.3f, [NS_PURR] = 1.2f,
};

/* everything at once: a sound at 100 near speech's loudness (-17 dB(A); NORM's -22 came out quiet in a mix at 60 with
 * the volume at 70); the knee takes only the loudest peaks at full volume */
#define MASTER 1.8f

/* ---- the parts ------------------------------------------------------------------------------------------------- */
#define R ((float)NS_RATE)
#define PI_F 3.14159265f
static inline uint32_t xs(uint32_t *s) {
	uint32_t x = *s;
	x ^= x << 13, x ^= x >> 17, x ^= x << 5;
	return *s = x;
}
static inline float rnd(uint32_t *s) { return (float)(int32_t)xs(s) * (1.0f / 2147483648.0f); }   /* [-1, 1) */
static inline float urnd(uint32_t *s) { return (float)(xs(s) >> 8) * (1.0f / 16777216.0f); }       /* [0, 1) */
static inline float span(uint32_t *s, float a, float b) { return a + (b - a) * urnd(s); }
static int wait_n(uint32_t *s, float per_s) {   /* samples to the next of PER_S events a second (exponential) */
	float u = urnd(s);
	return 1 + (int)(-logf(1.0f - u) / per_s * R);
}
/* sin(2π p), p in cycles (≥ 0): two parabolas, ~0.1% off. No floorf: the Kindle's Cortex-A7 (ARMv7) has no rounding
 * instruction, and it was a library call every sample of every oscillator */
static inline float fsin(float p) {
	p -= (float)(int)p;
	float x = p < 0.5f ? p : p - 1.0f;
	float y = 8.0f * x - 16.0f * x * fabsf(x);
	return 0.225f * (y * fabsf(y) - y) + y;
}
static inline float wrap1(float p) { return p >= 1 ? p - (float)(int)p : p; }   /* (a phase kept in 0–1: a float that
	only grows loses its fraction in hours; the fan's hum would wobble by morning) */
static inline float sstep(float x) { return x <= 0 ? 0 : x >= 1 ? 1 : x * x * (3 - 2 * x); }

typedef struct { float b0, b1, b2, b3, b4, b5, b6; } Pink;
static inline float pink(Pink *p, float w) {   /* Paul Kellet's refined filter (for 44.1 kHz), ~±1 */
	p->b0 = 0.99886f * p->b0 + w * 0.0555179f;
	p->b1 = 0.99332f * p->b1 + w * 0.0750759f;
	p->b2 = 0.96900f * p->b2 + w * 0.1538520f;
	p->b3 = 0.86650f * p->b3 + w * 0.3104856f;
	p->b4 = 0.55000f * p->b4 + w * 0.5329522f;
	p->b5 = -0.7616f * p->b5 - w * 0.0168980f;
	float o = p->b0 + p->b1 + p->b2 + p->b3 + p->b4 + p->b5 + p->b6 + w * 0.5362f;
	p->b6 = w * 0.115926f;
	return o * 0.2f;
}
static inline float brown(float *b, float w) {   /* a leaky integrator, ~±1 */
	*b = (*b + 0.02f * w) / 1.02f;
	return *b * 3.5f;
}

/* Simper's state-variable filter (trapezoidal): stable while swept */
typedef struct { float ic1, ic2, k, a1, a2, a3; } Svf;
static void svf_set(Svf *f, float fc, float q) {
	if (fc > R * 0.45f) fc = R * 0.45f;
	if (fc < 10) fc = 10;
	float g = tanf(PI_F * fc / R);
	f->k = 1.0f / q;
	f->a1 = 1.0f / (1.0f + g * (g + f->k));
	f->a2 = g * f->a1;
	f->a3 = g * f->a2;
}
static inline void svf_tick(Svf *f, float x, float *v1, float *v2) {
	float v3 = x - f->ic2;
	*v1 = f->a1 * f->ic1 + f->a2 * v3;
	*v2 = f->ic2 + f->a2 * f->ic1 + f->a3 * v3;
	f->ic1 = 2 * *v1 - f->ic1;
	f->ic2 = 2 * *v2 - f->ic2;
}
static inline float svf_lp(Svf *f, float x) { float b, l; svf_tick(f, x, &b, &l); return l; }
static inline float svf_bp(Svf *f, float x) { float b, l; svf_tick(f, x, &b, &l); return b * f->k; }   /* (unity at the peak) */
static inline float svf_hp(Svf *f, float x) { float b, l; svf_tick(f, x, &b, &l); return x - f->k * b - l; }

/* a slow random value in [-1, 1]: a new target every LO–HI seconds, smoothstepped */
typedef struct { float a, b, t, step, lo, hi; } Drift;
static void drift_init(Drift *d, uint32_t *s, float lo, float hi) {
	d->lo = lo, d->hi = hi, d->a = rnd(s), d->b = rnd(s), d->t = urnd(s), d->step = 1.0f / (span(s, lo, hi) * R);
}
static inline float drift(Drift *d, uint32_t *s) {
	d->t += d->step;
	if (d->t >= 1) d->t -= 1, d->a = d->b, d->b = rnd(s), d->step = 1.0f / (span(s, d->lo, d->hi) * R);
	return d->a + (d->b - d->a) * sstep(d->t);
}
static inline float drift01(Drift *d, uint32_t *s) { return 0.5f + 0.5f * drift(d, s); }

/* a short sound from the pool: a noise burst through a band (drops, crackles, clacks) or a sine (bubbles, plinks, clinks) */
typedef struct { int on, sine; float env, dec, amp, pl, pr, f, rise, ph, att; Svf flt; } Ev;
#define NEV 48
typedef struct { Ev e[NEV]; int hi; } Pool;   /* (hi: past the last slot in use, so an idle pool costs nothing) */
static Ev *ev_new(Pool *pool) {
	for (int i = 0; i < NEV; i++)
		if (!pool->e[i].on) {
			memset(&pool->e[i], 0, sizeof(Ev));
			pool->e[i].on = 1;
			if (i >= pool->hi) pool->hi = i + 1;
			return &pool->e[i];
		}
	return NULL;
}
static void ev_pan(Ev *e, float p) { e->pl = sqrtf(1 - p), e->pr = sqrtf(p); }
static inline void ev_run(Pool *pool, uint32_t *s, float *l, float *r) {   /* all of them, one sample */
	while (pool->hi > 0 && !pool->e[pool->hi - 1].on) pool->hi--;
	for (int i = 0; i < pool->hi; i++) {
		Ev *e = &pool->e[i];
		if (!e->on) continue;
		float y;
		if (e->sine) {
			e->ph += e->f * (1 + e->rise * (1 - e->env)) / R;
			y = fsin(e->ph);
		} else y = svf_bp(&e->flt, rnd(s));
		float a = e->env * e->amp;
		if (e->att < 1) a *= e->att, e->att += 1.0f / (0.0006f * R);   /* (a 0.6 ms start: no click) */
		*l += y * a * e->pl, *r += y * a * e->pr;
		e->env *= e->dec;
		if (e->env < 0.0005f) e->on = 0;
	}
}
static Ev *ev_noise(Pool *pool, float amp, float fc, float q, float tau_s, float pan) {
	Ev *e = ev_new(pool);
	if (!e) return NULL;
	e->env = 1, e->amp = amp, e->dec = expf(-1.0f / (tau_s * R)), e->att = 1;
	svf_set(&e->flt, fc, q);
	ev_pan(e, pan);
	return e;
}
static Ev *ev_sine(Pool *pool, float amp, float f, float rise, float tau_s, float pan) {
	Ev *e = ev_new(pool);
	if (!e) return NULL;
	e->sine = 1, e->env = 1, e->amp = amp, e->f = f, e->rise = rise, e->dec = expf(-1.0f / (tau_s * R));
	ev_pan(e, pan);
	return e;
}

/* ---- a sound's state ------------------------------------------------------------------------------------------- */
typedef struct {   /* a cricket, a bird or a café voice */
	float f, amp, pan, t, ph, ph2, period, a, b, c, d, e;
	int n, k, state;
	float nf0[10], nf1[10], ndur[10], ntr[10], ndep[10], ngap[10];   /* (a bird's song: its notes) */
	Svf f1, f2;
	float f1c, f2c, f1t, f2t, lp, env;
	Drift dr;
} Voice;
typedef struct { float t, T, size, pan, e, foam; Svf lp[2], hp[2]; } Wave;
#define RV_N 6
static const int RV_COMB[4] = {1116, 1188, 1277, 1356}, RV_AP[2] = {556, 441};
typedef struct {   /* Freeverb's shape, smaller: 4 combs and 2 allpasses a channel */
	float *buf;
	int len[2][RV_N], at[2][RV_N];
	float *line[2][RV_N], damp[2][4];
} Verb;
struct NsGen {
	int kind;
	uint32_t s;
	Pink pk[4];
	float br[4];
	Svf f[8];
	Drift d[8];
	Pool ev;
	Voice v[8];
	Wave w[2];
	float t, ph[4];
	int next[4], burst, burst_gap;
	/* thunder: the rolls of the storm going on */
	int th_on, th_n;
	float th_t, th_fc0, th_lv, th_s[6], th_a[6], th_tau[6], th_amp[6], th_pan;
	/* birds: an echo */
	float *dl[2];
	int dl_at;
	Verb vb;
	int blk;   /* samples to the next filter update */
};
static void verb_init(Verb *v) {
	int tot = 0;
	for (int c = 0; c < 2; c++)
		for (int i = 0; i < RV_N; i++) tot += (i < 4 ? RV_COMB[i] : RV_AP[i - 4]) + c * 23;
	v->buf = calloc((size_t)tot, sizeof(float));
	float *p = v->buf;
	for (int c = 0; c < 2; c++)
		for (int i = 0; i < RV_N; i++) {
			v->len[c][i] = (i < 4 ? RV_COMB[i] : RV_AP[i - 4]) + c * 23;
			v->line[c][i] = p, p += v->len[c][i];
		}
}
static inline float verb_run(Verb *v, int c, float x) {   /* one channel, one sample (the input: mono) */
	if (!v->buf) return 0;
	float out = 0;
	for (int i = 0; i < 4; i++) {
		float *d = v->line[c][i];
		int at = v->at[c][i];
		float y = d[at];
		v->damp[c][i] = y * 0.7f + v->damp[c][i] * 0.3f;
		d[at] = x * 0.015f + v->damp[c][i] * 0.8f;
		v->at[c][i] = at + 1 == v->len[c][i] ? 0 : at + 1;
		out += y;
	}
	for (int i = 4; i < RV_N; i++) {
		float *d = v->line[c][i];
		int at = v->at[c][i];
		float b = d[at];
		d[at] = out + b * 0.5f;
		out = b - out;
		v->at[c][i] = at + 1 == v->len[c][i] ? 0 : at + 1;
	}
	return out;
}

/* ---- the birds' songs ------------------------------------------------------------------------------------------ */
static void bird_song(Voice *b, uint32_t *s) {   /* a new song for this bird (its kind and base pitch kept) */
	int kind = b->state;
	float base = b->f;
	if (kind == 0) {   /* a whistler: a few long slides */
		b->n = 2 + (int)(urnd(s) * 3);
		for (int i = 0; i < b->n; i++)
			b->nf0[i] = base * span(s, 0.8f, 1.25f), b->nf1[i] = b->nf0[i] * span(s, 0.7f, 1.4f),
			b->ndur[i] = span(s, 0.15f, 0.35f), b->ntr[i] = 0, b->ndep[i] = 0, b->ngap[i] = span(s, 0.06f, 0.18f);
	} else if (kind == 1) {   /* a chirper: quick notes falling */
		b->n = 4 + (int)(urnd(s) * 6);
		float f = base * span(s, 1.1f, 1.4f);
		for (int i = 0; i < b->n; i++)
			b->nf0[i] = f * span(s, 0.95f, 1.05f), b->nf1[i] = b->nf0[i] * span(s, 0.55f, 0.75f),
			b->ndur[i] = span(s, 0.04f, 0.09f), b->ntr[i] = 0, b->ndep[i] = 0, b->ngap[i] = span(s, 0.04f, 0.08f),
			f *= span(s, 0.94f, 1.0f);
	} else if (kind == 2) {   /* a trill: one or two long warbled notes */
		b->n = 1 + (int)(urnd(s) * 2);
		for (int i = 0; i < b->n; i++)
			b->nf0[i] = base * span(s, 0.9f, 1.1f), b->nf1[i] = b->nf0[i] * span(s, 0.85f, 1.15f),
			b->ndur[i] = span(s, 0.4f, 0.9f), b->ntr[i] = span(s, 18, 35), b->ndep[i] = span(s, 0.08f, 0.2f),
			b->ngap[i] = span(s, 0.1f, 0.25f);
	} else {   /* a warbler: many short notes up and down */
		b->n = 6 + (int)(urnd(s) * 5);
		for (int i = 0; i < b->n; i++)
			b->nf0[i] = base * span(s, 0.65f, 1.45f), b->nf1[i] = b->nf0[i] * span(s, 0.8f, 1.25f),
			b->ndur[i] = span(s, 0.06f, 0.14f), b->ntr[i] = urnd(s) < 0.3f ? span(s, 25, 45) : 0, b->ndep[i] = 0.05f,
			b->ngap[i] = span(s, 0.02f, 0.06f);
	}
}

/* ---- each sound: made, and one sample of it ------------------------------------------------------------------- */
static NsGen *gen_new(int kind, uint32_t seed) {
	NsGen *g = calloc(1, sizeof(NsGen));
	if (!g) return NULL;
	g->kind = kind, g->s = seed ? seed : 0x9e3779b9u;
	uint32_t *s = &g->s;
	for (int i = 0; i < 8; i++) drift_init(&g->d[i], s, 2, 6);
	switch (kind) {
	case NS_GREEN:
		for (int c = 0; c < 2; c++) svf_set(&g->f[c], 500, 0.6f);
		break;
	case NS_RAIN:
		for (int c = 0; c < 2; c++) svf_set(&g->f[c], 450, 0.7f), svf_set(&g->f[2 + c], 6500, 0.7f);
		drift_init(&g->d[0], s, 4, 9);
		g->next[0] = wait_n(s, 55), g->next[1] = wait_n(s, 3);
		break;
	case NS_THUNDER:
		for (int c = 0; c < 2; c++) svf_set(&g->f[c], 220, 0.7f);
		drift_init(&g->d[0], s, 5, 12), drift_init(&g->d[1], s, 0.05f, 0.2f);
		g->next[0] = (int)(span(s, 3, 7) * R);
		break;
	case NS_OCEAN:
		for (int k = 0; k < 2; k++) {
			Wave *w = &g->w[k];
			w->T = span(s, 7, 12), w->t = k ? w->T * 0.5f : w->T * 0.15f, w->size = span(s, 0.6f, 1), w->pan = k ? 0.65f : 0.35f;
			for (int c = 0; c < 2; c++) svf_set(&w->lp[c], 300, 0.7f), svf_set(&w->hp[c], 3000, 0.7f);
		}
		for (int c = 0; c < 2; c++) svf_set(&g->f[c], 280, 0.7f);
		break;
	case NS_STREAM:
		for (int c = 0; c < 2; c++) svf_set(&g->f[c], 1300, 0.6f), svf_set(&g->f[2 + c], 400, 0.7f);
		g->next[0] = wait_n(s, 90);
		break;
	case NS_FIRE:
		for (int c = 0; c < 2; c++) svf_set(&g->f[c], 450, 0.7f), svf_set(&g->f[2 + c], 2500, 0.8f);
		drift_init(&g->d[0], s, 0.3f, 1.2f), drift_init(&g->d[1], s, 0.2f, 0.8f), drift_init(&g->d[2], s, 3, 8);
		g->next[0] = wait_n(s, 6), g->next[1] = wait_n(s, 0.15f);
		break;
	case NS_WIND:
		for (int i = 0; i < 6; i++) drift_init(&g->d[i], s, 2.5f, 7);
		for (int c = 0; c < 2; c++) svf_set(&g->f[c], 500, 1.2f), svf_set(&g->f[2 + c], 1100, 18), svf_set(&g->f[4 + c], 200, 0.7f);
		break;
	case NS_FAN:
		for (int c = 0; c < 2; c++) svf_set(&g->f[c], 900, 0.7f);
		break;
	case NS_TRAIN:
		for (int c = 0; c < 2; c++) svf_set(&g->f[c], 250, 0.7f), svf_set(&g->f[2 + c], 700, 0.7f);
		drift_init(&g->d[0], s, 2, 6), drift_init(&g->d[1], s, 4, 10);
		g->t = 0, g->ph[0] = span(s, 1.05f, 1.25f);   /* (the beat: a car length at this speed) */
		break;
	case NS_CRICKETS:
		for (int i = 0; i < 5; i++) {
			Voice *v = &g->v[i];
			v->f = span(s, 4200, 5200), v->period = span(s, 0.35f, 0.9f), v->n = 2 + (int)(urnd(s) * 3);
			v->a = span(s, 0.012f, 0.02f), v->b = span(s, 0.01f, 0.018f);   /* (a pulse, the gap after it) */
			v->amp = span(s, 0.25f, 1) * 0.16f, v->pan = span(s, 0.1f, 0.9f), v->t = urnd(s) * v->period;
		}
		svf_set(&g->f[0], 4600, 10), svf_set(&g->f[1], 4100, 10), svf_set(&g->f[2], 300, 0.7f);
		break;
	case NS_BIRDS:
		for (int i = 0; i < 5; i++) {
			Voice *v = &g->v[i];
			v->state = (int)(urnd(s) * 4), v->f = span(s, 1900, 4400), v->amp = span(s, 0.35f, 1) * 0.22f;
			v->pan = span(s, 0.15f, 0.85f), v->t = span(s, 0.5f, 6), v->k = -1;   /* (k: the note sung; -1 resting, T to go) */
			bird_song(v, s);
		}
		for (int c = 0; c < 2; c++) svf_set(&g->f[c], 900, 0.5f), g->dl[c] = calloc(4096, sizeof(float));
		break;
	case NS_CAFE:
		for (int i = 0; i < 7; i++) {
			Voice *v = &g->v[i];
			v->f = urnd(s) < 0.5f ? span(s, 95, 140) : span(s, 170, 240);
			v->amp = span(s, 0.3f, 1), v->pan = span(s, 0.15f, 0.85f);
			v->state = urnd(s) < 0.5f, v->t = span(s, 0.2f, 3);   /* (talking or not, for T more) */
			v->f1c = v->f1t = 500, v->f2c = v->f2t = 1500;
			svf_set(&v->f1, 500, 6), svf_set(&v->f2, 1500, 8);
			drift_init(&v->dr, s, 0.3f, 1.0f);
		}
		verb_init(&g->vb);
		for (int c = 0; c < 2; c++) svf_set(&g->f[c], 200, 0.7f), svf_set(&g->f[2 + c], 4000, 1.2f);
		g->next[0] = wait_n(s, 0.35f), g->next[1] = (int)(span(s, 30, 90) * R);
		break;
	case NS_PURR:
		for (int c = 0; c < 2; c++) svf_set(&g->f[c], 800, 0.7f);
		g->ph[1] = span(s, 2.4f, 3.0f), g->ph[2] = span(s, 24, 27);   /* (a breath's length, the purr's rate) */
		break;
	}
	return g;
}
static void gen_free(NsGen *g) {
	if (!g) return;
	free(g->vb.buf), free(g->dl[0]), free(g->dl[1]);
	free(g);
}

static void thunder_start(NsGen *g) {
	uint32_t *s = &g->s;
	float dist = urnd(s);
	g->th_on = 1, g->th_t = 0, g->th_n = 3 + (int)(urnd(s) * 4);
	g->th_fc0 = 300 + 1400 * (1 - dist), g->th_lv = 1 - 0.6f * dist, g->th_pan = span(s, 0.2f, 0.8f);
	for (int i = 0; i < g->th_n; i++)
		g->th_s[i] = i ? span(s, 0.1f, 2.5f) : 0, g->th_a[i] = span(s, 0.05f, 0.4f), g->th_tau[i] = span(s, 0.7f, 2.5f),
		g->th_amp[i] = span(s, 0.4f, 1);
	if (dist < 0.4f) ev_noise(&g->ev, 0.5f * (1 - dist), 2200, 0.8f, 0.07f, g->th_pan);   /* (close: a crack first) */
}
static void bird_tick(NsGen *g, Voice *b, float *l, float *r) {
	uint32_t *s = &g->s;
	b->t -= 1 / R;
	if (b->k < 0) {   /* resting: the next phrase when its time comes */
		if (b->t > 0) return;
		if (urnd(s) < 0.15f) bird_song(b, s);   /* (now and then a new song) */
		b->k = 0, b->t = b->ndur[0], b->e = span(s, 0.97f, 1.03f);   /* (e: this phrase's pitch, a little off) */
		return;
	}
	int k = b->k;
	float d = b->ndur[k], x = 1 - b->t / d;   /* (x: how far into the note; past 1: the gap after it) */
	if (x < 1) {
		float f = (b->nf0[k] + (b->nf1[k] - b->nf0[k]) * sstep(x)) * b->e;
		if (b->ntr[k] > 0) b->ph2 = wrap1(b->ph2 + b->ntr[k] / R), f *= 1 + b->ndep[k] * fsin(b->ph2);
		b->ph = wrap1(b->ph + f / R);
		float e = fsin(x * 0.5f);   /* (sin(πx): up and down) */
		e = e * sqrtf(e);
		float y = (fsin(b->ph) + 0.12f * fsin(2 * b->ph)) * e * b->amp;
		*l += y * sqrtf(1 - b->pan), *r += y * sqrtf(b->pan);
	}
	if (b->t <= -b->ngap[k]) {   /* the gap over: the next note, or a rest */
		if (++b->k >= b->n) b->k = -1, b->t = span(s, 1.5f, 6.5f);
		else b->t = b->ndur[b->k];
	}
}
static void cafe_voice(NsGen *g, Voice *v, float *out) {
	uint32_t *s = &g->s;
	v->t -= 1 / R;
	if (v->t <= 0) {   /* talking ↔ quiet */
		v->state = !v->state, v->t = v->state ? span(s, 1, 5) : span(s, 0.5f, 4);
		v->c = 0, v->d = 0;   /* (the syllable's clock) */
	}
	if (v->state) {
		v->c -= 1 / R;
		if (v->c <= 0) {   /* a new syllable: its vowel (two formants), its length; some are a gap between words */
			static const float VF[][2] = {{730, 1090}, {530, 1840}, {300, 2200}, {570, 840}, {440, 1020}, {660, 1720}, {490, 1350}, {390, 1990}};
			int k = (int)(urnd(s) * 8);
			v->f1t = VF[k][0] * span(s, 0.9f, 1.1f), v->f2t = VF[k][1] * span(s, 0.9f, 1.1f);
			v->d = v->c = span(s, 0.09f, 0.22f);
			v->e = urnd(s) < 0.15f ? 0 : span(s, 0.6f, 1);
		}
	}
	float x = v->d > 0 ? 1 - v->c / v->d : 1, tgt = v->state && v->d > 0 ? v->e * fsin(sstep(x) * 0.5f) : 0;
	v->env += (tgt - v->env) * 0.004f;
	if (v->env < 1e-4f && !v->state) return;
	float f0 = v->f * (1 + 0.12f * drift(&v->dr, s));
	v->ph += f0 / R;
	if (v->ph >= 1) v->ph -= 1;
	float dt = f0 / R, p = v->ph, saw = 2 * p - 1;   /* (a polyBLEP sawtooth) */
	if (p < dt) { float t = p / dt; saw -= t + t - t * t - 1; }
	else if (p > 1 - dt) { float t = (p - 1) / dt; saw -= t * t + t + t + 1; }
	float src = saw * 0.8f + rnd(s) * 0.2f;
	if ((g->blk & 31) == 0) {
		v->f1c += (v->f1t - v->f1c) * 0.15f, v->f2c += (v->f2t - v->f2c) * 0.15f;
		svf_set(&v->f1, v->f1c, 6), svf_set(&v->f2, v->f2c, 8);
	}
	float y = svf_bp(&v->f1, src) + 0.6f * svf_bp(&v->f2, src);
	v->lp += (y - v->lp) * 0.3f;
	*out += v->lp * v->env * v->amp;
	out[1 + (v->pan > 0.5f)] += v->lp * v->env * v->amp * fabsf(v->pan - 0.5f);   /* (a little to one side) */
}
static void gen_tick(NsGen *g, float *l, float *r) {   /* one stereo sample, ~±1 */
	uint32_t *s = &g->s;
	float L = 0, Rr = 0;
	switch (g->kind) {
	case NS_WHITE:
		L = rnd(s), Rr = rnd(s);
		break;
	case NS_PINK:
		L = pink(&g->pk[0], rnd(s)), Rr = pink(&g->pk[1], rnd(s));
		break;
	case NS_BROWN:
		L = brown(&g->br[0], rnd(s)) * 0.6f, Rr = brown(&g->br[1], rnd(s)) * 0.6f;
		break;
	case NS_GREEN:
		L = svf_bp(&g->f[0], pink(&g->pk[0], rnd(s))) * 1.3f, Rr = svf_bp(&g->f[1], pink(&g->pk[1], rnd(s))) * 1.3f;
		break;
	case NS_RAIN: {
		float sw = 0.85f + 0.15f * drift(&g->d[0], s);
		for (int c = 0; c < 2; c++) {
			float x = svf_lp(&g->f[2 + c], svf_hp(&g->f[c], pink(&g->pk[c], rnd(s))));
			*(c ? &Rr : &L) = x * 0.55f * sw;
		}
		if (--g->next[0] <= 0) {   /* a drop */
			g->next[0] = wait_n(s, 55 * sw);
			float u = urnd(s);
			ev_noise(&g->ev, (0.04f + 0.5f * u * u * u) * sw, span(s, 1200, 6500), span(s, 2, 6), span(s, 0.002f, 0.012f), urnd(s));
		}
		if (--g->next[1] <= 0) {   /* a plink (a drop in a puddle) */
			g->next[1] = wait_n(s, 3);
			ev_sine(&g->ev, span(s, 0.02f, 0.08f), span(s, 900, 2600), 0.3f, span(s, 0.015f, 0.04f), urnd(s));
		}
		ev_run(&g->ev, s, &L, &Rr);
		break;
	}
	case NS_THUNDER: {
		float far = (0.55f + 0.45f * drift(&g->d[0], s)) * 0.35f;
		float bl = brown(&g->br[0], rnd(s)), brr = brown(&g->br[1], rnd(s));
		L = svf_lp(&g->f[0], bl) * far, Rr = svf_lp(&g->f[1], brr) * far;
		if (--g->next[0] <= 0) {
			if (!g->th_on) thunder_start(g);
			g->next[0] = (int)(span(s, 18, 50) * R);
		}
		if (g->th_on) {
			float t = g->th_t;
			if ((g->blk & 31) == 0) {   /* (the rolls' envelope and the band: every 32 samples, 0.7 ms) */
				float e = 0;
				for (int i = 0; i < g->th_n; i++) {
					float u = t - g->th_s[i];
					if (u < 0) continue;
					e += g->th_amp[i] * (u < g->th_a[i] ? u / g->th_a[i] : expf(-(u - g->th_a[i]) / g->th_tau[i]));
				}
				g->ph[0] = e;
				float fc = 110 + (g->th_fc0 - 110) * expf(-t / 1.6f);
				svf_set(&g->f[2], fc, 0.8f), svf_set(&g->f[3], fc * 0.92f, 0.8f);
			}
			float e = g->ph[0] * g->th_lv * (0.7f + 0.3f * drift(&g->d[1], s)) * 0.75f;
			float a = svf_lp(&g->f[2], brown(&g->br[2], rnd(s))), b = svf_lp(&g->f[3], brown(&g->br[3], rnd(s)));
			L += (a * (1.3f - g->th_pan) + b * 0.2f) * e, Rr += (b * (0.3f + g->th_pan) + a * 0.2f) * e;
			g->th_t += 1 / R;
			if (g->th_t > 14) g->th_on = 0;
		}
		ev_run(&g->ev, s, &L, &Rr);
		break;
	}
	case NS_OCEAN: {
		for (int c = 0; c < 2; c++) *(c ? &Rr : &L) = svf_lp(&g->f[c], brown(&g->br[c], rnd(s))) * 0.25f;
		for (int k = 0; k < 2; k++) {
			Wave *w = &g->w[k];
			if ((g->blk & 31) == 0) {   /* (the wave's envelope and band: every 32 samples) */
				float rise = 0.45f * w->T;
				if (w->t < rise) w->e = powf(sstep(w->t / rise), 1.5f), w->foam = 0;
				else w->e = expf(-(w->t - rise) / (0.25f * w->T)), w->foam = w->e * w->e;
				for (int c = 0; c < 2; c++) svf_set(&w->lp[c], 200 + 2600 * powf(w->e, 1.3f), 0.7f);
			}
			float e = w->e, foam = w->foam;
			for (int c = 0; c < 2; c++) {
				float x = svf_lp(&w->lp[c], pink(&g->pk[2 * k + c], rnd(s))) * e * w->size * 0.9f;
				x += svf_hp(&w->hp[c], rnd(s)) * foam * w->size * 0.08f;
				float p = c ? w->pan : 1 - w->pan;
				*(c ? &Rr : &L) += x * (0.4f + 0.9f * p);
			}
			w->t += 1 / R;
			if (w->t >= w->T) w->t = 0, w->T = span(s, 6.5f, 12), w->size = span(s, 0.55f, 1), w->pan = 1 - w->pan;
		}
		break;
	}
	case NS_STREAM: {
		float m = 0.8f + 0.2f * drift(&g->d[0], s);
		for (int c = 0; c < 2; c++) {
			float x = svf_bp(&g->f[c], pink(&g->pk[c], rnd(s))) * 0.3f + svf_lp(&g->f[2 + c], brown(&g->br[c], rnd(s))) * 0.15f;
			*(c ? &Rr : &L) = x * m;
		}
		if (--g->next[0] <= 0) {   /* a bubble: the smaller ones higher and quicker */
			g->next[0] = wait_n(s, 90 * m);
			float u = urnd(s), f0 = 350 * expf(u * 1.6f), a = urnd(s);
			ev_sine(&g->ev, (0.03f + 0.2f * a * a) * (1.3f - u * 0.6f), f0, 0.9f, 0.004f + 0.02f * (1 - u), span(s, 0.1f, 0.9f));
		}
		ev_run(&g->ev, s, &L, &Rr);
		break;
	}
	case NS_FIRE: {
		float roar = (0.65f + 0.35f * drift(&g->d[0], s)) * (0.8f + 0.2f * drift(&g->d[2], s)), hiss = drift01(&g->d[1], s);
		for (int c = 0; c < 2; c++) {
			float x = svf_lp(&g->f[c], brown(&g->br[c], rnd(s))) * 0.8f * roar;
			x += svf_bp(&g->f[2 + c], rnd(s)) * 0.06f * hiss;
			*(c ? &Rr : &L) = x;
		}
		int crack = --g->next[0] <= 0;
		if (crack) g->next[0] = wait_n(s, 9 * roar);
		if (g->burst > 0 && --g->burst_gap <= 0) crack = 1, g->burst--, g->burst_gap = (int)(span(s, 0.002f, 0.014f) * R);
		if (crack) {   /* a crackle (some start a burst of them) */
			float u = urnd(s);
			ev_noise(&g->ev, 0.06f + 0.9f * u * u * u * u, span(s, 1500, 6000), 1.2f, span(s, 0.0003f, 0.0015f), span(s, 0.3f, 0.7f));
			if (!g->burst && urnd(s) < 0.18f) g->burst = 3 + (int)(urnd(s) * 7), g->burst_gap = (int)(0.004f * R);
		}
		if (--g->next[1] <= 0) {   /* a log settling */
			g->next[1] = wait_n(s, 0.15f);
			ev_sine(&g->ev, span(s, 0.15f, 0.3f), span(s, 90, 170), -0.3f, span(s, 0.03f, 0.08f), 0.5f);
		}
		ev_run(&g->ev, s, &L, &Rr);
		break;
	}
	case NS_WIND: {
		if ((g->blk & 31) == 0)
			for (int c = 0; c < 2; c++) {
				float fc = 300 + 700 * drift01(&g->d[c], s), q = 0.8f + 1.4f * drift01(&g->d[2 + c], s);
				svf_set(&g->f[c], fc, q), svf_set(&g->f[2 + c], fc * 2.2f, 18);
			}
		else for (int c = 0; c < 4; c++) drift(&g->d[c], s);
		for (int c = 0; c < 2; c++) {
			float gu = drift01(&g->d[4 + c], s), gust = 0.2f + 0.8f * gu * gu;
			float src = brown(&g->br[c], rnd(s)) * 0.5f + pink(&g->pk[c], rnd(s)) * 0.5f;
			float x = svf_bp(&g->f[c], src) * gust * 1.1f;
			x += svf_bp(&g->f[2 + c], pink(&g->pk[2 + c], rnd(s))) * gust * gust * gust * 0.5f;
			x += svf_lp(&g->f[4 + c], brown(&g->br[2 + c], rnd(s))) * 0.12f;
			*(c ? &Rr : &L) = x;
		}
		break;
	}
	case NS_FAN: {
		g->ph[0] = wrap1(g->ph[0] + 21.3f / R), g->ph[1] = wrap1(g->ph[1] + 60.0f / R);
		float beat = 1 + 0.05f * fsin(g->ph[0]);
		float hum = 0.008f * (fsin(g->ph[1]) + 0.5f * fsin(2 * g->ph[1]) + 0.25f * fsin(3 * g->ph[1]));
		for (int c = 0; c < 2; c++) {
			float src = brown(&g->br[c], rnd(s)) * 0.6f + pink(&g->pk[c], rnd(s)) * 0.4f;
			*(c ? &Rr : &L) = svf_lp(&g->f[c], src) * beat * 0.75f + hum;
		}
		break;
	}
	case NS_TRAIN: {
		float rum = 0.6f + 0.25f * drift(&g->d[0], s);
		for (int c = 0; c < 2; c++) {
			float x = svf_lp(&g->f[c], brown(&g->br[c], rnd(s))) * 0.55f * rum;
			x += svf_bp(&g->f[2 + c], pink(&g->pk[c], rnd(s))) * 0.12f * rum;
			*(c ? &Rr : &L) = x;
		}
		/* clack-clack: two axles over a joint, then the next car's two; the beat a car's length */
		float beat = g->ph[0] * (1 + 0.03f * drift(&g->d[1], s));
		float t0 = g->t, t1 = g->t + 1 / R;
		static const float AT[4] = {0, 0.12f, 0.5f, 0.62f};
		for (int k = 0; k < 4; k++) {
			float at = AT[k] * beat;
			if (t0 < at && t1 >= at) {
				float a = span(s, 0.35f, 0.6f) * (k & 1 ? 0.85f : 1);
				ev_noise(&g->ev, a, span(s, 900, 1400), 2.5f, span(s, 0.012f, 0.025f), span(s, 0.4f, 0.6f));
				ev_sine(&g->ev, a * 0.8f, span(s, 65, 80), -0.2f, 0.05f, 0.5f);
			}
		}
		g->t = t1;
		if (g->t >= beat) g->t -= beat;
		ev_run(&g->ev, s, &L, &Rr);
		break;
	}
	case NS_CRICKETS: {
		g->ph[0] = wrap1(g->ph[0] + 27.0f / R), g->ph[1] = wrap1(g->ph[1] + 23.0f / R);
		float a0 = 0.5f + 0.5f * fsin(g->ph[0]), a1 = 0.5f + 0.5f * fsin(g->ph[1]);
		float ch = svf_bp(&g->f[0], rnd(s)) * a0 * a0 * 0.05f + svf_bp(&g->f[1], rnd(s)) * a1 * a1 * 0.04f;
		float bed = svf_lp(&g->f[2], brown(&g->br[0], rnd(s))) * 0.03f;
		L = ch + bed, Rr = ch * 0.8f + bed;
		for (int i = 0; i < 5; i++) {
			Voice *v = &g->v[i];
			v->t += 1 / R;
			if (v->t >= v->period) {   /* the next chirp (or a rest now and then) */
				v->t -= v->period;
				v->state = urnd(s) < 0.03f ? (int)(span(s, 2, 8) / v->period) : v->state > 0 ? v->state - 1 : 0;
				v->e = span(s, 0.96f, 1.04f);
			}
			if (v->state) continue;
			float pl = v->a + v->b, tt = v->t * v->e;
			int k = (int)(tt / pl);
			if (k >= v->n) continue;
			float x = (tt - k * pl) / v->a;
			if (x >= 1) continue;
			v->ph = wrap1(v->ph + v->f / R);
			float e = fsin(x * 0.5f);
			float y = (fsin(v->ph) + 0.1f * fsin(2 * v->ph)) * e * e * v->amp;
			L += y * sqrtf(1 - v->pan), Rr += y * sqrtf(v->pan);
		}
		break;
	}
	case NS_BIRDS: {
		float air = 0.04f * (0.6f + 0.4f * drift(&g->d[0], s));
		L = svf_bp(&g->f[0], pink(&g->pk[0], rnd(s))) * air, Rr = svf_bp(&g->f[1], pink(&g->pk[1], rnd(s))) * air;
		float bl = 0, br = 0;
		for (int i = 0; i < 5; i++) bird_tick(g, &g->v[i], &bl, &br);
		/* an echo off the trees: 41 and 57 ms, crossed */
		int a = g->dl_at, n0 = (a - (int)(0.041f * R)) & 4095, n1 = (a - (int)(0.057f * R)) & 4095;
		float el = g->dl[1][n1] * 0.3f, er = g->dl[0][n0] * 0.3f;
		g->dl[0][a] = bl + er * 0.4f, g->dl[1][a] = br + el * 0.4f;
		g->dl_at = (a + 1) & 4095;
		L += bl + el, Rr += br + er;
		break;
	}
	case NS_CAFE: {
		float v3[3] = {0, 0, 0};   /* (the voices: mono, then a little extra left, right) */
		for (int i = 0; i < 7; i++) cafe_voice(g, &g->v[i], v3);
		float cl = 0, cr = 0;
		if (--g->next[0] <= 0) {   /* a cup or a spoon (some stir: a few quick clinks) */
			g->next[0] = wait_n(s, 0.35f);
			g->burst = urnd(s) < 0.2f ? 4 + (int)(urnd(s) * 4) : 1, g->burst_gap = 1;
			g->ph[3] = span(s, 1900, 3100), g->ph[2] = g->burst > 1 ? 0.04f : span(s, 0.06f, 0.18f), g->ph[1] = urnd(s);
		}
		if (g->burst > 0 && --g->burst_gap <= 0) {
			static const float P[3] = {1, 2.76f, 5.4f}, T[3] = {0.22f, 0.12f, 0.06f};
			float fb = g->ph[3] * span(s, 0.98f, 1.02f), a = g->ph[2];
			for (int k = 0; k < 3; k++) ev_sine(&g->ev, a / (1 + k), fb * P[k], 0, T[k] * span(s, 0.6f, 1.1f), g->ph[1]);
			g->burst--, g->burst_gap = (int)(span(s, 0.09f, 0.14f) * R);
		}
		ev_run(&g->ev, s, &cl, &cr);
		float st = 0;   /* the steam wand: a few seconds every minute or two */
		if (--g->next[1] <= 0) g->next[1] = (int)(span(s, 50, 150) * R), g->t = 0, g->ph[0] = span(s, 3, 6);
		if (g->ph[0] > 0) {
			float d = g->ph[0], x = g->t;
			st = x < 0.3f ? x / 0.3f : x > d - 1 ? (d - x) : 1;
			if (st < 0) st = 0, g->ph[0] = 0;
			g->t += 1 / R;
		}
		float room = 0.1f;
		float send = v3[0] * 0.5f + (cl + cr) * 0.5f;
		for (int c = 0; c < 2; c++) {
			float x = v3[0] * 0.35f + v3[1 + c] * 0.35f + (c ? cr : cl);
			x += verb_run(&g->vb, c, send) * 0.9f;
			x += svf_lp(&g->f[c], brown(&g->br[c], rnd(s))) * room;
			x += svf_bp(&g->f[2 + c], rnd(s)) * st * 0.05f;
			*(c ? &Rr : &L) = x;
		}
		break;
	}
	case NS_PURR: {
		float br_len = g->ph[1];
		g->t += 1 / R;
		if (g->t >= br_len) g->t -= br_len;
		float x = g->t / br_len, b;   /* in for 45% of the breath, out for 50%, a little rest */
		if (x < 0.45f) b = 0.7f * fsin(x / 0.45f * 0.5f);
		else if (x < 0.95f) b = fsin((x - 0.45f) / 0.5f * 0.5f);
		else b = 0;
		b = sqrtf(b);
		g->ph[0] = wrap1(g->ph[0] + g->ph[2] * (x < 0.45f ? 1.0f : 0.94f) / R);
		float pu = fsin(g->ph[0]);
		pu = pu > 0 ? pu * pu * pu : 0;
		float src = brown(&g->br[0], rnd(s)) * 0.7f + pink(&g->pk[0], rnd(s)) * 0.3f;
		float y = svf_lp(&g->f[0], src) * (0.15f + 0.85f * pu) * b * 1.4f;
		L = y, Rr = y * 0.92f + svf_lp(&g->f[1], src) * 0.02f;
		break;
	}
	}
	g->blk++;
	*l = L, *r = Rr;
}

/* ---- the mix --------------------------------------------------------------------------------------------------- */
void ns_init(NsMix *m, uint32_t seed) {
	memset(m, 0, sizeof(*m));
	m->seed = seed ? seed : 0x12345678u;
	m->gain = m->gain_cur = 1;
}
void ns_set(NsMix *m, int kind, int level) {
	if (kind < 0 || kind >= NS_N) return;
	if (level < 0) level = 0;
	if (level > 100) level = 100;
	m->want[kind] = level ? powf(level / 100.0f, 1.6f) * NORM[kind] : 0;   /* (a fader's curve) */
}
void ns_gain(NsMix *m, float g) { m->gain = g < 0 ? 0 : g > 1 ? 1 : g; }
int ns_sounding(const NsMix *m) {
	int n = 0;
	for (int k = 0; k < NS_N; k++) n += m->g[k] != NULL;
	return n;
}
void ns_render(NsMix *m, float *lr, int frames) {
	memset(lr, 0, sizeof(float) * 2 * (size_t)frames);
	const float k = 1.0f / (0.12f * R);   /* (a fade: ~0.5 s to settle) */
	for (int s = 0; s < NS_N; s++) {
		if (m->want[s] > 0 && !m->g[s]) {
			xs(&m->seed);
			m->g[s] = gen_new(s, m->seed ^ (uint32_t)(s * 2654435761u));
			for (int i = 0; i < NS_RATE / 2 && m->g[s]; i++) {   /* (half a second in first: filters settled, events going) */
				float a, b;
				gen_tick(m->g[s], &a, &b);
			}
		}
		NsGen *g = m->g[s];
		if (!g) continue;
		float c = m->cur[s], w = m->want[s];
		for (int i = 0; i < frames; i++) {
			float a, b;
			gen_tick(g, &a, &b);
			c += (w - c) * k;
			lr[2 * i] += a * c, lr[2 * i + 1] += b * c;
		}
		m->cur[s] = c;
		if (w == 0 && c < 1e-4f) gen_free(g), m->g[s] = NULL, m->cur[s] = 0;
	}
	float gc = m->gain_cur, gw = m->gain;
	for (int i = 0; i < frames; i++) {
		gc += (gw - gc) * k;
		for (int c = 0; c < 2; c++) {
			float x = lr[2 * i + c] * gc * MASTER, ax = fabsf(x);
			if (ax > 0.7f) x = (x > 0 ? 1 : -1) * (0.7f + 0.3f * tanhf((ax - 0.7f) / 0.3f));   /* (a soft knee, never past 1) */
			lr[2 * i + c] = x;
		}
	}
	m->gain_cur = gc;
}
void ns_free(NsMix *m) {
	for (int s = 0; s < NS_N; s++) gen_free(m->g[s]), m->g[s] = NULL;
}

#ifdef NOISE_WAV
/* ---- the Mac's preview (tools/noise-preview.sh): `noise-wav OUT.wav SECONDS id:level…` (or a preset's name), a
 * 16-bit stereo WAV, and its RMS, peak and how long it took ------------------------------------------------------- */
#include <stdio.h>
#include <time.h>
static void put32(FILE *f, uint32_t v) { fputc((int)(v & 255), f), fputc((int)(v >> 8 & 255), f), fputc((int)(v >> 16 & 255), f), fputc((int)(v >> 24), f); }
static void put16(FILE *f, uint16_t v) { fputc(v & 255, f), fputc(v >> 8, f); }
static void apply(NsMix *m, const char *mix) {   /* "id:level,id:level" */
	char b[256];
	snprintf(b, sizeof(b), "%s", mix);
	for (char *t = strtok(b, ", "); t; t = strtok(NULL, ", ")) {
		char *c = strchr(t, ':');
		int lv = c ? atoi(c + 1) : 60;
		if (c) *c = 0;
		int k = ns_find(t);
		if (k < 0) { fprintf(stderr, "no such sound: %s\n", t); exit(1); }
		ns_set(m, k, lv);
	}
}
int main(int argc, char **argv) {
	if (argc < 4) { fprintf(stderr, "usage: noise-wav OUT.wav SECONDS id:level… | preset NAME\n"); return 1; }
	int secs = atoi(argv[2]), n = secs * NS_RATE;
	NsMix m;
	ns_init(&m, 0xC0FFEEu);
	float vol = getenv("NOISE_VOL") ? (float)atof(getenv("NOISE_VOL")) : 70;   /* (the app's volume: 70 unless set) */
	ns_gain(&m, vol * vol / 10000.0f), m.gain_cur = m.gain;
	if (!strcmp(argv[3], "preset")) {
		int ok = 0;
		for (int i = 0; i < NS_NPRESETS; i++)
			if (argc > 4 && !strcmp(ns_presets[i].name, argv[4])) apply(&m, ns_presets[i].mix), ok = 1;
		if (!ok) { fprintf(stderr, "no such preset\n"); return 1; }
	} else
		for (int i = 3; i < argc; i++) apply(&m, argv[i]);
	FILE *f = fopen(argv[1], "wb");
	if (!f) return 1;
	fwrite("RIFF", 1, 4, f), put32(f, 36 + (uint32_t)n * 4), fwrite("WAVEfmt ", 1, 8, f);
	put32(f, 16), put16(f, 1), put16(f, 2), put32(f, NS_RATE), put32(f, NS_RATE * 4), put16(f, 4), put16(f, 16);
	fwrite("data", 1, 4, f), put32(f, (uint32_t)n * 4);
	static float buf[2 * 1024];
	double sum = 0, peak = 0, suma = 0;
	/* A-weighting, roughly: its poles as one-pole filters (high-passes at 20.6 ×2, 107.7, 737.9 Hz; low-passes at
	 * 12194 ×2), for comparing how loud the sounds are, not for metering */
	static const double AP[6] = {20.6, 20.6, 107.7, 737.9, 12194, 12194};
	double ast[2][6][2] = {{{0}}};
	clock_t c0 = clock();
	for (int done = 0; done < n;) {
		int k = n - done < 1024 ? n - done : 1024;
		ns_render(&m, buf, k);
		for (int i = 0; i < 2 * k; i++) {
			float x = buf[i];
			if (x != x) { fprintf(stderr, "NaN at %d\n", done + i / 2); return 1; }
			sum += (double)x * x;
			if (fabsf(x) > peak) peak = fabsf(x);
			double y = x;
			for (int j = 0; j < 6; j++) {
				double a = exp(-2 * M_PI * AP[j] / NS_RATE), *st = ast[i & 1][j];
				if (j < 4) { double o = a * (st[1] + y - st[0]); st[0] = y, st[1] = o, y = o; }
				else { st[1] = (1 - a) * y + a * st[1]; y = st[1]; }
			}
			suma += y * y;
			put16(f, (uint16_t)(int16_t)lrintf(x * 32767));
		}
		done += k;
	}
	fclose(f);
	double cpu = (double)(clock() - c0) / CLOCKS_PER_SEC;
	printf("%-28s rms %5.1f dBFS  A %5.1f dB  peak %.3f  %.2f%% of real time\n", argv[1],
	       20 * log10(sqrt(sum / (2.0 * n)) + 1e-9), 20 * log10(sqrt(suma / (2.0 * n)) * 1.26 + 1e-9), peak, 100 * cpu / secs);
	ns_free(&m);
	return 0;
}
#endif
