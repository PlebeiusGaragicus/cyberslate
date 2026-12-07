/*
 * noise_synth.h — Pink Noise's sounds (2026-11-14): every one made as it plays, from noise, filters and a few
 * oscillators (no recordings: nothing to download, nothing loops). noise_synth.c; rossini-noise (rossini_noise.c) plays a
 * mix of them, the app (app_pinknoise.c) uses the tables, tools/noise-preview.sh renders them to WAVs on the Mac.
 */
#ifndef NOISE_SYNTH_H
#define NOISE_SYNTH_H
#include <stdint.h>

#define NS_RATE 44100
#define NS_MAX_ON 5   /* sounds in a mix at once (the app's limit; the synth takes any) */

enum {
	NS_WHITE, NS_PINK, NS_BROWN, NS_GREEN,
	NS_RAIN, NS_THUNDER, NS_OCEAN, NS_STREAM,
	NS_FIRE, NS_WIND, NS_FAN, NS_TRAIN,
	NS_CRICKETS, NS_BIRDS, NS_CAFE, NS_PURR,
	NS_N
};
typedef struct { const char *id, *name; } NsSound;
extern const NsSound ns_sounds[NS_N];   /* in the grid's order */
int ns_find(const char *id);            /* its index, -1 */

/* the built-in mixes: "id:level,id:level" (levels 0–100) */
typedef struct { const char *name, *mix; } NsPreset;
#define NS_NPRESETS 8
extern const NsPreset ns_presets[NS_NPRESETS];

typedef struct NsGen NsGen;
typedef struct {
	float want[NS_N], cur[NS_N];   /* each sound's level (amplitude 0–1): the target, and where its fade is */
	NsGen *g[NS_N];                /* made as a sound comes in, freed once it has faded out */
	float gain, gain_cur;          /* the volume (0–1), smoothed the same way */
	uint32_t seed;
} NsMix;
void ns_init(NsMix *m, uint32_t seed);
void ns_set(NsMix *m, int kind, int level);   /* level 0–100 (0: out); it fades there over ~0.5 s */
void ns_gain(NsMix *m, float g);               /* 0–1 */
void ns_render(NsMix *m, float *lr, int frames);   /* FRAMES stereo frames, interleaved, within ±1 (a soft knee) */
int ns_sounding(const NsMix *m);               /* sounds in it now (fading ones too) */
void ns_free(NsMix *m);
#endif
