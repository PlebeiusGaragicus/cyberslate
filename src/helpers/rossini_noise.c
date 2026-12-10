/*
 * rossini_noise.c — `rossini-noise`: Pink Noise's sound (2026-11-14). A mix of noise_synth.c's sounds made as it plays,
 * then libaudioClient (audiomgrd → Bluetooth headphones), as rossini-play plays a book: a glibc program for the same
 * reason. Pink Noise (app_pinknoise.c) starts it with pipes; it dies with the app (PR_SET_PDEATHSIG, EOF on stdin).
 * Lines in, on stdin:
 *   mix ID:LEVEL …   the whole mix (levels 0–100; a sound not named fades out, a new one fades in)
 *   gain F           the volume, 0–1 (smoothed: the sleep timer's fade is steps of it)
 *   play | pause     (a pause holds the stream at once, as rossini-play's)
 *   click KIND       a tap's sound (audio_shared.h part 4)
 *   quit
 * Lines out: ready | out 0 | out 1 NAME (the headphones) | button N (theirs) | err -1 MESSAGE.
 * The headphones, their buttons and Bluetooth's idle disconnect: audio_shared.h, as rossini-play and rossini-tts.
 * NOISE_RATE (env): the stream's rate if not 44100 (the sounds are made at 44100 and only the clock changes: a test).
 *
 * Build (tools/build-rossini.sh): zig cc -target arm-linux-gnueabihf.2.20 -mcpu=cortex_a7 -O2 -s -I rossini/src
 *   rossini_noise.c noise_synth.c -ldl -lpthread -lm. No stdout/stderr data symbols (write() only, as rossini-play).
 */
#define _GNU_SOURCE
#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <pthread.h>
#include <signal.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/prctl.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include "noise_synth.h"

static int (*a_init)(int *, int *);
static int (*a_samples)(int, const void *, int, void *);
static int (*a_pause)(int);
static int (*a_resume)(int);
static int (*a_flush)(int);
static int (*a_drain)(int);
static int (*a_destroy)(int *, void *, void *, void *);
static int ahandle, aopen;

static int debug;
#define AUDIO_SHARED_PART 1
#include "audio_shared.h"

/* ---- the state (under mu) ------------------------------------------------------------------------------------ */
static pthread_mutex_t mu = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t cv = PTHREAD_COND_INITIALIZER;
static int running;          /* `play` said (and no `pause` since) */
static int paused = 1, noout, quitting;
#define HELD (paused || noout)
static float gain = 1.0f;    /* (also the clicks' level) */
static int want_lv[NS_N], mix_gen;   /* the mix asked for; changed when mix_gen moves */
static double tl_end, pause_t;   /* the audio handed over is heard by tl_end */
typedef struct { double t; char line[48]; } Pend;
#define MAXPEND 8
static Pend pend[MAXPEND];
static int npend;
#define AUDIO_HOLD_SHIFT(d) (void)(d)
#define AUDIO_STREAM_OPEN aopen
#define AUDIO_GOING (running && !HELD)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"   /* (part 2's lines timed to the audio: nothing here says any) */
#define AUDIO_SHARED_PART 2
#include "audio_shared.h"
#pragma GCC diagnostic pop
#define AUDIO_SHARED_PART 3
#include "audio_shared.h"

/* ---- playing (the play thread) -------------------------------------------------------------------------------- */
#define CHUNK 2205        /* 50 ms a hand-over */
#define AHEAD_S 0.8       /* never more than this handed over and not yet heard */
#define BT_IDLE_S 60
static int rate = NS_RATE;
static int open_stream(void) {
	int cfg[4] = {2, 16, rate, 0};
	ahandle = 0;
	if (a_init(&ahandle, cfg) != 0 || !ahandle) { say_line("err -1 audio_initializeStream failed"); aopen = 0; return -1; }
	aopen = 1;
	volume_nudge();
	return 0;
}
static void *play_main(void *arg) {
	(void)arg;
	static NsMix mix;
	static float buf[2 * CHUNK];
	static int16_t out[2 * CHUNK];
	ns_init(&mix, (uint32_t)time(NULL) ^ (uint32_t)getpid() << 16);
	int my_gen = -1;
	double idle_since = 0;
	pthread_mutex_lock(&mu);
	while (!out_looked && !quitting) pthread_cond_wait(&cv, &mu);   /* (wait for out_main's first check / HFP->A2DP reconnect) */
	for (;;) {
		if (quitting) break;
		if (HELD || !running) {   /* nothing to make: wait (Bluetooth told we stopped after a while) */
			if (!idle_since) idle_since = now_s();
			if (bt_on && now_s() - idle_since > BT_IDLE_S) {
				pthread_mutex_unlock(&mu);
				bt_stopped();
				pthread_mutex_lock(&mu);
				continue;
			}
			if (bt_on) wait_until(idle_since + BT_IDLE_S + 0.1);
			else pthread_cond_wait(&cv, &mu);
			continue;
		}
		idle_since = 0;
		if (my_gen != mix_gen) {
			for (int k = 0; k < NS_N; k++) ns_set(&mix, k, want_lv[k]);
			my_gen = mix_gen;
		}
		ns_gain(&mix, gain);
		double now = now_s(), ahead = tl_end - now;
		pthread_mutex_unlock(&mu);
		if (ahead > AHEAD_S) {   /* (the mixer has enough: as it takes them, the next) */
			usleep((useconds_t)((ahead - AHEAD_S) * 1e6) + 1000);
			pthread_mutex_lock(&mu);
			continue;
		}
		if (!aopen && open_stream()) { usleep(500000); pthread_mutex_lock(&mu); continue; }
		ns_render(&mix, buf, CHUNK);
		for (int i = 0; i < 2 * CHUNK; i++) out[i] = (int16_t)(buf[i] * 32766.0f + (buf[i] >= 0 ? 0.5f : -0.5f));   /* (no lrintf: a call on ARMv7) */
		if (!bt_on) bt_playing();
		pthread_mutex_lock(&mu);
		if (HELD || quitting) continue;   /* (a pause while it was made: dropped, the next play makes anew) */
		now = now_s();
		if (tl_end < now) tl_end = now;
		tl_end += (double)CHUNK / rate;
		pthread_mutex_unlock(&mu);
		double h0 = now_s();
		int rc = a_samples(ahandle, out, 2 * CHUNK, NULL);   /* (its count: 16-bit samples, both channels) */
		if (debug) say_line("dbg rc %d %.0f ms, ahead %.2f s, %d sounds", rc, (now_s() - h0) * 1000, tl_end - now_s(), ns_sounding(&mix));
		pthread_mutex_lock(&mu);
	}
	pthread_mutex_unlock(&mu);
	ns_free(&mix);
	return NULL;
}

#define AUDIO_SHARED_PART 4
#include "audio_shared.h"

/* ---- set-up and the commands ---------------------------------------------------------------------------------- */
#define SYM(h, v, name) \
	if (!(*(void **)&v = dlsym(h, name))) { say_line("err -1 missing %s", name); return 1; }
static int load(void) {
	void *a = dlopen("/usr/lib/libaudioClient.so.1", RTLD_LAZY);
	if (!a) { say_line("err -1 dlopen audio: %s", dlerror()); return 1; }
	SYM(a, a_init, "audio_initializeStream") SYM(a, a_samples, "audio_playWaveSamples") SYM(a, a_pause, "audio_pauseStream")
	SYM(a, a_resume, "audio_resumeStream") SYM(a, a_flush, "audio_flushStream") SYM(a, a_drain, "audio_drainStream")
	SYM(a, a_destroy, "audio_destroyStream")
	return 0;
}
static void set_mix(char *c) {   /* (under mu) "ID:LEVEL ID:LEVEL …" */
	int lv[NS_N] = {0};
	for (char *t = strtok(c, " ,"); t; t = strtok(NULL, " ,")) {
		char *k = strchr(t, ':');
		if (!k) continue;
		*k = 0;
		int i = ns_find(t);
		if (i >= 0) lv[i] = atoi(k + 1);
	}
	memcpy(want_lv, lv, sizeof(lv));
	mix_gen++;
}
int main(void) {
	prctl(PR_SET_PDEATHSIG, SIGTERM);
	signal(SIGPIPE, SIG_IGN);
	term_init();   /* (SIGTERM, SIGINT: the command loop ends, the streams closed: audio_shared.h) */
	debug = getenv("NOISE_DEBUG") != NULL;
	if (getenv("NOISE_RATE") && atoi(getenv("NOISE_RATE")) >= 8000) rate = atoi(getenv("NOISE_RATE"));
	if (load()) return 1;
	pthread_t tp, tb, to;
	pthread_create(&tp, NULL, play_main, NULL);
	pthread_create(&tb, NULL, buttons_main, NULL);
	pthread_create(&to, NULL, out_main, NULL);
	click_start();
	say_line("ready");
	static char line[4096];
	size_t have = 0;
	for (;;) {
		ssize_t r = cmd_read(line + have, sizeof(line) - 1 - have);
		if (r <= 0) break;
		have += (size_t)r;
		line[have] = 0;
		char *nl;
		while ((nl = memchr(line, '\n', have))) {
			*nl = 0;
			char *c = line;
			pthread_mutex_lock(&mu);
			if (!strncmp(c, "mix", 3) && (c[3] == ' ' || !c[3])) {
				set_mix(c + 3);
				pthread_cond_broadcast(&cv);
			} else if (!strncmp(c, "gain ", 5)) {
				float f = (float)atof(c + 5);
				gain = f < 0 ? 0 : f > 1 ? 1 : f;
			} else if (!strcmp(c, "play")) {
				int go = paused && !noout && aopen;
				running = 1;
				pthread_mutex_unlock(&mu);
				if (go) a_resume(ahandle);
				pthread_mutex_lock(&mu);
				hold_change(&paused, 0);
				pthread_cond_broadcast(&cv);
			} else if (!strcmp(c, "pause")) {
				int r2 = hold_change(&paused, 1);
				pthread_mutex_unlock(&mu);
				if (r2 > 0 && aopen) a_pause(ahandle);
				bt_stopped();
				pthread_mutex_lock(&mu);
			} else if (!strncmp(c, "click ", 6)) {
				click_ask(c + 6);
			} else if (!strcmp(c, "quit")) {
				pthread_mutex_unlock(&mu);
				goto out;
			}
			pthread_mutex_unlock(&mu);
			size_t used = (size_t)(nl + 1 - line);
			memmove(line, nl + 1, have - used);
			have -= used;
		}
		if (have >= sizeof(line) - 1) have = 0;
	}
out:
	pthread_mutex_lock(&mu);
	quitting = 1;
	pthread_cond_broadcast(&cv);
	pthread_mutex_unlock(&mu);
	streams_end();   /* (audiomgrd keeps the stream of a program that just exits: audio_shared.h) */
	bt_stopped();
	_exit(0);
}
