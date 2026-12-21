/*
 * cyberslate_play.c — `cyberslate-play`: Audiobooks' player on the Kindle Basic 2024.
 * One book's files, in order: decoded (minimp3; MP4/M4B/M4A: mp4.c and FAAD2; 16-bit PCM WAV), sped up or slowed down
 * with the pitch kept (Sonic), our volume, then direct 48 kHz stereo A2DP to cyberslate-hfp.so (falling back to
 * libaudioClient / audiomgrd → Bluetooth headphones), as cyberslate-tts plays its voice. A glibc program for the same
 * reason (libaudioClient is glibc). Audiobooks (cyberslate/src/app_audiobooks.c) starts it with pipes; it dies with
 * the app (PR_SET_PDEATHSIG, EOF on stdin).
 * Lines in, on stdin:
 *   add PATH     the book's next file
 *   part START END PATH   the next entry is that part of a file, in ms (an M4B's chapter: the next part of the same
 *                file runs on, no seek)
 *   go N MS      file N (0-based) at MS: playing, unless paused (paused stays paused)
 *   pause | resume
 *   rate F       the speed, 0.5–4, the pitch kept (what the mixer already holds, ~0.7 s, plays as it was)
 *   gain F       the volume, 0–1
 *   smart 0|1    Smart Speed: pauses shortened to 0.2 s (audio_fx.c)
 *   boost 0|1    Voice Boost: loudness evened, rumble cut
 *   click KIND   a short sound for a tap on the screen (play, pause, back, fwd), on a second stream of its own (the
 *                main stream buffers ~0.7 s), opened on first use and closed after CLICK_IDLE_S idle; at the volume's
 *                level
 *   stop         nothing plays (the list stays; `go` again)
 *   quit
 * Lines out, on stdout, as the audio is heard (the mixer's own clock: see cyberslate-tts):
 *   ready | file N MS (file N begins to be heard; MS its length) | pos N MS (twice a second while playing, and at a
 *   pause) | end (the last file is over) | err N MESSAGE (file N can't be played; the next one plays) | out 0 |
 *   out 1 NAME | button N | saved MS (the source time Smart Speed has left out since we started, as it grows by 1 s)
 * The effects work on the source, before Sonic: positions stay the file's own, a pause left out is a jump in them.
 * The headphones (out), their buttons and Bluetooth's idle disconnect: shared via audio_shared.h.
 * The stream is always 16-bit stereo at the file's rate (a mono file is doubled), so mono and stereo files run into
 * each other without a new stream; only a change of sample rate opens one (after the old one has played out).
 *
 * Build (tools/build.sh): zig cc -target arm-linux-gnueabihf.2.20 -mcpu=cortex_a7 -O2 -s -I cyberslate/src
 *   cyberslate_play.c cyberslate/src/third_party/sonic.c -ldl -lpthread -lm. No stdout/stderr data symbols (printf and
 *   fprintf(stderr) are never used: every line goes out with write()).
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
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

/* minimp3_ex maps a file with MAP_POPULATE, which makes the kernel read the entire file on open (~9 s for 85 MB on
 * the Kindle). Disabling it lets pages fault in as they are read. */
#include <sys/mman.h>
#undef MAP_POPULATE
#define MAP_POPULATE 0
#define MINIMP3_IMPLEMENTATION
#include "third_party/minimp3_ex.h"
#include "third_party/sonic.h"
#include "audio_fx.h"
#include "mp4.h"
#include "neaacdec.h"

/* direct 48 kHz stereo A2DP to cyberslate-btd via /var/run/cyberslate/a2dp.pcm */

typedef void SpeexResamplerState;
static SpeexResamplerState *(*sp_init)(uint32_t, uint32_t, uint32_t, int, int *);
static void (*sp_destroy)(SpeexResamplerState *);
static int (*sp_proc)(SpeexResamplerState *, const int16_t *, uint32_t *, int16_t *, uint32_t *);
static int (*sp_reset)(SpeexResamplerState *);
static int sp_ok;

#define PCM_SOCK            "/var/run/cyberslate/a2dp.pcm"
#define DIRECT_HANDLE       0x52535432
#define DIRECT_CLICK_HANDLE 0x5253434b
#define DIRECT_OUT_RATE     48000
enum { PCM_CMD_PCM = 1, PCM_CMD_FLUSH = 2, PCM_CMD_PAUSE = 3, PCM_CMD_DRAIN = 4, PCM_CMD_CLICK = 5, PCM_CMD_ROUTE = 6 };
typedef struct { uint32_t cmd, len; } pcm_hdr_t;

static pthread_mutex_t pcm_tx_mu = PTHREAD_MUTEX_INITIALIZER;
static volatile int pcm_fd = -1;
static uint32_t pcm_route;
static int no_direct;
static SpeexResamplerState *pcm_rs, *ck_rs;
static int pcm_rs_rate;
/* Built-in 16-tap Kaiser-windowed sinc stereo resampler fallback when libspeexdsp.so.1 is absent (e.g. Kobo).
 * Uses an 8-frame lookahead over a 16-frame tail buffer so every tap is always in bounds with zero chunk-boundary
 * discontinuities, and bandlimits below min(in_rate, out_rate) for clean anti-imaging / anti-aliasing. */
#define SOFT_TAPS   16
#define SOFT_HALF   8
#define SOFT_PHASES 64
typedef struct {
	double pos, step;
	int16_t tail[SOFT_TAPS][2];
	float lut[SOFT_PHASES + 1][SOFT_TAPS];
	int rate;
} SoftRs;
static SoftRs soft_rs, soft_ck_rs;
static double soft_bessel_i0(double x) {
	double sum = 1.0, term = 1.0, y = 0.25 * x * x;
	for (int k = 1; k <= 20; k++) {
		term *= y / ((double)k * (double)k);
		sum += term;
		if (term < 1e-12 * sum) break;
	}
	return sum;
}
static void soft_rs_reset(SoftRs *r, int rate) {
	int sr = rate > 0 ? rate : DIRECT_OUT_RATE;
	int rebuild = r->rate != sr;
	r->pos = -(double)SOFT_HALF;
	r->step = (double)sr / (double)DIRECT_OUT_RATE;
	memset(r->tail, 0, sizeof(r->tail));
	if (!rebuild) return;
	r->rate = sr;
	double fc = sr > DIRECT_OUT_RATE ? 0.45 * ((double)DIRECT_OUT_RATE / (double)sr) : 0.45;
	double beta = 6.5, inv_i0 = 1.0 / soft_bessel_i0(beta);
	for (int p = 0; p <= SOFT_PHASES; p++) {
		double frac = (double)p / (double)SOFT_PHASES;
		double sum = 0.0;
		for (int k = 0; k < SOFT_TAPS; k++) {
			double x = (double)(k - (SOFT_HALF - 1)) - frac;
			double u = x / (double)SOFT_HALF;
			double w = fabs(u) < 1.0 ? soft_bessel_i0(beta * sqrt(1.0 - u * u)) * inv_i0 : 0.0;
			double sx = 2.0 * fc * x;
			double sinc = fabs(sx) < 1e-9 ? 1.0 : sin(3.14159265358979323846 * sx) / (3.14159265358979323846 * sx);
			double v = w * 2.0 * fc * sinc;
			r->lut[p][k] = (float)v;
			sum += v;
		}
		if (sum != 0.0) {
			float inv = (float)(1.0 / sum);
			for (int k = 0; k < SOFT_TAPS; k++) r->lut[p][k] *= inv;
		}
	}
}

static int a_init(int *h, int *cfg);
static int a_samples(int h, const void *buf, int nsamples, void *ud);
static int a_pause(int h);
static int a_resume(int h);
static int a_flush(int h);
static int a_drain(int h);
static int a_destroy(int *h, void *a, void *b, void *c);
static int ahandle, arate;   /* the stream and its rate (0: none open) */

static int debug;
#define AUDIO_SHARED_PART 1
#include "audio_shared.h"

/* ---- the state (under mu) ------------------------------------------------------------------------------------ */
static pthread_mutex_t mu = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t cv = PTHREAD_COND_INITIALIZER;
typedef struct { char *path; double start, end; } Ent;   /* the book's entries: a whole file, or a part (an M4B's chapter) */
static Ent *files;
static int nfiles, cap_files;
static int active;           /* a place was given (`go`) and the book isn't over */
static int want_file = -1;   /* `go`: the file and ms to open next (-1: none asked) */
static double want_ms;
static int paused, noout, quitting, need_reset, handed, gen, dead_calls;
#define HELD (paused || noout)
static float speed = 1.0f, gain = 1.0f;
static int fx_smart, fx_boost;
static double saved_all, saved_said;   /* Smart Speed's ms left out, and as last said */
static double tl_end, pause_t, delay_s;   /* the audio handed over so far is heard by tl_end (+ delay_s) */

/* lines sent when the audio reaches them (file N, end), as cyberslate-tts's start/word/end */
typedef struct { double t; char line[48]; } Pend;
#define MAXPEND 64
static Pend pend[MAXPEND];
static int npend;
/* what the audio handed over is: from T0 to T1 (heard), file FILE from MS0 to MS1. The place heard now is found in them */
typedef struct { double t0, t1, ms0, ms1; int file; } Seg;
#define MAXSEG 128
static Seg seg[MAXSEG];
static int nseg, last_file = -1;
static double last_ms;
static void seg_add(double t0, double t1, int file, double ms0, double ms1) {
	if (nseg && nseg >= MAXSEG / 2 && seg[nseg - 1].file == file) {   /* (a long run ahead: the last one grows) */
		seg[nseg - 1].t1 = t1, seg[nseg - 1].ms1 = ms1;
		return;
	}
	if (nseg == MAXSEG) return;
	seg[nseg++] = (Seg){t0, t1, ms0, ms1, file};
}
static int heard(double now, int *file, double *ms) {   /* the place heard at NOW: 0 if none yet */
	while (nseg && seg[0].t1 <= now) {
		last_file = seg[0].file, last_ms = seg[0].ms1;
		memmove(seg, seg + 1, sizeof(Seg) * --nseg);
	}
	if (nseg && seg[0].t0 <= now) {
		double f = (now - seg[0].t0) / (seg[0].t1 - seg[0].t0);
		*file = seg[0].file, *ms = seg[0].ms0 + f * (seg[0].ms1 - seg[0].ms0);
		return 1;
	}
	if (nseg && last_file != seg[0].file) { *file = seg[0].file, *ms = seg[0].ms0; return 1; }
	if (last_file < 0) return 0;
	*file = last_file, *ms = last_ms;
	return 1;
}
static void say_pos(double now) {
	int f;
	double ms;
	if (heard(now, &f, &ms)) say_line("pos %d %.0f", f, ms);
}
#define AUDIO_HOLD_SHIFT(d) for (int k_ = 0; k_ < nseg; k_++) seg[k_].t0 += (d), seg[k_].t1 += (d)
#define AUDIO_STREAM_OPEN arate
#define AUDIO_GOING (active && !HELD)
#define AUDIO_SHARED_PART 2
#include "audio_shared.h"

/* ---- a file: decoded to 16-bit stereo -------------------------------------------------------------------------
 * MP3: minimp3_ex builds a sample index on open for sample-accurate seeking. Files over MP3_SCAN_MAX skip the index
 * and seek by byte instead, because scanning the whole file through /mnt/us's FUSE blocks startup (6.4 s for 85 MB,
 * ~18 s for 245 MB; even with a VBR tag, the first seek scans). Length comes from the VBR tag if present, else file
 * bytes at the first frame's bitrate; byte seeking is exact for CBR and approximate for VBR.
 * MP4/M4B/M4A: mp4.c's sample tables + FAAD2 (AAC-LC and HE-AAC; actual rate is known once a frame decodes because
 * SBR doubles it), seeking to the enclosing frame (within ~23 ms). */
#define MP3_SCAN_MAX (24 << 20)   /* bigger MP3s: no index (seconds of reading at the open) */
typedef struct {
	int open, mp4, wav, live, rate, ch;   /* (wav: 16-bit PCM WAV; live: HTTP/HTTPS MP3 radio stream) */
	long wav_data, wav_frames;      /* WAV: where its samples start, how many frames */
	double ms;              /* its length (0: live stream) */
	uint64_t at;            /* MP3: the next frame (a sample per channel) */
	int byteseek;           /* MP3 over MP3_SCAN_MAX: no index, seeks by byte */
	mp3dec_ex_t mp3;
	int live_fd;
	pid_t live_pid;
	mp3dec_t live_dec;
	unsigned char *live_buf;
	size_t live_len, live_cap;
	Mp4 m;                  /* MP4: the tables, the decoder, the next sample, what's decoded and not yet read */
	NeAACDecHandle aac;
	FILE *f;
	uint32_t sample;
	double base_ms;         /* where the reading began (a seek), and the frames read since */
	uint64_t out;
	int16_t *pend;
	int npend, pend_at, pend_cap;
	unsigned char *fbuf;
	uint32_t fcap;
} Src;
static void src_close(Src *s);
static int is_http_url(const char *path) {
	return path && (!strncmp(path, "http://", 7) || !strncmp(path, "https://", 8));
}
#define LIVE_BUF_CAP 65536
#define LIVE_MIN_BYTES 8192
static int live_frame(Src *s) {   /* decode the next live HTTP MP3 frame into pend (stereo): 0 at EOF */
	for (;;) {
		while (s->live_fd >= 0 && s->live_len < LIVE_MIN_BYTES) {
			ssize_t r;
			do { r = read(s->live_fd, s->live_buf + s->live_len, s->live_cap - s->live_len); }
			while (r < 0 && errno == EINTR);
			if (r <= 0) {
				close(s->live_fd);
				s->live_fd = -1;
				break;
			}
			s->live_len += (size_t)r;
		}
		if (s->live_len == 0) return 0;
		mp3d_sample_t pcm[MINIMP3_MAX_SAMPLES_PER_FRAME];
		mp3dec_frame_info_t info;
		memset(&info, 0, sizeof(info));
		int samples = mp3dec_decode_frame(&s->live_dec, s->live_buf, (int)s->live_len, pcm, &info);
		if (info.frame_bytes > 0) {
			size_t fb = (size_t)info.frame_bytes;
			if (fb < s->live_len) memmove(s->live_buf, s->live_buf + fb, s->live_len - fb);
			s->live_len = fb < s->live_len ? s->live_len - fb : 0;
			if (samples > 0 && info.channels > 0 && info.hz > 0) {
				if (!s->rate) s->rate = info.hz;
				if (s->npend + samples > s->pend_cap) {
					s->pend_cap = s->npend + samples + 4096;
					s->pend = realloc(s->pend, sizeof(int16_t) * 2 * (size_t)s->pend_cap);
				}
				for (int i = 0; i < samples; i++) {
					int16_t l = pcm[i * info.channels];
					int16_t r = info.channels > 1 ? pcm[i * info.channels + 1] : l;
					s->pend[2 * (s->npend + i)] = l;
					s->pend[2 * (s->npend + i) + 1] = r;
				}
				s->npend += samples;
				return 1;
			}
			continue;
		}
		if (s->live_fd < 0) return 0;
		if (s->live_len >= s->live_cap) {
			size_t drop = s->live_cap / 2;
			memmove(s->live_buf, s->live_buf + drop, s->live_len - drop);
			s->live_len -= drop;
		}
		ssize_t r;
		do { r = read(s->live_fd, s->live_buf + s->live_len, s->live_cap - s->live_len); }
		while (r < 0 && errno == EINTR);
		if (r <= 0) {
			close(s->live_fd);
			s->live_fd = -1;
		} else {
			s->live_len += (size_t)r;
		}
	}
}
static int live_open(Src *s, const char *url, char *err, size_t en) {
	int pfd[2];
	if (pipe(pfd) != 0) { snprintf(err, en, "pipe failed"); return -1; }
	pid_t pid = fork();
	if (pid < 0) {
		close(pfd[0]);
		close(pfd[1]);
		snprintf(err, en, "fork failed");
		return -1;
	}
	if (pid == 0) {
		prctl(PR_SET_PDEATHSIG, SIGKILL);
		close(pfd[0]);
		int nul = open("/dev/null", O_RDWR);
		if (nul >= 0) {
			dup2(nul, 0);
			dup2(nul, 2);
			if (nul > 2) close(nul);
		}
		dup2(pfd[1], 1);
		if (pfd[1] > 2) close(pfd[1]);
		const char *cbin = access("/opt/cyberslate/bin/curl", X_OK) == 0 ? "/opt/cyberslate/bin/curl" : "curl";
		char *const av[] = {
			(char *)cbin, (char *)"-sS", (char *)"-f", (char *)"-L",
			(char *)"--connect-timeout", (char *)"6",
			(char *)"-A", (char *)"CyberSlate/1.0",
			(char *)url, NULL
		};
		execvp(cbin, av);
		_exit(127);
	}
	close(pfd[1]);
	s->live = 1;
	s->live_fd = pfd[0];
	s->live_pid = pid;
	s->live_cap = LIVE_BUF_CAP;
	s->live_buf = malloc(s->live_cap);
	if (!s->live_buf) { snprintf(err, en, "out of memory"); src_close(s); return -1; }
	mp3dec_init(&s->live_dec);
	s->open = 1;
	if (!live_frame(s) || !s->rate) {
		snprintf(err, en, "couldn't reach radio stream");
		src_close(s);
		return -1;
	}
	s->ch = 2;
	s->ms = 0;
	return 0;
}
static int is_mp4(const char *path) {
	unsigned char h[8];
	FILE *f = fopen(path, "rb");
	int ok = f && fread(h, 1, 8, f) == 8 && !memcmp(h + 4, "ftyp", 4);
	if (f) fclose(f);
	return ok;
}
#define AAC_FRAME_MAX (1u << 20)
static int aac_frame(Src *s) {   /* decode the next sample into pend (stereo): 0 at the end */
	while (s->sample < s->m.nsamples) {
		uint32_t n = s->m.size[s->sample];
		if (n > AAC_FRAME_MAX) { s->sample++; continue; }   /* (untrusted size: no AAC frame is this big, and n + 1024 could wrap) */
		if (n > s->fcap) {
			unsigned char *b = realloc(s->fbuf, n + 1024);
			if (!b) return 0;
			s->fbuf = b, s->fcap = n + 1024;
		}
		if (fseeko(s->f, (off_t)mp4_sample_off(&s->m, s->sample), SEEK_SET) || fread(s->fbuf, 1, n, s->f) != n) return 0;
		s->sample++;
		NeAACDecFrameInfo fi;
		int16_t *pcm = NeAACDecDecode(s->aac, &fi, s->fbuf, n);
		if (fi.error || !pcm || !fi.samples || !fi.channels) continue;   /* (a bad frame, or the decoder's first: nothing) */
		int frames = (int)(fi.samples / fi.channels);
		if (!s->rate) s->rate = (int)fi.samplerate;
		if (s->npend + frames > s->pend_cap) s->pend_cap = s->npend + frames + 4096, s->pend = realloc(s->pend, sizeof(int16_t) * 2 * (size_t)s->pend_cap);
		for (int i = 0; i < frames; i++) {
			int16_t l = pcm[i * fi.channels], r = fi.channels > 1 ? pcm[i * fi.channels + 1] : l;
			s->pend[2 * (s->npend + i)] = l, s->pend[2 * (s->npend + i) + 1] = r;
		}
		s->npend += frames;
		return 1;
	}
	return 0;
}
static void src_close(Src *s) {
	if (s->open && !s->mp4 && !s->wav && !s->live) mp3dec_ex_close(&s->mp3);
	if (s->live && s->live_fd > 2) close(s->live_fd);
	if (s->live_pid > 0) {
		kill(s->live_pid, SIGKILL);
		waitpid(s->live_pid, NULL, 0);
	}
	free(s->live_buf);
	if (s->aac) NeAACDecClose(s->aac);
	if (s->f) fclose(s->f);
	mp4_close(&s->m);
	free(s->pend), free(s->fbuf);
	memset(s, 0, sizeof(*s));
	s->live_fd = -1;
}
static uint32_t rd32(const unsigned char *p) { return p[0] | p[1] << 8 | p[2] << 16 | (uint32_t)p[3] << 24; }
static int wav_open(Src *s, const char *path) {   /* 1: a 16-bit PCM WAV, opened; 0: not one */
	unsigned char h[12], c[8], f[16];
	FILE *fp = fopen(path, "rb");
	if (!fp) return 0;
	if (fread(h, 1, 12, fp) != 12 || memcmp(h, "RIFF", 4) || memcmp(h + 8, "WAVE", 4)) { fclose(fp); return 0; }
	int fmt = 0;
	while (fread(c, 1, 8, fp) == 8) {   /* the chunks: fmt, then data */
		uint32_t n = rd32(c + 4);
		if (!memcmp(c, "fmt ", 4) && n >= 16 && fread(f, 1, 16, fp) == 16) {
			if (f[0] != 1 || f[1] || f[14] != 16) break;   /* (PCM, 16-bit only) */
			s->ch = f[2], s->rate = (int)rd32(f + 4), fmt = 1;
			if (n > 16) fseek(fp, (long)(n - 16 + (n & 1)), SEEK_CUR);
		} else if (!memcmp(c, "data", 4) && fmt && s->ch > 0 && s->rate > 0) {
			s->f = fp, s->wav = 1, s->open = 1, s->wav_data = ftell(fp), s->wav_frames = (long)(n / (2u * (unsigned)s->ch));
			s->ms = (double)s->wav_frames * 1000.0 / s->rate;
			return 1;
		} else fseek(fp, (long)(n + (n & 1)), SEEK_CUR);
	}
	fclose(fp);
	s->ch = s->rate = 0;
	return 0;
}
static int src_open(Src *s, const char *path, char *err, size_t en) {
	memset(s, 0, sizeof(*s));
	s->live_fd = -1;
	if (is_http_url(path)) return live_open(s, path, err, en);
	if (wav_open(s, path)) return 0;
	if (is_mp4(path)) {
		s->mp4 = 1;
		unsigned long rate = 0;
		unsigned char ch = 0;
		if (mp4_open(&s->m, path, 1) || !s->m.asc_len || !s->m.nsamples) { snprintf(err, en, "not an AAC audiobook"); src_close(s); return -1; }
		s->f = fopen(path, "rb");
		s->aac = NeAACDecOpen();
		NeAACDecConfigurationPtr c = s->aac ? NeAACDecGetCurrentConfiguration(s->aac) : NULL;
		if (c) c->outputFormat = FAAD_FMT_16BIT, c->downMatrix = 1, NeAACDecSetConfiguration(s->aac, c);
		if (!s->f || !c || NeAACDecInit2(s->aac, s->m.asc, (unsigned long)s->m.asc_len, &rate, &ch) < 0) {
			snprintf(err, en, "the AAC decoder refused it");
			src_close(s);
			return -1;
		}
		s->open = 1;
		for (int i = 0; i < 4 && !s->npend; i++) if (!aac_frame(s)) break;   /* (the real rate: decoded) */
		if (!s->rate) s->rate = (int)rate;
		s->ch = 2, s->ms = mp4_ms(&s->m);
		if (!s->rate) { snprintf(err, en, "no audio in it"); src_close(s); return -1; }
		return 0;
	}
	struct stat sb;
	int big = stat(path, &sb) == 0 && sb.st_size > MP3_SCAN_MAX;
	int rc = mp3dec_ex_open(&s->mp3, path, big ? MP3D_SEEK_TO_BYTE | MP3D_DO_NOT_SCAN : MP3D_SEEK_TO_SAMPLE);
	if (rc || !s->mp3.info.hz || !s->mp3.info.channels) {
		snprintf(err, en, "can't decode (minimp3 %d)", rc);
		if (!rc) mp3dec_ex_close(&s->mp3);
		return -1;
	}
	s->open = 1, s->rate = s->mp3.info.hz, s->ch = s->mp3.info.channels, s->byteseek = big;
	if (big && !(s->mp3.vbr_tag_found && s->mp3.samples)) {   /* (kbps = bits per ms) */
		double data = (double)(s->mp3.file.size - s->mp3.start_offset);
		s->ms = s->mp3.info.bitrate_kbps > 0 ? data * 8.0 / s->mp3.info.bitrate_kbps : 0;
	} else s->ms = (double)s->mp3.samples / s->ch * 1000.0 / s->rate;
	return 0;
}
static int src_seek(Src *s, double ms) {
	if (s->live) { (void)ms; return 0; }
	if (s->wav) {
		long fr = ms > 0 ? (long)(ms * s->rate / 1000.0) : 0;
		if (fr > s->wav_frames) fr = s->wav_frames;
		s->at = (uint64_t)fr;
		return fseek(s->f, s->wav_data + fr * 2L * s->ch, SEEK_SET);
	}
	if (s->mp4) {
		uint32_t smp = mp4_sample_at(&s->m, ms);
		NeAACDecPostSeekReset(s->aac, (long)smp);
		s->sample = smp, s->base_ms = mp4_sample_ms(&s->m, smp), s->out = 0, s->npend = s->pend_at = 0;
		return 0;
	}
	if (s->byteseek) {   /* (that share of the bytes after the first frame) */
		if (ms < 0) ms = 0;
		if (s->ms > 0 && ms > s->ms) ms = s->ms;
		double data = (double)(s->mp3.file.size - s->mp3.start_offset);
		if (mp3dec_ex_seek(&s->mp3, s->mp3.start_offset + (uint64_t)(s->ms > 0 ? data * ms / s->ms : 0))) return -1;
		s->at = (uint64_t)(ms * s->rate / 1000.0);
		return 0;
	}
	uint64_t f = (uint64_t)(ms > 0 ? ms * s->rate / 1000.0 : 0);
	if (f * s->ch > s->mp3.samples) f = s->mp3.samples / s->ch;
	if (mp3dec_ex_seek(&s->mp3, f * s->ch)) return -1;
	s->at = f;
	return 0;
}
static int src_read(Src *s, int16_t *out, int frames) {   /* stereo frames into OUT: 0 at the end */
	if (frames > 8192) frames = 8192;
	if (s->mp4 || s->live) {
		int got = 0;
		while (got < frames) {
			if (s->pend_at >= s->npend) {
				s->npend = s->pend_at = 0;
				if (!(s->live ? live_frame(s) : aac_frame(s))) break;
			}
			int k = s->npend - s->pend_at < frames - got ? s->npend - s->pend_at : frames - got;
			memcpy(out + 2 * got, s->pend + 2 * s->pend_at, sizeof(int16_t) * 2 * (size_t)k);
			s->pend_at += k, got += k;
		}
		s->out += (uint64_t)got;
		return got;
	}
	static int16_t tmp[8192 * 2];
	if (s->wav) {
		if ((long)s->at + frames > s->wav_frames) frames = (int)(s->wav_frames - (long)s->at);
		size_t got = frames > 0 && s->ch <= 2 ? fread(tmp, 2u * (unsigned)s->ch, (size_t)frames, s->f) : 0;
		for (size_t i = 0; i < got; i++) {
			int16_t l = tmp[i * s->ch], r = s->ch > 1 ? tmp[i * s->ch + 1] : l;
			out[2 * i] = l, out[2 * i + 1] = r;
		}
		s->at += got;
		return (int)got;
	}
	size_t got = mp3dec_ex_read(&s->mp3, tmp, (size_t)frames * s->ch) / s->ch;
	for (size_t i = 0; i < got; i++) {
		int16_t l = tmp[i * s->ch], r = s->ch > 1 ? tmp[i * s->ch + 1] : l;
		out[2 * i] = l, out[2 * i + 1] = r;
	}
	s->at += got;
	return (int)got;
}
static double src_ms(const Src *s) {
	if (s->live) return s->rate > 0 ? (double)s->out * 1000.0 / s->rate : 0;
	if (s->wav) return (double)s->at * 1000.0 / s->rate;
	return s->mp4 ? s->base_ms + (double)s->out * 1000.0 / s->rate : (double)s->at * 1000.0 / s->rate;
}

/* ---- Bluetooth's idle disconnect: as cyberslate-tts (bt_send there) ----------------------------------------------- */
#define AUDIO_SHARED_PART 3
#include "audio_shared.h"

/* ---- the stream (direct 48 kHz stereo to cyberslate-hfp.so, with automatic fallback to libaudioClient) ------------ */
static int direct_send_all(int fd, const void *buf, size_t n) {
	const uint8_t *p = buf;
	size_t sent = 0;
	while (sent < n) {
		ssize_t r = send(fd, p + sent, n - sent, MSG_NOSIGNAL);
		if (r < 0) {
			if (errno == EINTR) continue;
			return -1;
		}
		if (r == 0) return -1;
		sent += (size_t)r;
	}
	return 0;
}
static int direct_connect_locked(void) {
	if (pcm_fd >= 0) return 0;
	if (no_direct) return -1;
	int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
	if (fd < 0) return -1;
	int snd = 16384;
	struct timeval tv_s = {1, 500000}, tv_r = {2, 0};
	setsockopt(fd, SOL_SOCKET, SO_SNDBUF, &snd, sizeof(snd));
	setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv_s, sizeof(tv_s));
	setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv_r, sizeof(tv_r));
	struct sockaddr_un sa;
	memset(&sa, 0, sizeof(sa));
	sa.sun_family = AF_UNIX;
	snprintf(sa.sun_path, sizeof(sa.sun_path), "%s", PCM_SOCK);
	if (connect(fd, (struct sockaddr *)&sa, sizeof(sa)) < 0) {
		close(fd);
		return -1;
	}
	pcm_fd = fd;
	if (pcm_route) {
		pcm_hdr_t rh = {PCM_CMD_ROUTE, sizeof(uint32_t)};
		uint32_t r = pcm_route;
		if (direct_send_all(fd, &rh, sizeof(rh)) < 0 || direct_send_all(fd, &r, sizeof(r)) < 0) {
			close(fd);
			pcm_fd = -1;
			return -1;
		}
	}
	return 0;
}
static void direct_close_locked(void) {
	if (pcm_fd >= 0) close(pcm_fd), pcm_fd = -1;
}
static int direct_set_rate_locked(int rate) {
	if (rate <= 0) return -1;
	if (pcm_rs_rate == rate && (rate == DIRECT_OUT_RATE || !sp_ok || pcm_rs)) return 0;
	if (pcm_rs) sp_destroy(pcm_rs), pcm_rs = NULL;
	soft_rs_reset(&soft_rs, rate);
	if (rate != DIRECT_OUT_RATE && sp_ok) {
		int err = 0;
		pcm_rs = sp_init(2, (uint32_t)rate, DIRECT_OUT_RATE, 5, &err);
		if (!pcm_rs || err) {
			if (pcm_rs) sp_destroy(pcm_rs), pcm_rs = NULL;
		}
	}
	pcm_rs_rate = rate;
	return 0;
}
static int direct_change_rate(int rate) {
	pthread_mutex_lock(&pcm_tx_mu);
	int rc = pcm_fd >= 0 ? direct_set_rate_locked(rate) : -1;
	pthread_mutex_unlock(&pcm_tx_mu);
	if (debug && rc == 0) say_line("dbg direct stereo rate -> %d Hz", rate);
	return rc;
}
static int direct_send_cmd_locked(uint32_t cmd, const void *data, uint32_t len) {
	if (pcm_fd < 0) return -1;
	pcm_hdr_t h = {cmd, len};
	if (direct_send_all(pcm_fd, &h, sizeof(h)) < 0 || (len > 0 && direct_send_all(pcm_fd, data, len) < 0)) {
		direct_close_locked();
		return -1;
	}
	return 0;
}
static int direct_send_pcm48_locked(const int16_t *pcm, int frames) {
	int off = 0;
	while (off < frames) {
		int chunk = frames - off > 1920 ? 1920 : frames - off;   /* 40 ms slices matching Bluedroid tick */
		if (direct_send_cmd_locked(PCM_CMD_PCM, pcm + 2 * off, (uint32_t)chunk * 4u) < 0) return -1;
		off += chunk;
	}
	return 0;
}
static int direct_soft_push_locked(SoftRs *r, uint32_t cmd, const int16_t *in, int frames, int16_t *dst, int cap) {
	if (frames <= 0) return 0;
	int oc = 0;
	double pos = r->pos, step = r->step, lim = (double)(frames - SOFT_HALF);
	while (pos < lim) {
		int idx = (int)floor(pos);
		double frac = pos - (double)idx;
		double pf = frac * (double)SOFT_PHASES;
		int p0 = (int)pf;
		if (p0 >= SOFT_PHASES) p0 = SOFT_PHASES - 1;
		float a = (float)(pf - (double)p0), b = 1.0f - a;
		const float *c0 = r->lut[p0], *c1 = r->lut[p0 + 1];
		float l = 0.0f, rv = 0.0f;
		int base = idx - (SOFT_HALF - 1);
		for (int k = 0; k < SOFT_TAPS; k++) {
			int si = base + k;
			float w = b * c0[k] + a * c1[k];
			int16_t s0, s1;
			if (si < 0) {
				int ti = SOFT_TAPS + si;
				if (ti < 0) ti = 0;
				s0 = r->tail[ti][0], s1 = r->tail[ti][1];
			} else {
				s0 = in[2 * si], s1 = in[2 * si + 1];
			}
			l += w * (float)s0;
			rv += w * (float)s1;
		}
		dst[2 * oc]     = l < -32768.0f ? -32768 : l > 32767.0f ? 32767 : (int16_t)lrintf(l);
		dst[2 * oc + 1] = rv < -32768.0f ? -32768 : rv > 32767.0f ? 32767 : (int16_t)lrintf(rv);
		oc++;
		pos += step;
		if (oc == cap) {
			int rc = cmd == PCM_CMD_PCM ? direct_send_pcm48_locked(dst, oc)
						    : direct_send_cmd_locked(cmd, dst, (uint32_t)oc * 4u);
			if (rc < 0) return -1;
			oc = 0;
			if (cmd != PCM_CMD_PCM) break;
		}
	}
	if (oc > 0) {
		int rc = cmd == PCM_CMD_PCM ? direct_send_pcm48_locked(dst, oc)
					    : direct_send_cmd_locked(cmd, dst, (uint32_t)oc * 4u);
		if (rc < 0) return -1;
	}
	if (frames >= SOFT_TAPS) {
		for (int k = 0; k < SOFT_TAPS; k++)
			r->tail[k][0] = in[2 * (frames - SOFT_TAPS + k)], r->tail[k][1] = in[2 * (frames - SOFT_TAPS + k) + 1];
	} else {
		int keep = SOFT_TAPS - frames;
		memmove(r->tail, r->tail + frames, (size_t)keep * sizeof(r->tail[0]));
		for (int k = 0; k < frames; k++)
			r->tail[keep + k][0] = in[2 * k], r->tail[keep + k][1] = in[2 * k + 1];
	}
	r->pos = pos - (double)frames;
	return 0;
}
static int a_init(int *h, int *cfg) {
	(void)cfg;
	if (!no_direct && access(PCM_SOCK, F_OK) == 0) {
		*h = DIRECT_CLICK_HANDLE;
		return 0;
	}
	return -1;
}
static int a_samples(int h, const void *buf, int nsamples, void *ud) {
	if (h == DIRECT_HANDLE) {
		static int16_t sc[2 * 4096], rs[2 * 4096];
		const int16_t *in = (const int16_t *)buf;
		int frames = nsamples / 2, off = 0, rc = 0;
		pthread_mutex_lock(&pcm_tx_mu);
		if (pcm_fd < 0 && direct_connect_locked() < 0) { pthread_mutex_unlock(&pcm_tx_mu); return -1; }
		while (off < frames) {
			int chunk = frames - off > 4096 ? 4096 : frames - off;
			/* -1.00 dB (29204/32768) headroom before resampling & SBC to prevent inter-sample clipping */
			for (int k = 0; k < 2 * chunk; k++)
				sc[k] = (int16_t)(((int32_t)in[2 * off + k] * 29204 + 16384) >> 15);
			if (pcm_rs_rate == DIRECT_OUT_RATE) {
				if (direct_send_pcm48_locked(sc, chunk) < 0) { rc = -1; break; }
			} else if (pcm_rs) {
				int in_off = 0;
				while (in_off < chunk) {
					uint32_t ilen = (uint32_t)(chunk - in_off), olen = 4096;
					sp_proc(pcm_rs, sc + 2 * in_off, &ilen, rs, &olen);
					if (olen > 0 && direct_send_pcm48_locked(rs, (int)olen) < 0) { rc = -1; break; }
					if (ilen == 0 && olen == 0) break;
					in_off += (int)ilen;
				}
				if (rc < 0) break;
			} else if (pcm_rs_rate > 0) {
				if (direct_soft_push_locked(&soft_rs, PCM_CMD_PCM, sc, chunk, rs, 4096) < 0) { rc = -1; break; }
			} else { rc = -1; break; }
			off += chunk;
		}
		pthread_mutex_unlock(&pcm_tx_mu);
		return rc;
	}
	if (h == DIRECT_CLICK_HANDLE) {
		static int16_t c48[2 * 16384];
		const int16_t *in = (const int16_t *)buf;
		int frames = nsamples / 2;
		pthread_mutex_lock(&pcm_tx_mu);
		int rc = -1;
		if (direct_connect_locked() == 0) {
			if (sp_ok) {
				if (!ck_rs) {
					int err = 0;
					ck_rs = sp_init(2, 44100, DIRECT_OUT_RATE, 3, &err);
					if (err && ck_rs) sp_destroy(ck_rs), ck_rs = NULL;
				}
				if (ck_rs) {
					sp_reset(ck_rs);
					uint32_t ilen = (uint32_t)frames, olen = 16384;
					sp_proc(ck_rs, in, &ilen, c48, &olen);
					if (olen > 0) rc = direct_send_cmd_locked(PCM_CMD_CLICK, c48, olen * 4u);
				}
			} else {
				static int16_t cpad[2 * (14000 + SOFT_HALF)];
				int ncopy = frames > 14000 ? 14000 : frames;
				memcpy(cpad, in, (size_t)ncopy * 4u);
				memset(cpad + 2 * ncopy, 0, (size_t)SOFT_HALF * 4u);
				soft_rs_reset(&soft_ck_rs, 44100);
				rc = direct_soft_push_locked(&soft_ck_rs, PCM_CMD_CLICK, cpad, ncopy + SOFT_HALF, c48, 16384);
			}
		}
		pthread_mutex_unlock(&pcm_tx_mu);
		return rc;
	}
	(void)ud;
	return -1;
}
static int a_pause(int h) {
	if (h == DIRECT_HANDLE) {
		pthread_mutex_lock(&pcm_tx_mu);
		int rc = pcm_fd >= 0 ? direct_send_cmd_locked(PCM_CMD_PAUSE, NULL, 0) : 0;
		if (pcm_rs) sp_reset(pcm_rs);
		soft_rs_reset(&soft_rs, pcm_rs_rate);
		pthread_mutex_unlock(&pcm_tx_mu);
		return rc;
	}
	return 0;
}
static int a_resume(int h) { (void)h; return 0; }
static int a_flush(int h) {
	if (h == DIRECT_HANDLE) {
		pthread_mutex_lock(&pcm_tx_mu);
		int rc = pcm_fd >= 0 ? direct_send_cmd_locked(PCM_CMD_FLUSH, NULL, 0) : 0;
		if (pcm_rs) sp_reset(pcm_rs);
		soft_rs_reset(&soft_rs, pcm_rs_rate);
		pthread_mutex_unlock(&pcm_tx_mu);
		return rc;
	}
	return 0;
}
static int a_drain(int h) {
	if (h == DIRECT_HANDLE) {
		pthread_mutex_lock(&pcm_tx_mu);
		int rc = 0;
		if (pcm_fd >= 0) {
			rc = direct_send_cmd_locked(PCM_CMD_DRAIN, NULL, 0);
			if (rc == 0) {
				uint8_t ack = 0;
				ssize_t r;
				do { r = recv(pcm_fd, &ack, 1, 0); } while (r < 0 && errno == EINTR);
				if (r <= 0) direct_close_locked(), rc = -1;
			}
		}
		pthread_mutex_unlock(&pcm_tx_mu);
		return rc;
	}
	return 0;
}
static int a_destroy(int *h, void *a, void *b, void *c) {
	(void)a; (void)b; (void)c;
	if (!h || !*h) return 0;
	if (*h == DIRECT_HANDLE) {
		int fd = pcm_fd;
		if (fd >= 0) shutdown(fd, SHUT_RDWR);   /* unblock any in-flight send() during streams_end() */
		pthread_mutex_lock(&pcm_tx_mu);
		direct_close_locked();
		if (pcm_rs) sp_destroy(pcm_rs), pcm_rs = NULL;
		pcm_rs_rate = 0;
		pthread_mutex_unlock(&pcm_tx_mu);
		*h = 0;
		return 0;
	}
	*h = 0;
	return 0;
}

static int open_stream(int rate) {   /* (the play thread's) */
	if (!no_direct && rate > 0) {
		pthread_mutex_lock(&pcm_tx_mu);
		int ok = direct_connect_locked() == 0 && direct_set_rate_locked(rate) == 0;
		if (!ok) direct_close_locked();
		pthread_mutex_unlock(&pcm_tx_mu);
		if (ok) {
			ahandle = DIRECT_HANDLE, arate = rate;
			if (debug) say_line("dbg direct stereo A2DP open (%d -> 48000 Hz, %s)", rate, pcm_rs ? "speex" : "cubic");
			return 0;
		}
	}
	say_line("err -1 a2dp.pcm unavailable");
	arate = 0;
	return -1;
}
static void close_stream(int drain) {   /* (the play thread's, never while another call is in the mixer) */
	if (!arate) return;
	if (drain) a_drain(ahandle);
	else if (ahandle == DIRECT_HANDLE) a_pause(ahandle);
	else a_flush(ahandle);
	a_destroy(&ahandle, NULL, NULL, NULL);
	arate = 0;
}

/* ---- playing (the play thread) -------------------------------------------------------------------------------- */
#define BT_IDLE_S 60
static void *play_main(void *arg) {
	(void)arg;
	delay_s = atof(getenv("PLAY_DELAY_MS") ? getenv("PLAY_DELAY_MS") : "150") / 1000;
	static Src src = {.live_fd = -1};
	static int16_t in[2 * 4096], out[2 * 8192], fxo[2 * (4096 + FX_MAXWIN)];
	static AudioFx fx;
	sonicStream son = NULL;
	int cur = -1, my_gen = -1, cur_rate = 0;
	char open_path[1024] = "";   /* (the file src has open: the next part of it runs on without a seek) */
	double cur_start = 0, cur_end = 0;   /* (the entry's part of its file: ms; end 0 = to the file's end) */
	float son_speed = 1.0f;
	double last_pos_t = 0, src_mark = 0;   /* (src_mark: the source ms the audio handed so far reaches) */
	pthread_mutex_lock(&mu);
	while (!out_looked && !quitting) pthread_cond_wait(&cv, &mu);   /* (wait for out_main's first check / HFP->A2DP reconnect) */
	for (;;) {
		if (need_reset) {   /* (a `go` or a `stop`: what the mixer holds goes with its stream) */
			need_reset = 0;
			int keep_direct = ahandle == DIRECT_HANDLE && active && !HELD;
			pthread_mutex_unlock(&mu);
			if (keep_direct) a_flush(ahandle);   /* instant seek/skip without A2DP suspend/resume */
			else close_stream(0);
			pthread_mutex_lock(&mu);
			continue;
		}
		pend_flush();
		if (quitting) break;
		if (want_file >= 0 && my_gen != gen) {   /* (a new place: open it) */
			int n = want_file;
			double ms = want_ms;
			char path[1024] = "";
			double st = 0, en = 0;
			if (n < nfiles) snprintf(path, sizeof(path), "%s", files[n].path), st = files[n].start, en = files[n].end;
			my_gen = gen, want_file = -1;
			pthread_mutex_unlock(&mu);
			char err[160] = "";
			int ok = path[0] != 0;
			if (ok && (!src.open || strcmp(open_path, path))) {   /* (another file: opened; the same: a seek in it) */
				src_close(&src);
				ok = src_open(&src, path, err, sizeof(err)) == 0;
				snprintf(open_path, sizeof(open_path), "%s", ok ? path : "");
			}
			ok = ok && src_seek(&src, st + ms) == 0;
			if (son) sonicDestroyStream(son), son = NULL;
			pthread_mutex_lock(&mu);
			if (my_gen != gen) continue;
			if (!ok) {
				say_line("err %d %s", n, path[0] ? err : "no such file");
				if (n + 1 < nfiles) want_file = n + 1, want_ms = 0, my_gen = -1;
				else active = 0, pend_add(tl_end + delay_s, "end");
				continue;
			}
			cur = n, cur_rate = src.rate, cur_start = st, cur_end = en, src_mark = src_ms(&src) - st;
			fx_reset(&fx);
			if (!nseg) last_file = cur, last_ms = src_mark;   /* (a new place; the next file keeps the last one's tail) */
			pend_add(tl_end > now_s() ? tl_end + delay_s : now_s() + delay_s, "file %d %.0f", cur, (en > 0 ? en : src.ms) - st);
			continue;
		}
		if (!active || !src.open || HELD) {   /* nothing to hand over: the next line's time, or news */
			if (bt_on && !HELD && !npend && now_s() > tl_end + BT_IDLE_S) {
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
		float sp = speed, g = gain;
		int this_gen = gen;
		fx.smart = fx_smart, fx.boost = fx_boost;
		pthread_mutex_unlock(&mu);

		/* decode ~50 ms, through Sonic */
		if (arate != cur_rate) {   /* (a new rate: direct stereo resamples gaplessly; audiomgrd drains and reopens) */
			if (ahandle == DIRECT_HANDLE && direct_change_rate(cur_rate) == 0) {
				arate = cur_rate;
			} else {
				close_stream(1);
				if (open_stream(cur_rate)) { usleep(500000); pthread_mutex_lock(&mu); continue; }
			}
			if (son) sonicDestroyStream(son), son = NULL;
		}
		if (!son) son = sonicCreateStream(cur_rate, 2), son_speed = 0;
		if (sp != son_speed) sonicSetSpeed(son, sp), son_speed = sp;
		int got = src_read(&src, in, cur_rate / 20);
		int at_end = got == 0 || (cur_end > 0 && src_ms(&src) >= cur_end);   /* (the file's end, or its part's) */
		if (got) {   /* (a chunk all pause is left out whole: the next one's audio covers its time) */
			if (fx.rate != cur_rate) fx_init(&fx, cur_rate);
			double was = fx.saved_ms;
			int kept = fx_run(&fx, in, got, fxo);
			if (kept) sonicWriteShortToStream(son, fxo, kept);
			saved_all += fx.saved_ms - was;
		} else sonicFlushStream(son);
		double mark = src_ms(&src) - cur_start;
		int avail;
		while ((avail = sonicSamplesAvailable(son)) > 0) {
			int chunk = ahandle == DIRECT_HANDLE ? cur_rate / 25 : cur_rate / 10;   /* (40 ms direct; 100 ms mixer) */
			int n = sonicReadShortFromStream(son, out, avail < chunk ? avail : chunk);
			if (n <= 0) break;
			if (g < 0.999f)
				for (int k = 0; k < 2 * n; k++) out[k] = (int16_t)lrintf(out[k] * g);
			pthread_mutex_lock(&mu);
			while (this_gen == gen && !quitting) {
				if (HELD) { pthread_cond_wait(&cv, &mu); continue; }
				if (ahandle == DIRECT_HANDLE && tl_end > 0) {
					double ahead = tl_end - now_s();
					if (ahead > 0.20) { wait_until(tl_end - 0.16); continue; }
				}
				break;
			}
			if (this_gen != gen || quitting) { pthread_mutex_unlock(&mu); break; }
			double now = now_s();
			if (tl_end < now) {   /* (the mixer ran dry: 0.3 s of silence first, for headphones that power down) */
				static int16_t wake[2 * 14400];
				int nz = cur_rate * 3 / 10;
				if (nz > 14400) nz = 14400;
				tl_end = now + (double)nz / cur_rate;
				pthread_mutex_unlock(&mu);
				a_samples(ahandle, wake, 2 * nz, NULL);
				pthread_mutex_lock(&mu);
			}
			double t0 = tl_end + delay_s, d = (double)n / cur_rate;
			double m1 = src_mark + (mark - src_mark) * (avail <= n ? 1.0 : (double)n / avail);
			seg_add(t0, t0 + d, cur, src_mark, m1);
			src_mark = m1;
			tl_end += d, handed = 1;
			pthread_mutex_unlock(&mu);
			if (!bt_on) bt_playing();
			double h0 = now_s();
			int rc = a_samples(ahandle, out, 2 * n, NULL);   /* (count is 16-bit samples across both channels, not frames) */
			if (debug) say_line("dbg %d frames rc %d %.0f ms, ahead %.2f s, %d segs", n, rc, (now_s() - h0) * 1000, tl_end - now_s(), nseg);
			/* Detect a dead stream: when audiomgrd replaces its A2DP output, writes to an existing stream block
			 * ~1.5 s and fail ("Failed to get buffer from mixer: status = 110"). After 3 consecutive failures,
			 * close the stream so the next pass opens a fresh one. */
			if (rc != 0 && (ahandle == DIRECT_HANDLE || now_s() - h0 > 1.2)) {
				if (ahandle == DIRECT_HANDLE || ++dead_calls >= 3) {
					dead_calls = 0;
					if (ahandle != DIRECT_HANDLE) say_line("err -1 The audio stalled: started again");
					close_stream(0);
					break;   /* (mu not held here, as after the loop's other break) */
				}
			} else dead_calls = 0;
			pthread_mutex_lock(&mu);
			double t = now_s();
			if (this_gen == gen && !HELD && t - last_pos_t >= 0.5) {
				last_pos_t = t, say_pos(t);
				if (saved_all - saved_said >= 1000) saved_said = saved_all, say_line("saved %.0f", saved_all);
			}
			pend_flush();
			pthread_mutex_unlock(&mu);
		}
		pthread_mutex_lock(&mu);
		if (this_gen != gen) continue;
		if (at_end) {   /* the file (or its part) is over: the next one, or the end of the book */
			double was_end = cur_end > 0 ? cur_end : src.ms;
			if (got && cur + 1 < nfiles && !strcmp(files[cur + 1].path, open_path) && fabs(files[cur + 1].start - was_end) < 100) {
				cur++, cur_start = files[cur].start, cur_end = files[cur].end;   /* (the next chapter of the same file: on) */
				src_mark = src_ms(&src) - cur_start;
				pend_add(tl_end + delay_s, "file %d %.0f", cur, (cur_end > 0 ? cur_end : src.ms) - cur_start);
				continue;
			}
			src_close(&src), open_path[0] = 0;
			if (son) sonicDestroyStream(son), son = NULL;
			if (cur + 1 < nfiles) want_file = cur + 1, want_ms = 0, my_gen = -1;
			else active = 0, pend_add(tl_end + delay_s, "end");
		}
	}
	pthread_mutex_unlock(&mu);
	return NULL;
}

/* ---- headphone buttons and the headphones: as cyberslate-tts ----------------------------------------------------- */

/* ---- the clicks: audio_shared.h part 4 ------------------------------------------------------------------------- */
#define AUDIO_SHARED_PART 4
#include "audio_shared.h"

/* ---- set-up and the commands ---------------------------------------------------------------------------------- */
#define SYM(h, v, name) \
	if (!(*(void **)&v = dlsym(h, name))) { say_line("err -1 missing %s", name); return 1; }
static int load(void) {
	void *sp = dlopen("/usr/lib/libspeexdsp.so.1", RTLD_LAZY);
	if (sp) {
		*(void **)&sp_init = dlsym(sp, "speex_resampler_init");
		*(void **)&sp_destroy = dlsym(sp, "speex_resampler_destroy");
		*(void **)&sp_proc = dlsym(sp, "speex_resampler_process_interleaved_int");
		*(void **)&sp_reset = dlsym(sp, "speex_resampler_reset_mem");
		sp_ok = sp_init && sp_destroy && sp_proc && sp_reset;
	}
	return 0;
}
static void go_to(int n, double ms, int keep_pause) {   /* (under mu) a new place: what is queued goes */
	int was_paused = paused;
	gen++, want_file = n, want_ms = ms, active = 1, npend = 0, nseg = 0, tl_end = 0;
	if (!keep_pause) paused = 0;
	if (handed) need_reset = 1, handed = 0;
	pthread_cond_broadcast(&cv);
	if (was_paused && arate) {   /* (so a call in the mixer returns; the stream is closed after it) */
		pthread_mutex_unlock(&mu);
		a_resume(ahandle);
		pthread_mutex_lock(&mu);
	}
	if (keep_pause && was_paused) pause_t = now_s();
}
/* `cyberslate-play clip SRC START_MS END_MS OUT.wav` (extract a bookmark clip, kept after its episode is
 * deleted): that stretch of SRC, whatever it is (MP3, M4A, WAV: the sources above), as a 16-bit mono WAV, at half the
 * rate when that is 32 kHz or more (speech: a minute is ~2.6 MB). Written as OUT.part, renamed when whole. No audio
 * device, no threads: nothing of the player runs. stdout: "clip N ms", or why not (exit 1) */
static void le32(unsigned char *p, uint32_t v) { p[0] = (unsigned char)v, p[1] = (unsigned char)(v >> 8), p[2] = (unsigned char)(v >> 16), p[3] = (unsigned char)(v >> 24); }
static int clip_main(const char *path, double a, double b, const char *out) {
	static Src s = {.live_fd = -1};
	char err[200] = "", tmp[1400];
	if (src_open(&s, path, err, sizeof(err))) { printf("can't open %s: %s\n", path, err); return 1; }
	if (a < 0) a = 0;
	if (s.ms > 0 && b > s.ms) b = s.ms;
	if (b - a < 1000 || src_seek(&s, a)) { printf("nothing to cut there (%.0f to %.0f s of %.0f)\n", a / 1000, b / 1000, s.ms / 1000); return 1; }
	int half = s.rate >= 32000, rate = half ? s.rate / 2 : s.rate;
	snprintf(tmp, sizeof(tmp), "%s.part", out);
	FILE *f = fopen(tmp, "wb");
	if (!f) { printf("can't write %s\n", tmp); return 1; }
	unsigned char h[44] = "RIFF....WAVEfmt ";
	fwrite(h, 1, 44, f);
	static int16_t in[8192 * 2], o[8192];
	long want = (long)((b - a) * s.rate / 1000.0), done = 0, wrote = 0;
	while (done < want) {
		int n = src_read(&s, in, want - done < 8192 ? (int)(want - done) : 8192), k = 0;
		if (n <= 0) break;
		for (int i = 0; i + half < n; i += 1 + half) {   /* (left and right as one; two frames as one at half the rate) */
			int v = in[2 * i] + in[2 * i + 1];
			if (half) v = (v + in[2 * i + 2] + in[2 * i + 3]) / 4;
			else v /= 2;
			o[k++] = (int16_t)v;
		}
		if (fwrite(o, 2, (size_t)k, f) != (size_t)k) { fclose(f), unlink(tmp); printf("can't write the clip (the disk full?)\n"); return 1; }
		wrote += k, done += n;
	}
	le32(h + 4, (uint32_t)(36 + wrote * 2));
	le32(h + 16, 16), h[20] = 1, h[21] = 0, h[22] = 1, h[23] = 0;   /* PCM, one channel */
	le32(h + 24, (uint32_t)rate), le32(h + 28, (uint32_t)rate * 2), h[32] = 2, h[33] = 0, h[34] = 16, h[35] = 0;
	memcpy(h + 36, "data", 4), le32(h + 40, (uint32_t)(wrote * 2));
	int ok = wrote > 0 && fseek(f, 0, SEEK_SET) == 0 && fwrite(h, 1, 44, f) == 44;
	ok = fclose(f) == 0 && ok;
	if (!ok || rename(tmp, out)) { unlink(tmp); printf("nothing came of it\n"); return 1; }
	printf("clip %ld ms, %d Hz, %ld KB\n", wrote * 1000 / rate, rate, (wrote * 2 + 44) / 1024);
	return 0;
}
int main(int argc, char **argv) {
	if (argc == 6 && !strcmp(argv[1], "clip")) return clip_main(argv[2], atof(argv[3]), atof(argv[4]), argv[5]);
	prctl(PR_SET_PDEATHSIG, SIGTERM);   /* (dies with the app) */
	signal(SIGPIPE, SIG_IGN);
	term_init();   /* (SIGTERM, SIGINT: the command loop ends, the streams closed: audio_shared.h) */
	debug = getenv("PLAY_DEBUG") != NULL;
	no_direct = getenv("CYBERSLATE_NO_DIRECT_A2DP") != NULL;
	if (load()) return 1;
	pthread_t tp, to;
	pthread_create(&tp, NULL, play_main, NULL);
	pthread_create(&to, NULL, out_main, NULL);
	click_start();
	say_line("ready");
	static char line[8192];
	size_t have = 0;
	for (;;) {
		ssize_t r = cmd_read(line + have, sizeof(line) - 1 - have);
		if (r <= 0) break;   /* (EOF: the app is gone) */
		have += (size_t)r;
		line[have] = 0;
		char *nl;
		while ((nl = memchr(line, '\n', have))) {
			*nl = 0;
			char *c = line;
			pthread_mutex_lock(&mu);
			double st = 0, en = 0;
			int off = 0;
			if (!strncmp(c, "add ", 4) || (!strncmp(c, "part ", 5) && sscanf(c + 5, "%lf %lf %n", &st, &en, &off) == 2 && off)) {
				if (nfiles == cap_files) cap_files = cap_files ? cap_files * 2 : 32, files = realloc(files, sizeof(Ent) * (size_t)cap_files);
				files[nfiles++] = (Ent){strdup(c[0] == 'a' ? c + 4 : c + 5 + off), st, en};
			} else if (!strncmp(c, "go ", 3)) {
				int n = 0;
				double ms = 0;
				sscanf(c + 3, "%d %lf", &n, &ms);
				go_to(n, ms, 1);
			} else if (!strcmp(c, "pause")) {
				int r2 = hold_change(&paused, 1);
				say_pos(pause_t);
				pthread_mutex_unlock(&mu);
				if (r2 > 0 && arate) a_pause(ahandle);
				bt_stopped();
				pthread_mutex_lock(&mu);
			} else if (!strcmp(c, "resume")) {
				int go = paused && !noout && arate;
				pthread_mutex_unlock(&mu);
				if (go) a_resume(ahandle);   /* (the stream first, then the play thread) */
				pthread_mutex_lock(&mu);
				hold_change(&paused, 0);
				pthread_cond_broadcast(&cv);
			} else if (!strncmp(c, "rate ", 5)) {
				float f = (float)atof(c + 5);
				speed = f < 0.5f ? 0.5f : f > 4 ? 4 : f;
			} else if (!strncmp(c, "gain ", 5)) {
				float f = (float)atof(c + 5);
				gain = f < 0 ? 0 : f > 1 ? 1 : f;
			} else if (!strncmp(c, "smart ", 6)) {
				fx_smart = atoi(c + 6) != 0;
			} else if (!strncmp(c, "boost ", 6)) {
				fx_boost = atoi(c + 6) != 0;
			} else if (!strncmp(c, "click ", 6)) {
				click_ask(c + 6);
			} else if (!strncmp(c, "route ", 6)) {
				const char *v = c + 6;
				uint32_t r = !strcmp(v, "1") ? 1u : !strcmp(v, "2") ? 2u : !strcmp(v, "both") ? 3u : 0u;
				pthread_mutex_unlock(&mu);
				pthread_mutex_lock(&pcm_tx_mu);
				pcm_route = r;
				if (pcm_fd >= 0) direct_send_cmd_locked(PCM_CMD_ROUTE, &r, sizeof(r));
				pthread_mutex_unlock(&pcm_tx_mu);
				pthread_mutex_lock(&mu);
			} else if (!strcmp(c, "stop")) {
				go_to(-1, 0, 0);
				active = 0, want_file = -1;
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
	quitting = 1, gen++;
	pthread_cond_broadcast(&cv);
	pthread_mutex_unlock(&mu);
	streams_end();   /* (audiomgrd keeps the stream of a program that just exits: audio_shared.h) */
	bt_stopped();
	_exit(0);
}
