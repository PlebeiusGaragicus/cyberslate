/*
 * rossini_tts.c — `rossini-tts`: the Reader's voice on the Kindle Basic 2024 (2026-11-04). Amazon's own on-device
 * neural engine (libtts_engine.so: IVONA's "NTTS" Joanna, an acoustic model + MelGAN vocoder on TensorFlow Lite 2.10,
 * 24 kHz) driven directly, and the audio played through libaudioClient (audiomgrd → Bluetooth headphones). Nothing of
 * Amazon's TTS daemon or UI is used. Measured on the Basic (lab/tts-bench/, NOTES 2026-11-04): ~0.3 s of CPU per second of
 * speech, the first audio after ~0.2 s, rate_factor 0.67–4 (the cost follows the speech's length).
 *
 * It is its own program because the engine and libaudioClient are glibc libraries and bin/rossini is static musl: the
 * Reader (rossini/src/app_reader.c, reader_tts_* hooks; rossini/src/tts.c) starts it with pipes and kills it when
 * it closes (it also dies with the Reader: PR_SET_PDEATHSIG, and on EOF on stdin). Lines in, on stdin:
 *   say ID TEXT    queue a sentence (TEXT to the end of the line; plain text, no SSML)
 *   sayx ID VOICE RATE VOL PITCH PAUSE TEXT   the same, "expressive" (2026-11-04, the Reader's Expressive switch): VOICE
 *                  0 (TTS_VOICE/TTS_ADDON, the narrator's) or 1 (TTS_VOICE2/TTS_ADDON2, if set: the dialogue's other voice;
 *                  a second engine instance, loaded at start), RATE × the
 *                  speed (rate_factor), VOL = volume_factor (0–1.6), PITCH × by our own resampling (the engine's
 *                  pitch_factor does nothing to the neural voice; its length is pre-compensated with rate_factor, the
 *                  timbre moves with it), the engine's silence at both ends trimmed to 40 ms and PAUSE ms added after
 *   stop           drop everything queued and playing (the audio is flushed), answer "stopped"
 *   pause | resume the audio, at once
 *   rate F         the speaking rate from the next sentence on (to the voice's max; below its min, 0.67, the
 *                  speech is stretched by us: stretch())
 *   click KIND     a short sound for a tap on the player (play, pause, back, fwd; 2026-11-13): audio_shared.h part 4
 *   gain F         the volume, 0–1, × every sample from the next 100 ms on (2026-11-04: the player's volume bar; with
 *                  Bluetooth output audiomgrd's speakerVolume stays at its 80 and ignores sets)
 *   sayc ID VOICE RATE VOL PITCH PAUSE CVOICE CRATE TEXT   (2026-11-09) the same piece in one of the Studio's voices
 *                  (CVOICE, e.g. bm_george; CRATE × the speed), fetched from ABVStudio's voice API or taken from the
 *                  book's saved audio; without either (no Wi-Fi, a timeout, any answer but 200) it is said as
 *                  `sayx ID VOICE RATE VOL PITCH PAUSE TEXT` would say it (VOICE -1: it isn't said at all, and the
 *                  answer is `nosay ID`: a sample of a voice). See "the Studio's voices" below
 *   fetch CVOICE TEXT | fetchstop   read ahead: that piece's audio saved if it isn't yet, nothing played; drop them
 *   save CVOICE TEXT | savestop     the same in a second queue, served after the read-ahead (a whole book for offline)
 *   quit
 * Lines out, on stdout, as the audio is heard (the player keeps the audio's clock: see play_main):
 *   ready MIN MAX NVOICES CLOUD | start ID | word ID START END | end ID | stopped | err ID MESSAGE | button N | out 0 |
 *   out 1 NAME | cloud 1 | cloud 0 REASON (the Studio answers / doesn't, on every change) | saved DONE REFUSED LEFT
 *   (the save queue, counted from the last savestop, which is answered "saved 0 0 0") | savewait REASON (it waits for
 *   the network) | savefail REASON
 * out: the headphones gone (0) or connected (1, their name), at start and on every change (2026-11-07, out_main);
 * with none the audio is held, whatever the Reader sends, until they're back.
 * button N: a headphone button (2026-11-04): AVRCP passthrough reaches acsbtfd, which broadcasts
 * com.lab126.btfd.media:BTavrcpCommand with N (the user's single-button pair: one press 0 = Play, two 3 = Next, three
 * 4 = Previous); nothing of Amazon's listens while Audible is closed, so a thread here does, through receive-broadcast
 * START END are byte offsets of the word in the sentence's TEXT, from the engine's marks.
 * Bluetooth (2026-11-06): while it plays it tells acsbtfd a player is active (playermgr's playback events, by
 * dbus-send), or the headphones were disconnected as idle 20 minutes after they connected (see bt_send).
 *
 * The engine's ABI (TTS_ENGINE_1_6, decompiled for the Oasis 3; the same on the Basic) is in lab/tts/tts-hello.c; the
 * rate parameter ("get:rate_factor:min|max", "set:rate_factor": libIvonaEInkAPI's WorkerThread::set_voice_param) and
 * the marks are from lab/tts-bench/ivona-bench.c. A mark is 5 words {type, ?, start, end, sample}: type 1 a word, 2 a
 * sentence, 4 a phoneme (word 1 its name), 5 the voice; START/END byte offsets in the text, SAMPLE from the start of
 * the chunk tts_streamer_synth returned it with.
 *
 * Build (tools/build-rossini.sh): zig cc -target arm-linux-gnueabihf.2.20 -mcpu=cortex_a7 -O2 -s -o rossini-tts
 *   rossini_tts.c sonic.o -ldl -lpthread -lm (minimp3 and Sonic from rossini/src/third_party). printf to stdout is not used at all (a dynamic zig binary must not import the
 * stdout/stderr data symbols on these devices: lab/audiobook/README-EXPERIMENT.md): every line goes out with write().
 */
#include <dlfcn.h>
#include <sys/wait.h>
#include <fcntl.h>
#include <errno.h>
#include <math.h>
#include <pthread.h>
#include <signal.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/prctl.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <time.h>
#include <unistd.h>

#define MINIMP3_IMPLEMENTATION
#include "third_party/minimp3.h"
#include "third_party/sonic.h"

typedef struct {
	uint32_t rate, nsamples;
	int16_t *pcm;
	uint32_t nmarks;
	uint32_t *marks;
	uint32_t flag;
} tts_wave;

/* the engine */
static void (*e_init)(void);
static void *(*e_create)(void);
static void (*e_setvox)(void *, const char *);
static void *(*e_loadvoice)(void *, const char *);
static void *(*e_addon)(void *, const char *);
static int (*e_srate)(void *);
static int (*e_param)(void *, const char *, void *);
static void *(*e_start)(void *, const char *, float);
static tts_wave *(*e_synth)(void *, int);
static int (*e_stop)(void *);
static void (*e_wavedel)(tts_wave *);
/* the audio */
static int (*a_init)(int *, int *);
static int (*a_samples)(int, const void *, int, void *);
static int (*a_pause)(int);
static int (*a_resume)(int);
static int (*a_flush)(int);
static int (*a_drain)(int);
static int (*a_destroy)(int *, void *, void *, void *);

typedef struct { void *inst, *voice; float rate_set, vol_set; } Voice;
static Voice V[2];   /* 0 the narrator's, 1 the dialogue's other voice (NULL voice: none) */
static int nvoice;
static int srate = 24000, ahandle;
static float rate_min = 0.67f, rate_max = 4.0f, rate_want = 1.0f;
static float gain = 1.0f;   /* `gain F`: the player's volume, 0–1 on the samples (audiomgrd's own can't be set: NOTES) */

/* ---- output ------------------------------------------------------------------------------------------------- */
#define AUDIO_SHARED_PART 1
#include "audio_shared.h"

/* ---- the queues: sentences to synthesize, sentences synthesized ------------------------------------------- */
typedef struct Item {
	struct Item *next;
	int id, gen;
	int x, pause_ms, voice;       /* sayx: expressive (the fields below), its pause after, the voice (0 or 1) */
	float rate_mul, vol, pitch;
	int cloud;            /* sayc: one of the Studio's voices (cvoice, crate × the speed), the fields above its fallback */
	char cvoice[64];
	float crate;
	char *text;
	int16_t *pcm;
	long n;               /* samples */
	uint32_t (*words)[3]; /* {start, end, sample} */
	int nwords;
} Item;
static pthread_mutex_t mu = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t cv = PTHREAD_COND_INITIALIZER;
static Item *to_synth, *to_play;   /* FIFOs */
static int gen, paused, quitting, debug, need_reset, handed;   /* handed: audio given to the stream since it opened */
static int noout;   /* no headphones (2026-11-07): held like a pause, but neither `stop` nor `resume` lets it go (out_main) */
#define HELD (paused || noout)
#define AHEAD 2   /* sentences synthesized and waiting at most (each ~0.3 × its length to make) */

static void reset_stream(void);
static void item_free(Item *it) {
	if (!it) return;
	free(it->text), free(it->pcm), free(it->words), free(it);
}
static void push_tail(Item **q, Item *it) {
	it->next = NULL;
	while (*q) q = &(*q)->next;
	*q = it;
}
static int qlen(Item *q) {
	int n = 0;
	for (; q; q = q->next) n++;
	return n;
}
static void drop_all(Item **q) {
	while (*q) {
		Item *n = (*q)->next;
		item_free(*q);
		*q = n;
	}
}

/* ---- synthesis -------------------------------------------------------------------------------------------- */
/* the resampler: a windowed sinc (TAPS taps, Blackman, PHASES fractional positions tabulated, the cutoff lowered by the
 * ratio when reading faster than 1: no aliasing). Linear interpolation was used first and muffled the voice (the user,
 * 2026-11-04: "more muffled now": −1.4 dB of the treble share at a 1% shift, measured; this one −0.0 dB) */
#define TAPS 16
#define PHASES 256
static float kern[PHASES + 1][TAPS];
static double kern_cut = -1;
static void kern_make(double cut) {
	if (cut == kern_cut) return;
	kern_cut = cut;
	for (int ph = 0; ph <= PHASES; ph++) {
		double fr = (double)ph / PHASES, sum = 0;
		for (int j = 0; j < TAPS; j++) {
			double x = (j - (TAPS / 2 - 1)) - fr, k = 0;
			if (fabs(x) < TAPS / 2) {
				double sn = x == 0 ? 1 : sin(M_PI * x * cut) / (M_PI * x * cut);
				double wn = 0.42 + 0.5 * cos(M_PI * x / (TAPS / 2)) + 0.08 * cos(2 * M_PI * x / (TAPS / 2));
				k = sn * wn;
			}
			kern[ph][j] = (float)k, sum += k;
		}
		for (int j = 0; j < TAPS; j++) kern[ph][j] = (float)(kern[ph][j] / sum);
	}
}
/* sayx: the engine's silence at the ends trimmed (40 ms kept), the pitch moved by resampling (×PITCH, the length
 * ÷PITCH, already pre-compensated by the rate), PAUSE ms of silence after; the word marks follow */
static void express(Item *it, double pitch) {
	long a = 0, b = it->n, keep = srate / 25;
	while (a < b && abs(it->pcm[a]) < 300) a++;
	while (b > a && abs(it->pcm[b - 1]) < 300) b--;
	a = a > keep ? a - keep : 0, b = b + keep < it->n ? b + keep : it->n;
	if (b <= a) a = 0, b = it->n;
	double p = pitch > 0.5 && pitch < 2.0 ? pitch : 1.0;
	long n = (long)((b - a - 1) / p), pad = (long)it->pause_ms * srate / 1000;
	int16_t *o = malloc(sizeof(int16_t) * (size_t)(n + pad + 1));
	if (!o) return;
	if (p == 1.0) memcpy(o, it->pcm + a, sizeof(int16_t) * (size_t)n);
	else {
		kern_make((p > 1 ? 1 / p : 1.0) * 0.97);
		for (long i = 0; i < n; i++) {
			double t = a + i * p;
			long k0 = (long)t;
			const float *r = kern[(int)((t - k0) * PHASES + 0.5)];
			float acc = 0;
			for (int j = 0; j < TAPS; j++) {
				long k = k0 - (TAPS / 2 - 1) + j;
				acc += r[j] * it->pcm[k < 0 ? 0 : k >= it->n ? it->n - 1 : k];
			}
			o[i] = (int16_t)(acc > 32767 ? 32767 : acc < -32768 ? -32768 : acc);
		}
	}
	memset(o + n, 0, sizeof(int16_t) * (size_t)pad);
	for (int w = 0; w < it->nwords; w++) {
		long s = (long)it->words[w][2] - a;
		it->words[w][2] = (uint32_t)(s > 0 ? s / p : 0);
	}
	free(it->pcm);
	it->pcm = o, it->n = n + pad;
}
/* slower than the engine goes (its rate_factor stops at 0.67; the player offers 0.4 and 0.6, the user 2026-11-04): the
 * speech stretched ×ST in time, its pitch kept, by WSOLA: 20 ms Hann frames laid at a 10 ms hop, each taken from
 * within ±4 ms of its ideal place in the input where it best continues the frame before (cross-correlation); the word
 * marks stretched with it */
static void stretch(Item *it, double st) {
	int N = srate / 50, H = N / 2, D = srate / 250;
	if (st <= 1.001 || it->n < 2 * N + 2 * D) return;
	long nout = (long)(it->n * st);
	float *acc = calloc((size_t)(nout + N), sizeof(float)), *win = malloc(sizeof(float) * (size_t)N);
	int16_t *o = malloc(sizeof(int16_t) * (size_t)nout);
	if (!acc || !win || !o) { free(acc), free(win), free(o); return; }
	for (int i = 0; i < N; i++) win[i] = 0.5f - 0.5f * cosf(6.2831853f * i / N);
	const int16_t *in = it->pcm;
	long prev = 0, last = it->n - N;
	for (long k = 0; k * H < nout; k++) {
		long ideal = (long)(k * H / st), best = ideal > last ? last : ideal;
		if (k > 0) {
			long nat = prev + H > last ? last : prev + H;
			double bc = -1e30;
			for (long c = ideal - D; c <= ideal + D; c++) {
				if (c < 0 || c > last) continue;
				double cr = 0;
				for (int i = 0; i < N; i += 2) cr += (double)in[c + i] * in[nat + i];
				if (cr > bc) bc = cr, best = c;
			}
		}
		for (int i = 0; i < N && k * H + i < nout + N; i++) acc[k * H + i] += in[best + i] * win[i];
		prev = best;
	}
	for (long i = 0; i < nout; i++) o[i] = (int16_t)(acc[i] > 32767 ? 32767 : acc[i] < -32768 ? -32768 : acc[i]);
	for (int w = 0; w < it->nwords; w++) it->words[w][2] = (uint32_t)(it->words[w][2] * st);
	free(acc), free(win), free(it->pcm);
	it->pcm = o, it->n = nout;
}
static int cloud_item(Item *it);
static int engine_need(void);
static double level_db(const int16_t *pcm, long n);
static void level_voice(const char *voice, int16_t *pcm, long n);
static double cpu_s(void) {   /* this thread's CPU time (TTS_DEBUG: what a piece costs to make) */
	struct timespec t;
	clock_gettime(CLOCK_THREAD_CPUTIME_ID, &t);
	return t.tv_sec + t.tv_nsec / 1e9;
}
static double level_db(const int16_t *pcm, long n) {   /* the speech's level: RMS of the samples above the noise, dBFS */
	double sq = 0;
	long k = 0;
	for (long i = 0; i < n; i++)
		if (abs(pcm[i]) > 200) sq += (double)pcm[i] * pcm[i], k++;
	return k ? 10 * log10(sq / k / (32768.0 * 32768.0)) : -99;
}
static double loud_db(const Item *it) { return level_db(it->pcm, it->n); }
static void synth_one(Item *it) {
	double c0 = cpu_s();
	if (it->cloud && cloud_item(it)) {
		if (debug && it->n > 0)
			say_line("dbg piece %d studio %s: %.2f s of audio, %.0f ms of CPU, %.1f dB", it->id, it->cvoice, (double)it->n / srate,
				 (cpu_s() - c0) * 1000, loud_db(it));
		return;
	}   /* (one of the Studio's voices; else as sayx, below) */
	if (it->cloud && it->voice < 0) {   /* (VOICE -1: this voice or nothing, a sample of it; never another voice's) */
		pthread_mutex_lock(&mu);
		int cur = it->gen == gen;
		pthread_mutex_unlock(&mu);
		if (cur) say_line("nosay %d", it->id);
		return;
	}
	if (!engine_need()) { say_line("err %d no voice on this Kindle", it->id); return; }
	float want = it->x ? rate_want * it->rate_mul / (it->pitch > 0 ? it->pitch : 1) : rate_want;
	Voice *vc = &V[it->voice > 0 && it->voice < nvoice ? it->voice : 0];
	void *voice = vc->voice;
	if (want != vc->rate_set) {
		float r = want < rate_min ? rate_min : want > rate_max ? rate_max : want;
		e_param(voice, "set:rate_factor", &r);
		vc->rate_set = want;
	}
	float vol = it->x ? (it->vol < 0 ? 0 : it->vol > 1.6f ? 1.6f : it->vol) : 1.0f;
	if (vol != vc->vol_set) e_param(voice, "set:volume_factor", &vol), vc->vol_set = vol;
	void *s = e_start(voice, it->text, 20.0f);   /* (20: as fast as it can; 1 paces the streamer to real time) */
	if (!s) { say_line("err %d synthesis did not start", it->id); return; }
	long cap = srate * 4;
	it->pcm = malloc(sizeof(int16_t) * cap);
	int wcap = 32;
	it->words = malloc(sizeof(*it->words) * wcap);
	tts_wave *w;
	while ((w = e_synth(s, srate / 4)) != NULL) {
		for (uint32_t k = 0; k < w->nmarks && w->marks; k++) {
			uint32_t *m = w->marks + 5 * k;
			if (m[0] != 1) continue;   /* (words only) */
			if (it->nwords == wcap) it->words = realloc(it->words, sizeof(*it->words) * (wcap *= 2));
			it->words[it->nwords][0] = m[2], it->words[it->nwords][1] = m[3];
			it->words[it->nwords][2] = (uint32_t)it->n + m[4];
			it->nwords++;
		}
		if (w->nsamples && w->pcm) {
			if (it->n + (long)w->nsamples > cap) {
				while (it->n + (long)w->nsamples > cap) cap *= 2;
				it->pcm = realloc(it->pcm, sizeof(int16_t) * cap);
			}
			memcpy(it->pcm + it->n, w->pcm, sizeof(int16_t) * w->nsamples);
			it->n += w->nsamples;
		}
		e_wavedel(w);
		int g;
		pthread_mutex_lock(&mu);
		g = gen;
		pthread_mutex_unlock(&mu);
		if (g != it->gen) break;   /* stopped meanwhile */
	}
	e_stop(s);
	if (want < rate_min && it->n > 0) stretch(it, rate_min / want);   /* (below the engine's slowest) */
	if (it->x && it->n > 0) express(it, it->pitch);
	if (debug && it->n > 0)
		say_line("dbg piece %d engine %d: %.2f s of audio, %.0f ms of CPU, %.1f dB", it->id, it->voice, (double)it->n / srate,
			 (cpu_s() - c0) * 1000, loud_db(it));
}
static void *synth_main(void *arg) {
	(void)arg;
	for (;;) {
		pthread_mutex_lock(&mu);
		while (!quitting && (!to_synth || qlen(to_play) >= AHEAD)) pthread_cond_wait(&cv, &mu);
		if (quitting) { pthread_mutex_unlock(&mu); return NULL; }
		Item *it = to_synth;
		to_synth = it->next;
		pthread_mutex_unlock(&mu);
		synth_one(it);
		pthread_mutex_lock(&mu);
		if (it->gen == gen && it->n > 0) push_tail(&to_play, it), it = NULL;
		pthread_cond_broadcast(&cv);
		pthread_mutex_unlock(&mu);
		item_free(it);
	}
}

/* ---- playing ----------------------------------------------------------------------------------------------
 * audio_playWaveSamples returns at once until the mixer's buffer (~0.7 s) is full, then as the audio plays. So the
 * lines can't go out as samples are handed over: the player keeps the audio's own clock instead. tl_end = when the
 * audio handed over so far will have been heard (reset to now when the mixer ran dry); a sentence handed over starts
 * at tl_end, and its start / word / end lines are scheduled for then + their sample / rate (+ TTS_DELAY_MS: the
 * Bluetooth link's own delay), and sent when that time comes. A pause moves them all on by its length. */
typedef struct { double t; char line[48]; } Pend;
#define MAXPEND 1024
static Pend pend[MAXPEND];
static int npend;              /* in time order (under mu) */
static double tl_end, pause_t, delay_s;
#define AUDIO_HOLD_SHIFT(d)
#define AUDIO_STREAM_OPEN 1
#define AUDIO_GOING (!HELD && (to_play || npend))
#define AUDIO_SHARED_PART 2
#include "audio_shared.h"
#define BT_IDLE_S 60
static int out_looked;
#define CHUNK (srate / 10)   /* 100 ms per hand-over: a stop or a pause lands within it */
static void *play_main(void *arg) {
	(void)arg;
	delay_s = atof(getenv("TTS_DELAY_MS") ? getenv("TTS_DELAY_MS") : "150") / 1000;
	pthread_mutex_lock(&mu);
	while (!out_looked && !quitting) pthread_cond_wait(&cv, &mu);   /* (wait for out_main's first check / HFP->A2DP reconnect) */
	for (;;) {
		if (need_reset) {   /* (a stop: the audio still in the mixer goes with its stream) */
			need_reset = 0;
			pthread_mutex_unlock(&mu);
			reset_stream();
			pthread_mutex_lock(&mu);
			continue;
		}
		pend_flush();
		if (quitting) break;
		if (!to_play || HELD) {   /* nothing to hand over: the next line's time, or news */
			if (bt_on && !HELD && !npend && now_s() > tl_end + BT_IDLE_S) {   /* (nothing played for a while) */
				pthread_mutex_unlock(&mu);
				bt_stopped();
				pthread_mutex_lock(&mu);
				continue;
			}
			if (npend && !HELD) wait_until(pend[0].t);
			else if (bt_on && !HELD) wait_until(tl_end + BT_IDLE_S);
			else pthread_cond_wait(&cv, &mu);
			continue;
		}
		Item *it = to_play;
		to_play = it->next;
		pthread_cond_broadcast(&cv);   /* (room ahead: synthesize the next) */
		double now = now_s();
		if (tl_end < now) {   /* (the mixer ran dry: it starts now, after 0.3 s of silence to wake headphones that
				       * power their audio down when idle and would clip the first word) */
			static int16_t wake[7200];
			long nz = srate * 3 / 10;
			if (nz > 7200) nz = 7200;
			tl_end = now + (double)nz / srate;
			pthread_mutex_unlock(&mu);
			a_samples(ahandle, wake, (int)nz, NULL);
			pthread_mutex_lock(&mu);
			if (it->gen != gen || quitting) { item_free(it); continue; }
		}
		double t0 = tl_end + delay_s;
		pend_add(t0, "start %d", it->id);
		for (int w = 0; w < it->nwords; w++)
			pend_add(t0 + (double)it->words[w][2] / srate, "word %d %u %u", it->id, it->words[w][0], it->words[w][1]);
		pend_add(t0 + (double)it->n / srate, "end %d", it->id);
		for (long pos = 0; pos < it->n;) {
			while (HELD && it->gen == gen && !quitting) pthread_cond_wait(&cv, &mu);
			if (it->gen != gen || quitting) break;
			long n = it->n - pos < CHUNK ? it->n - pos : CHUNK;
			tl_end += (double)n / srate, handed = 1;
			float g = gain;
			pthread_mutex_unlock(&mu);
			if (!bt_on) bt_playing();
			if (g < 0.999f)
				for (long k = pos; k < pos + n; k++) it->pcm[k] = (int16_t)lrintf(it->pcm[k] * g);
			double h0 = now_s();
			int rc = a_samples(ahandle, it->pcm + pos, (int)n, NULL);
			if (debug) say_line("dbg samples %ld+%ld rc %d %.0f ms", pos, n, rc, (now_s() - h0) * 1000);
			pthread_mutex_lock(&mu);
			pos += n;
			pend_flush();
		}
		item_free(it);
	}
	pthread_mutex_unlock(&mu);
	return NULL;
}

/* ---- the Studio's voices (2026-11-09; docs/abvstudio-voice-api.md) -----------------------------------------------
 * ABVStudio's POST /v1/audio/speech speaks one piece of text with one of Kokoro's voices: {"input", "voice",
 * "response_format": "mp3"} → MPEG audio, 24 kHz mono (16 kB a second; WAV is three times that and Opus, measured
 * from the Kindle, no smaller than MP3). From this Kindle a sentence takes 0.7–1.5 s on a kept connection, and the TLS
 * handshake alone 0.35 s, so the requests go through the Kindle's own libcurl (dlopen, as the engine and the mixer)
 * with ONE handle that keeps its connection. The server speaks one request at a time: never two of ours at once.
 *
 * A piece's audio depends only on its voice and its text, so it is kept: TTS_CLOUD_DIR/VOICE/HH/HASH.mp3 (FNV-1a 64 of
 * the text, HH its first byte: 256 folders, a long book is ~9,000 pieces), always asked for at the voice's own speed.
 * The speed is ours (Sonic, the pitch kept: the Reader's speeds go to 3.4× and the server's stop at 2; and one saved
 * book then plays at any speed). The answer has no word times: the words' are estimated by their place in the text,
 * which is all the Reader needs them for (turning the page when the voice reaches it).
 *
 * `sayc` (the synthesis thread): the saved file, else a request (6 s + 15 ms a character; a cloned voice, slower to make,
 * 12 s + 60 ms; it is dropped when a `stop` comes), else the on-device voice says the piece. After a failure the Studio isn't asked again for 15 s (30 s when
 * it couldn't even connect: no Wi-Fi), doubling to 2 (5) minutes: a book never stops because the Studio did, and a
 * Kindle without Wi-Fi doesn't look for it at every sentence. `fetch` and `save` (fetch_main, its own thread): pieces
 * saved ahead of the voice, nothing played. A request of theirs gives way to one the voice is waiting for (it is
 * dropped and asked again later, unless it is the very piece wanted).
 * Loudness: the Studio's voices come 2–3 dB under the Kindle's own (measured on the Basic, 2026-11-09, the same six
 * sentences: bm_george -23.3 dB, bf_emma -22.3, Joanna -20.4, Salli -19.8), and the fallback mid-book must not jump.
 * Each Studio voice is brought to Joanna's level by ONE gain per voice, from the running mean of its pieces' levels
 * (level_voice: not piece by piece, which would flatten a quiet line against a loud one).
 * The on-device engine is loaded only when first needed (TTS_CLOUD_URL set): with the Studio answering, or a saved
 * book, it never is (its ~0.3 s of CPU per second of speech becomes an MP3 decode). */
typedef struct { unsigned char *b; size_t n, cap; } Buf;
typedef struct Fetch { struct Fetch *next; char voice[64]; uint64_t hash; char *text; } Fetch;
static char cl_url[400], cl_dir[700];
static int cl_on;                 /* libcurl, a URL, a key and a folder: the Studio's voices can be asked for */
static void *cl_h, *cl_hdrs;      /* the one handle and its headers (net_mu) */
static pthread_mutex_t net_mu = PTHREAD_MUTEX_INITIALIZER;   /* one request at a time (never taken under mu) */
static volatile int live_wait;    /* the synthesis thread wants the network: a background request gives way */
static double cl_down_until;      /* (mu) not asked before then */
static int cl_fails, cl_state = -1;   /* (mu) failures in a row; what `cloud` last said (-1 nothing yet) */
static Fetch *fq[2], *fq_tail[2]; /* (mu) 0 read-ahead (`fetch`), 1 the book for offline (`save`) */
static int fq_n[2], fgen[2], sv_done, sv_bad;
static uint64_t bg_hash;          /* (mu) the piece fetch_main is asking for now (0 none), and its voice */
static char bg_voice[64];
static int (*c_global)(long);
static void *(*c_easy)(void);
static int (*c_setopt)(void *, int, ...);
static int (*c_perform)(void *);
static int (*c_getinfo)(void *, int, ...);
static void *(*c_slist)(void *, const char *);
enum { CO_WRITEDATA = 10001, CO_URL = 10002, CO_POSTFIELDS = 10015, CO_USERAGENT = 10018, CO_HTTPHEADER = 10023,
       CO_XFERINFODATA = 10057, CO_NOPROGRESS = 43, CO_POSTFIELDSIZE = 60, CO_NOSIGNAL = 99, CO_TIMEOUT_MS = 155,
       CO_CONNECTTIMEOUT_MS = 156, CO_TCP_KEEPALIVE = 213, CO_WRITEFUNCTION = 20011, CO_XFERINFOFUNCTION = 20219,
       CI_RESPONSE_CODE = 0x200002 };
enum { CL_OK, CL_NET, CL_ABORTED, CL_REFUSED, CL_AUTH, CL_DISK };

/* a voice id: Kokoro's (bm_george) or a cloned voice's (the Studio's own ids, e.g. mine:3f2a…): letters, digits and
 * _ . : - only, so it is a JSON string as it is; its folder's name has _ for the . and : (voice_dir) */
static int voice_ok(const char *v) {
	if (!*v || strlen(v) > 63) return 0;
	for (; *v; v++)
		if (!((*v >= 'a' && *v <= 'z') || (*v >= 'A' && *v <= 'Z') || (*v >= '0' && *v <= '9') || strchr("_.:-", *v))) return 0;
	return 1;
}
static const char *voice_dir(const char *v, char *o, size_t n) {
	size_t k = 0;
	for (; *v && k + 1 < n; v++) o[k++] = *v == ':' || *v == '.' ? '_' : *v;
	o[k] = 0;
	return o;
}
/* Kokoro's ids are LG_name (a language's letter, f or m): made in a fraction of a second. Anything else is a cloned
 * voice (Qwen3-TTS on the Studio: ~2.4× real time, and its model loads at its first use): it gets more time */
static int voice_slow(const char *v) { return !(v[0] >= 'a' && v[0] <= 'z' && (v[1] == 'f' || v[1] == 'm') && v[2] == '_'); }
static uint64_t text_hash(const char *t) {
	uint64_t h = 1469598103934665603ULL;
	for (; *t; t++) h = (h ^ (unsigned char)*t) * 1099511628211ULL;
	return h ? h : 1;
}
static void cache_path(char *p, size_t n, const char *voice, uint64_t h) {
	char d[64];
	snprintf(p, n, "%s/%s/%02x/%016llx.mp3", cl_dir, voice_dir(voice, d, sizeof(d)), (unsigned)(h >> 56), (unsigned long long)h);
}
static int cache_has(const char *voice, uint64_t h) {
	char p[900];
	cache_path(p, sizeof(p), voice, h);
	return access(p, R_OK) == 0;
}
static int file_read(const char *p, Buf *b) {
	int fd = open(p, O_RDONLY);
	if (fd < 0) return 0;
	struct stat st;
	if (fstat(fd, &st) < 0 || st.st_size <= 0 || st.st_size > (8 << 20) || !(b->b = malloc((size_t)st.st_size))) { close(fd); return 0; }
	ssize_t r;
	while (b->n < (size_t)st.st_size && (r = read(fd, b->b + b->n, (size_t)st.st_size - b->n)) > 0) b->n += (size_t)r;
	close(fd);
	return b->n == (size_t)st.st_size;
}
#define CL_KEEP_FREE_MB 200   /* the storage's last MBs are the user's: nothing is saved into them */
static int cache_save(const char *voice, uint64_t h, const Buf *b) {   /* 1 saved (a .tmp renamed: never half a file) */
	struct statvfs vf;
	if (statvfs(cl_dir, &vf) == 0 && (double)vf.f_bavail * vf.f_frsize < CL_KEEP_FREE_MB * 1048576.0) return 0;
	char p[900], t[920], d[64];
	snprintf(p, sizeof(p), "%s/%s", cl_dir, voice_dir(voice, d, sizeof(d)));
	mkdir(p, 0755);
	snprintf(p, sizeof(p), "%s/%s/%02x", cl_dir, d, (unsigned)(h >> 56));
	mkdir(p, 0755);
	cache_path(p, sizeof(p), voice, h);
	snprintf(t, sizeof(t), "%s.tmp", p);
	int fd = open(t, O_WRONLY | O_CREAT | O_TRUNC, 0644);
	if (fd < 0) return 0;
	size_t w = 0;
	ssize_t r;
	while (w < b->n && (r = write(fd, b->b + w, b->n - w)) > 0) w += (size_t)r;
	if (close(fd) != 0 || w != b->n || rename(t, p) != 0) { unlink(t); return 0; }
	return 1;
}
static int mp3_looks(const Buf *b) {   /* an answer that is MPEG audio by its first bytes (decoded when it is played) */
	return b->n > 400 && (!memcmp(b->b, "ID3", 3) || (b->b[0] == 0xFF && (b->b[1] & 0xE0) == 0xE0));
}
/* MPEG audio → our samples (mono, the stream's rate: anything else isn't ours to play). An ID3v2 tag is stepped over */
static int16_t *mp3_pcm(const unsigned char *d, size_t n, long *ns) {
	size_t pos = 0;
	if (n > 10 && !memcmp(d, "ID3", 3))
		pos = 10 + (((size_t)d[6] & 127) << 21 | ((size_t)d[7] & 127) << 14 | ((size_t)d[8] & 127) << 7 | ((size_t)d[9] & 127));
	mp3dec_t dec;
	mp3dec_init(&dec);
	long cap = srate * 8, have = 0;
	int hz = srate;
	int16_t *o = malloc(sizeof(int16_t) * (size_t)cap), fr[MINIMP3_MAX_SAMPLES_PER_FRAME];
	while (o && pos < n) {
		mp3dec_frame_info_t fi;
		int s = mp3dec_decode_frame(&dec, d + pos, (int)(n - pos), fr, &fi);
		if (!fi.frame_bytes) break;
		pos += (size_t)fi.frame_bytes;
		if (s <= 0) continue;
		if (fi.channels < 1 || fi.channels > 2 || fi.hz < 8000) { free(o); return NULL; }
		hz = fi.hz;
		if (have + s > cap) {
			while (have + s > cap) cap *= 2;
			int16_t *g = realloc(o, sizeof(int16_t) * (size_t)cap);
			if (!g) { free(o); return NULL; }
			o = g;
		}
		if (fi.channels == 2) for (int i = 0; i < s; i++) o[have + i] = (int16_t)((fr[2 * i] + fr[2 * i + 1]) / 2);
		else memcpy(o + have, fr, sizeof(int16_t) * (size_t)s);
		have += s;
	}
	if (o && have < hz / 50) { free(o); return NULL; }   /* (nothing, or not audio) */
	if (o && hz != srate) {   /* another rate than the stream's (Kokoro's is 24 kHz, as ours): resampled, the windowed sinc */
		double step = (double)hz / srate;
		long n = (long)(have / step);
		int16_t *r = malloc(sizeof(int16_t) * (size_t)(n + 1));
		if (!r) { free(o); return NULL; }
		kern_make((step > 1 ? 1 / step : 1.0) * 0.97);
		for (long i = 0; i < n; i++) {
			double t = i * step;
			long k0 = (long)t;
			const float *kr = kern[(int)((t - k0) * PHASES + 0.5)];
			float acc = 0;
			for (int j = 0; j < TAPS; j++) {
				long k = k0 - (TAPS / 2 - 1) + j;
				acc += kr[j] * o[k < 0 ? 0 : k >= have ? have - 1 : k];
			}
			r[i] = (int16_t)(acc > 32767 ? 32767 : acc < -32768 ? -32768 : acc);
		}
		free(o);
		o = r, have = n;
	}
	*ns = have;
	return o;
}
static size_t cl_write(char *p, size_t sz, size_t nm, void *ud) {
	Buf *b = ud;
	size_t n = sz * nm;
	if (b->n + n > (8u << 20)) return 0;   /* (a piece is a few hundred kB) */
	if (b->n + n > b->cap) {
		size_t c = (b->n + n) * 2 + 65536;
		unsigned char *g = realloc(b->b, c);
		if (!g) return 0;
		b->b = g, b->cap = c;
	}
	memcpy(b->b + b->n, p, n);
	b->n += n;
	return n;
}
typedef struct { int q, g; } Abort;   /* q < 0: the voice's own request (g its gen); else queue q's (g its fgen) */
static int cl_progress(void *ud, int64_t dt, int64_t dn, int64_t ut, int64_t un) {   /* nonzero drops the request */
	(void)dt, (void)dn, (void)ut, (void)un;
	Abort *a = ud;
	pthread_mutex_lock(&mu);
	int stop = quitting || (a->q < 0 ? a->g != gen : live_wait || a->g != fgen[a->q]);
	pthread_mutex_unlock(&mu);
	return stop;
}
static void cloud_said(int rc, const char *why) {   /* what a request came to: the back-off, and `cloud` on a change */
	pthread_mutex_lock(&mu);
	if (rc == CL_OK) {
		cl_fails = 0, cl_down_until = 0;
		if (cl_state != 1) cl_state = 1, say_line("cloud 1");
	} else if (rc == CL_NET || rc == CL_AUTH) {
		int conn = !strncmp(why, "no connection", 13);
		double d = (conn ? 30 : 15) * (double)(1 << (cl_fails < 4 ? cl_fails : 4)), top = conn ? 300 : 120;
		cl_fails++;
		cl_down_until = now_s() + (rc == CL_AUTH ? 3600 : d > top ? top : d);
		if (cl_state != 0) cl_state = 0, say_line("cloud 0 %s", why);
	}
	pthread_cond_broadcast(&cv);
	pthread_mutex_unlock(&mu);
}
/* one request (the caller holds net_mu): TEXT in VOICE → the MP3 in OUT. CL_OK, or why not */
static int cloud_get(const char *voice, const char *text, Buf *out, long conn_ms, long total_ms, Abort *ab) {
	size_t tl = strlen(text), k = 0;
	char *body = malloc(tl * 6 + 120);
	if (!body) return CL_REFUSED;
	k += (size_t)sprintf(body, "{\"voice\":\"%s\",\"response_format\":\"mp3\",\"input\":\"", voice);
	for (const unsigned char *c = (const unsigned char *)text; *c; c++) {
		if (*c == '"' || *c == '\\') body[k++] = '\\', body[k++] = (char)*c;
		else if (*c < 0x20) k += (size_t)sprintf(body + k, "\\u%04x", *c);
		else body[k++] = (char)*c;
	}
	body[k++] = '"', body[k++] = '}', body[k] = 0;
	if (!cl_h && !(cl_h = c_easy())) { free(body); return CL_NET; }
	c_setopt(cl_h, CO_URL, cl_url);
	c_setopt(cl_h, CO_HTTPHEADER, cl_hdrs);
	c_setopt(cl_h, CO_USERAGENT, "kindle-reader/1");
	c_setopt(cl_h, CO_POSTFIELDS, body);
	c_setopt(cl_h, CO_POSTFIELDSIZE, (long)k);
	c_setopt(cl_h, CO_WRITEFUNCTION, cl_write);
	c_setopt(cl_h, CO_WRITEDATA, out);
	c_setopt(cl_h, CO_XFERINFOFUNCTION, cl_progress);
	c_setopt(cl_h, CO_XFERINFODATA, ab);
	c_setopt(cl_h, CO_NOPROGRESS, 0L);
	c_setopt(cl_h, CO_NOSIGNAL, 1L);
	c_setopt(cl_h, CO_TCP_KEEPALIVE, 1L);
	c_setopt(cl_h, CO_CONNECTTIMEOUT_MS, conn_ms);
	c_setopt(cl_h, CO_TIMEOUT_MS, total_ms);
	double t0 = now_s();
	int rc = c_perform(cl_h);
	long code = 0;
	if (!rc) c_getinfo(cl_h, CI_RESPONSE_CODE, &code);
	free(body);
	if (debug) say_line("dbg cloud %s %d chars: curl %d http %ld %u bytes %.0f ms", voice, (int)tl, rc, code, (unsigned)out->n,
			    (now_s() - t0) * 1000);
	char why[64];
	int r;
	if (rc == 42) return CL_ABORTED;   /* (ours: CURLE_ABORTED_BY_CALLBACK; says nothing about the Studio) */
	if (rc == 6 || rc == 7) r = CL_NET, snprintf(why, sizeof(why), "no connection (%d)", rc);   /* no name, no route */
	else if (rc == 28) r = CL_NET, snprintf(why, sizeof(why), "no answer in time");
	else if (rc) r = CL_NET, snprintf(why, sizeof(why), "the connection failed (%d)", rc);
	else if (code == 200) r = CL_OK, why[0] = 0;
	else if (code == 401 || code == 403) r = CL_AUTH, snprintf(why, sizeof(why), "the key was refused (%ld)", code);
	else if (code == 400 || code == 404 || code == 413 || code == 422) r = CL_REFUSED, why[0] = 0;   /* (this piece only: a
										    * bad text, or a voice that is no more) */
	else r = CL_NET, snprintf(why, sizeof(why), "the Studio answered %ld", code);
	if (r != CL_REFUSED) cloud_said(r, why);
	return r;
}
static int cloud_up(void) {   /* asked now, or is it left alone for a while */
	pthread_mutex_lock(&mu);
	int up = cl_on && now_s() >= cl_down_until;
	pthread_mutex_unlock(&mu);
	return up;
}
/* `sayc`: the piece's saved audio, else the Studio's answer (saved); 1 = it->pcm is the piece, 0 = the engine's turn */
static int cloud_item(Item *it) {
	if (!cl_on || !voice_ok(it->cvoice)) return 0;
	uint64_t h = text_hash(it->text);
	char p[900];
	cache_path(p, sizeof(p), it->cvoice, h);
	Buf b = {0};
	int saved = file_read(p, &b);
	if (!saved) {
		free(b.b), b = (Buf){0};
		pthread_mutex_lock(&mu);   /* (the read-ahead is on this very piece: its answer is ours) */
		while (bg_hash == h && !strcmp(bg_voice, it->cvoice) && it->gen == gen && !quitting) pthread_cond_wait(&cv, &mu);
		int go = it->gen == gen && !quitting;
		pthread_mutex_unlock(&mu);
		if (!go) return 1;   /* (stopped: nothing to say) */
		saved = file_read(p, &b);
	}
	if (!saved) {
		free(b.b), b = (Buf){0};
		if (!cloud_up()) return 0;
		Abort ab = {-1, it->gen};
		live_wait = 1;
		pthread_mutex_lock(&net_mu);
		live_wait = 0;
		int slow = voice_slow(it->cvoice);   /* (a cloned voice: ~28 ms of the Studio's time a character, and a model to load) */
		int rc = cloud_get(it->cvoice, it->text, &b, 4000, (slow ? 12000 : 6000) + (slow ? 60 : 15) * (long)strlen(it->text), &ab);
		pthread_mutex_unlock(&net_mu);
		pthread_mutex_lock(&mu);
		pthread_cond_broadcast(&cv);   /* (the network is free again) */
		pthread_mutex_unlock(&mu);
		if (rc == CL_ABORTED) { free(b.b); return 1; }
		if (rc != CL_OK) { free(b.b); return 0; }
	}
	long n = 0;
	int16_t *pcm = mp3_pcm(b.b, b.n, &n);
	if (!pcm) {   /* (not audio: a saved file gone bad is removed, and the engine says the piece) */
		if (saved) unlink(p);
		free(b.b);
		return 0;
	}
	if (!saved) cache_save(it->cvoice, h, &b);
	free(b.b);
	level_voice(it->cvoice, pcm, n);
	double sp = rate_want * (it->crate > 0.3f && it->crate < 3 ? it->crate : 1);
	if (fabs(sp - 1) > 0.01) {   /* the speed: Sonic, the pitch kept */
		sonicStream s = sonicCreateStream(srate, 1);
		int16_t *o = NULL;
		int av = 0;
		if (s) {
			sonicSetSpeed(s, (float)sp);
			sonicWriteShortToStream(s, pcm, (int)n);
			sonicFlushStream(s);
			av = sonicSamplesAvailable(s);
			if (av > 0 && (o = malloc(sizeof(int16_t) * (size_t)av))) av = sonicReadShortFromStream(s, o, av);
			sonicDestroyStream(s);
		}
		if (o && av > 0) free(pcm), pcm = o, n = av;
		else free(o);
	}
	it->pcm = pcm, it->n = n, it->nwords = 0;
	express(it, 1.0);   /* (the silence at its ends trimmed, its pause after) */
	/* the words' times, by their place in the text (the speech: all but the pause) */
	long speech = it->n - (long)it->pause_ms * srate / 1000;
	size_t tl = strlen(it->text);
	if (speech > 0 && tl > 0) {
		int wcap = 16;
		it->words = malloc(sizeof(*it->words) * (size_t)wcap);
		for (size_t i = 0; it->words && i < tl;) {
			while (i < tl && it->text[i] == ' ') i++;
			size_t s0 = i;
			while (i < tl && it->text[i] != ' ') i++;
			if (i == s0) break;
			if (it->nwords == wcap) {
				uint32_t (*g)[3] = realloc(it->words, sizeof(*it->words) * (size_t)(wcap *= 2));
				if (!g) break;
				it->words = g;
			}
			it->words[it->nwords][0] = (uint32_t)s0, it->words[it->nwords][1] = (uint32_t)i;
			it->words[it->nwords][2] = (uint32_t)((double)speech * s0 / tl);
			it->nwords++;
		}
	}
	return 1;
}
/* a Studio voice's pieces at the Kindle's own voices' level (the synthesis thread's only) */
#define LEVEL_DB (-20.4)
static void level_voice(const char *voice, int16_t *pcm, long n) {
	static struct { char voice[64]; double mean; int n; } lv[8];
	static int nlv;
	double l = level_db(pcm, n);
	if (l < -60) return;   /* (silence: nothing to go by) */
	int k = 0;
	while (k < nlv && strcmp(lv[k].voice, voice)) k++;
	if (k == nlv) {
		if (nlv == 8) k = 0, lv[0].n = 0;   /* (a ninth voice in one session: the first one's place) */
		else nlv++;
		snprintf(lv[k].voice, sizeof(lv[k].voice), "%s", voice);
		lv[k].n = 0;
	}
	lv[k].mean = lv[k].n ? lv[k].mean + (l - lv[k].mean) * (lv[k].n < 5 ? 1.0 / (lv[k].n + 1) : 0.2) : l;
	lv[k].n++;
	double db = LEVEL_DB - lv[k].mean;
	double g = pow(10, (db < -6 ? -6 : db > 8 ? 8 : db) / 20);
	int peak = 1;
	for (long i = 0; i < n; i++) if (abs(pcm[i]) > peak) peak = abs(pcm[i]);
	if (peak * g > 32000) g = 32000.0 / peak;   /* (never clipped) */
	if (fabs(g - 1) < 0.02) return;
	for (long i = 0; i < n; i++) pcm[i] = (int16_t)lrint(pcm[i] * g);
}
static void fq_drop(int q) {   /* (mu) */
	while (fq[q]) {
		Fetch *n = fq[q]->next;
		free(fq[q]->text), free(fq[q]);
		fq[q] = n;
	}
	fq_tail[q] = NULL, fq_n[q] = 0, fgen[q]++;
	if (q == 1) sv_done = sv_bad = 0;
}
static void *fetch_main(void *arg) {
	(void)arg;
	double said_at = 0;
	pthread_mutex_lock(&mu);
	while (!quitting) {
		if (!fq[0] && !fq[1]) { pthread_cond_wait(&cv, &mu); continue; }
		if (live_wait) { wait_until(now_s() + 0.2); continue; }
		int q = fq[0] ? 0 : 1, fg = fgen[q], rc = CL_OK;
		Fetch *f = fq[q];   /* taken out of its queue while it is worked on (a `fetchstop` frees what is queued) */
		fq[q] = f->next, fq_n[q]--;
		if (!fq[q]) fq_tail[q] = NULL;
		int down = now_s() < cl_down_until;
		bg_hash = f->hash;
		snprintf(bg_voice, sizeof(bg_voice), "%s", f->voice);
		pthread_mutex_unlock(&mu);
		if (!cache_has(f->voice, f->hash)) {
			if (down) rc = CL_NET;   /* (the Studio is left alone for now) */
			else {
				Buf b = {0};
				Abort ab = {q, fg};
				pthread_mutex_lock(&net_mu);
				rc = live_wait ? CL_ABORTED : cloud_get(f->voice, f->text, &b, 8000, voice_slow(f->voice) ? 120000 : 45000, &ab);
				pthread_mutex_unlock(&net_mu);
				if (rc == CL_OK) rc = !mp3_looks(&b) ? CL_REFUSED : cache_save(f->voice, f->hash, &b) ? CL_OK : CL_DISK;
				free(b.b);
				if (q && (rc == CL_NET || rc == CL_AUTH))
					say_line("savewait %s", rc == CL_AUTH ? "the key was refused" : "no answer from the Studio");
			}
		}
		pthread_mutex_lock(&mu);
		bg_hash = 0;
		pthread_cond_broadcast(&cv);
		if (fg != fgen[q] || rc == CL_DISK) {   /* dropped meanwhile; or nowhere to put it: its queue goes */
			free(f->text), free(f);
			if (fg == fgen[q]) {
				say_line(q ? "savefail the storage is full" : "dbg read-ahead: the storage is full");
				fq_drop(q);
			}
			continue;
		}
		if (rc == CL_NET || rc == CL_AUTH || rc == CL_ABORTED) {   /* first in its queue again: later */
			f->next = fq[q], fq[q] = f, fq_n[q]++;
			if (!fq_tail[q]) fq_tail[q] = f;
			if (rc != CL_ABORTED && now_s() < cl_down_until) wait_until(cl_down_until);   /* (≤ 1 s a time: a stop is seen) */
			continue;
		}
		free(f->text), free(f);
		if (q) {
			if (rc == CL_OK) sv_done++;
			else sv_bad++;
			if (!fq_n[1] || now_s() - said_at > 0.25) said_at = now_s(), say_line("saved %d %d %d", sv_done, sv_bad, fq_n[1]);
		}
	}
	pthread_mutex_unlock(&mu);
	return NULL;
}
static void fetch_add(int q, const char *args) {   /* `fetch|save CVOICE TEXT` */
	const char *sp = strchr(args, ' ');
	if (!cl_on || !sp || sp == args || sp - args > 63 || !sp[1]) return;
	Fetch *f = calloc(1, sizeof(Fetch));
	if (!f) return;
	memcpy(f->voice, args, (size_t)(sp - args));
	if (!voice_ok(f->voice) || !(f->text = strdup(sp + 1))) { free(f); return; }
	f->hash = text_hash(f->text);
	pthread_mutex_lock(&mu);
	if (fq_tail[q]) fq_tail[q]->next = f;
	else fq[q] = f;
	fq_tail[q] = f, fq_n[q]++;
	pthread_cond_broadcast(&cv);
	pthread_mutex_unlock(&mu);
}
static void cloud_load(void) {   /* TTS_CLOUD_URL, TTS_CLOUD_KEY, TTS_CLOUD_DIR and the Kindle's libcurl: cl_on */
	const char *u = getenv("TTS_CLOUD_URL"), *k = getenv("TTS_CLOUD_KEY"), *d = getenv("TTS_CLOUD_DIR");
	if (!u || !*u || !k || !*k || !d || !*d) return;
	void *h = dlopen("libcurl.so.4", RTLD_LAZY);
	if (!h) { if (debug) say_line("dbg no libcurl: %s", dlerror()); return; }
	*(void **)&c_global = dlsym(h, "curl_global_init"), *(void **)&c_easy = dlsym(h, "curl_easy_init");
	*(void **)&c_setopt = dlsym(h, "curl_easy_setopt"), *(void **)&c_perform = dlsym(h, "curl_easy_perform");
	*(void **)&c_getinfo = dlsym(h, "curl_easy_getinfo"), *(void **)&c_slist = dlsym(h, "curl_slist_append");
	if (!c_global || !c_easy || !c_setopt || !c_perform || !c_getinfo || !c_slist) return;
	char a[300];
	snprintf(a, sizeof(a), "Authorization: Bearer %s", k);
	unsetenv("TTS_CLOUD_KEY");   /* (not handed on to dbus-send, receive-broadcast and the volume's shell) */
	c_global(3);
	cl_hdrs = c_slist(c_slist(NULL, a), "Content-Type: application/json");
	snprintf(cl_url, sizeof(cl_url), "%s", u);
	snprintf(cl_dir, sizeof(cl_dir), "%s", d);
	mkdir(cl_dir, 0755);
	cl_on = cl_hdrs != NULL;
}

#define AUDIO_SHARED_PART 3
#include "audio_shared.h"



static int open_stream(void) {
	int cfga[4] = {1, 16, srate, 0};   /* channels, bits, rate, name */
	ahandle = 0;
	if (a_init(&ahandle, cfga) != 0 || !ahandle) { say_line("err -1 audio_initializeStream failed"); return 1; }
	volume_nudge();
	return 0;
}
static void reset_stream(void) {   /* (the play thread's, never while another call is in the mixer) */
	double t0 = now_s();
	a_flush(ahandle);
	a_destroy(&ahandle, NULL, NULL, NULL);
	open_stream();
	if (debug) say_line("dbg stream reset %.0f ms", (now_s() - t0) * 1000);
}
/* ---- (set-up) ----------------------------------------------------------------------------------------------- */
#define SYM(h, v, name) \
	if (!(*(void **)&v = dlsym(h, name))) { say_line("err -1 missing %s", name); return 1; }
static int engine_state;   /* 0 not loaded yet, 1 loaded, -1 it didn't load */
static int engine_load(void) {
	const char *vox = getenv("TTS_VOX") ? getenv("TTS_VOX") : "/usr/lib/tts";
	const char *cfg = getenv("TTS_VOICE") ? getenv("TTS_VOICE") : "/usr/lib/tts/english/en_us_joanna24_a11y.json";
	const char *mpa = getenv("TTS_ADDON") ? getenv("TTS_ADDON") : "/mnt/us/voice/english/en_us_joanna24_a11y.mpa";
	/* the engine finds the language library and its data by these (lab/tts/README-EXPERIMENT.md) */
	setenv("IVONA_LANG_LIB_DIR", "/usr/lib/tts/english", 0);
	setenv("IVONA_LANG_DAT_DIR", "/mnt/us/voice/english", 0);
	void *h = dlopen("/usr/lib/tts/libtts_engine.so", RTLD_LAZY);   /* (RTLD_LAZY: as test-play.c found) */
	if (!h) { say_line("err -1 dlopen engine: %s", dlerror()); return 1; }
	SYM(h, e_init, "tts_init") SYM(h, e_create, "tts_create") SYM(h, e_setvox, "tts_set_sdk_vox_dir_path")
	SYM(h, e_loadvoice, "tts_load_voice_by_config_path") SYM(h, e_addon, "tts_load_addon_file")
	SYM(h, e_srate, "tts_voice_sample_rate") SYM(h, e_param, "tts_voice_param") SYM(h, e_start, "tts_streamer_start")
	SYM(h, e_synth, "tts_streamer_synth") SYM(h, e_stop, "tts_streamer_stop") SYM(h, e_wavedel, "tts_wave_delete")
	e_init();
	for (int k = 0; k < 2; k++) {   /* the narrator's voice; a second one in its own instance, if asked for */
		const char *c = k ? getenv("TTS_VOICE2") : cfg, *m = k ? getenv("TTS_ADDON2") : mpa;
		if (!c || !m) break;
		void *inst = e_create();
		if (!inst) { say_line("err -1 tts_create"); return 1; }
		e_setvox(inst, vox);
		void *vo = e_loadvoice(inst, c);
		if (!vo) { say_line("err -1 the voice did not load (%s)", c); if (k) break; return 1; }
		if (!e_addon(inst, m)) { say_line("err -1 the voice's model did not load (%s)", m); if (k) break; return 1; }
		V[k] = (Voice){inst, vo, 1.0f, 1.0f};
		nvoice = k + 1;
	}
	void *voice = V[0].voice;
	int sr = e_srate(voice) > 0 ? e_srate(voice) : 24000;
	if (engine_state == 0 && ahandle && sr != srate) { say_line("err -1 the voice is %d Hz, the stream %d", sr, srate); return 1; }
	srate = sr;
	e_param(voice, "get:rate_factor:min", &rate_min);
	e_param(voice, "get:rate_factor:max", &rate_max);
	return 0;
}
static int engine_need(void) {   /* (the synthesis thread, or main before the threads) 1 = there is an engine */
	if (engine_state == 0) {
		double t0 = now_s();
		engine_state = engine_load() ? -1 : 1;
		if (debug) say_line("dbg engine %s in %.0f ms", engine_state > 0 ? "loaded" : "did not load", (now_s() - t0) * 1000);
	}
	return engine_state > 0;
}
static int audio_load(void) {
	void *a = dlopen("/usr/lib/libaudioClient.so.1", RTLD_LAZY);
	if (!a) { say_line("err -1 dlopen audio: %s", dlerror()); return 1; }
	SYM(a, a_init, "audio_initializeStream") SYM(a, a_samples, "audio_playWaveSamples") SYM(a, a_pause, "audio_pauseStream")
	SYM(a, a_resume, "audio_resumeStream") SYM(a, a_flush, "audio_flushStream") SYM(a, a_drain, "audio_drainStream")
	SYM(a, a_destroy, "audio_destroyStream")
	return 0;
}

/* ---- the clicks (2026-11-13: audio_shared.h's part 4, as rossini-play's) ------------------------------------------- */
#define AUDIO_SHARED_PART 4
#include "audio_shared.h"

int main(void) {
	prctl(PR_SET_PDEATHSIG, SIGTERM);   /* (dies with the Reader) */
	signal(SIGPIPE, SIG_IGN);
	term_init();   /* (SIGTERM, SIGINT: the command loop ends, the streams closed: audio_shared.h) */
	debug =getenv("TTS_DEBUG") != NULL;
	cloud_load();
	/* the engine now, as always; with the Studio's voices only when a piece first needs it (engine_need: the stream is
	 * the voices' 24 kHz either way) */
	if (audio_load() || (!cl_on && !engine_need()) || open_stream()) return 1;
	pthread_t ts, tp;
	pthread_create(&ts, NULL, synth_main, NULL);
	pthread_create(&tp, NULL, play_main, NULL);
	pthread_t tb, to;
	pthread_create(&tb, NULL, buttons_main, NULL);
	pthread_create(&to, NULL, out_main, NULL);   /* (its first word, "out 0|1", within a few ms: before any audio) */
	click_start();
	if (cl_on) {
		pthread_t tf;
		pthread_create(&tf, NULL, fetch_main, NULL);
	}
	say_line("ready %.2f %.2f %d %d", rate_min, rate_max, nvoice, cl_on);
	char line[8192];
	size_t have = 0;
	for (;;) {
		ssize_t r = cmd_read(line + have, sizeof(line) - 1 - have);
		if (r <= 0) break;   /* (EOF: the Reader is gone) */
		have += (size_t)r;
		line[have] = 0;
		char *nl;
		while ((nl = memchr(line, '\n', have))) {
			*nl = 0;
			char *c = line;
			if (!strncmp(c, "fetch ", 6)) fetch_add(0, c + 6);
			else if (!strncmp(c, "save ", 5)) fetch_add(1, c + 5);
			else if (!strcmp(c, "fetchstop") || !strcmp(c, "savestop")) {
				pthread_mutex_lock(&mu);
				fq_drop(c[0] == 's');
				if (c[0] == 's') say_line("saved 0 0 0");   /* (its answer: `saved` lines before this one were the old queue's) */
				pthread_cond_broadcast(&cv);
				pthread_mutex_unlock(&mu);
			} else if (!strncmp(c, "say ", 4) || !strncmp(c, "sayx ", 5) || !strncmp(c, "sayc ", 5)) {
				Item *it = calloc(1, sizeof(Item));
				char *t;
				if (c[3] == 'c') {   /* sayc ID VOICE RATE VOL PITCH PAUSE CVOICE CRATE TEXT */
					int off = 0;
					it->x = it->cloud = 1, it->rate_mul = it->vol = it->pitch = it->crate = 1;
					sscanf(c + 5, "%d %d %f %f %f %d %63s %f %n", &it->id, &it->voice, &it->rate_mul, &it->vol, &it->pitch,
					       &it->pause_ms, it->cvoice, &it->crate, &off);
					t = off ? c + 5 + off - 1 : NULL;
				} else if (c[3] == 'x') {   /* sayx ID VOICE RATE VOL PITCH PAUSE TEXT */
					int off = 0;
					it->x = 1, it->rate_mul = it->vol = it->pitch = 1;
					sscanf(c + 5, "%d %d %f %f %f %d %n", &it->id, &it->voice, &it->rate_mul, &it->vol, &it->pitch, &it->pause_ms,
					       &off);
					t = off ? c + 5 + off - 1 : NULL;
				} else {
					it->id = atoi(c + 4);
					t = strchr(c + 4, ' ');
				}
				it->text = strdup(t ? t + 1 : "");
				pthread_mutex_lock(&mu);
				it->gen = gen;
				push_tail(&to_synth, it);
				pthread_cond_broadcast(&cv);
				pthread_mutex_unlock(&mu);
			} else if (!strcmp(c, "stop")) {
				pthread_mutex_lock(&mu);
				int was_paused = HELD;
				gen++, paused = 0, npend = 0, tl_end = 0;   /* (noout stays: still no headphones) */
				if (handed) need_reset = 1, handed = 0;   /* (the play thread closes the stream: it may be in the mixer now) */
				drop_all(&to_synth), drop_all(&to_play);
				pthread_cond_broadcast(&cv);
				pthread_mutex_unlock(&mu);
				if (was_paused) a_resume(ahandle);   /* (so the play thread's call in the mixer returns) */
				say_line("stopped");
			} else if (!strcmp(c, "pause")) {
				pthread_mutex_lock(&mu);
				int r = hold_change(&paused, 1);
				pthread_mutex_unlock(&mu);
				if (r > 0) a_pause(ahandle);
				bt_stopped();
			} else if (!strcmp(c, "resume")) {   /* (not while there are no headphones: noout holds it) */
				pthread_mutex_lock(&mu);
				int go = paused && !noout;
				pthread_mutex_unlock(&mu);
				if (go) a_resume(ahandle);   /* (the stream first, then the play thread) */
				pthread_mutex_lock(&mu);
				hold_change(&paused, 0);
				pthread_cond_broadcast(&cv);
				pthread_mutex_unlock(&mu);
			} else if (!strncmp(c, "click ", 6)) {   /* (a tap on the player's ⏯ or skips: audio_shared.h part 4) */
				click_ask(c + 6);
			} else if (!strncmp(c, "gain ", 5)) {
				float g = (float)atof(c + 5);
				pthread_mutex_lock(&mu);
				gain = g < 0 ? 0 : g > 1 ? 1 : g;
				pthread_mutex_unlock(&mu);
			} else if (!strncmp(c, "rate ", 5)) {
				pthread_mutex_lock(&mu);
				rate_want = (float)atof(c + 5);
				pthread_mutex_unlock(&mu);
			} else if (!strcmp(c, "quit")) {
				have = 0;
				goto out;
			}
			size_t used = (size_t)(nl + 1 - line);
			memmove(line, nl + 1, have - used);
			have -= used;
		}
		if (have >= sizeof(line) - 1) have = 0;   /* (a line too long: dropped) */
	}
out:
	pthread_mutex_lock(&mu);
	quitting = 1, gen++;
	pthread_cond_broadcast(&cv);
	pthread_mutex_unlock(&mu);
	streams_end();   /* (audiomgrd keeps the stream of a program that just exits: audio_shared.h) */
	bt_stopped();
	_exit(0);
}
