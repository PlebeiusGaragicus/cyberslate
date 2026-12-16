/*
 * btd_pcm.h — shared direct 48 kHz stereo PCM client for /var/run/cyberslate/a2dp.pcm (cyberslate-btd)
 * with automatic fallback to libaudioClient.so.1 (audiomgrd) when on the legacy BT stack.
 *
 * Used by cyberslate-tts (Joanna & Salli offline TTS + Studio), cyberslate-noise, and cyberslate-tone.
 * Zero stdio data symbols (no stdout/stderr/stdin).
 */
#ifndef BTD_PCM_H
#define BTD_PCM_H

#include <dlfcn.h>
#include <errno.h>
#include <pthread.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

#define BTD_PCM_SOCK     "/var/run/cyberslate/a2dp.pcm"
#define BTD_CTL_SOCK     "/var/run/cyberslate/btd.sock"
#define BTD_PCM_HANDLE   0x52535432
#define BTD_CLICK_HANDLE 0x5253434b
#define BTD_OUT_RATE     48000

enum {
	BTD_PCM_CMD_PCM   = 1,
	BTD_PCM_CMD_FLUSH = 2,
	BTD_PCM_CMD_PAUSE = 3,
	BTD_PCM_CMD_DRAIN = 4,
	BTD_PCM_CMD_CLICK = 5,
	BTD_PCM_CMD_ROUTE = 6,
};
typedef struct { uint32_t cmd, len; } btd_pcm_hdr_t;

static int (*btd_lib_init)(int *, int *);
static int (*btd_lib_samples)(int, const void *, int, void *);
static int (*btd_lib_pause)(int);
static int (*btd_lib_resume)(int);
static int (*btd_lib_flush)(int);
static int (*btd_lib_drain)(int);
static int (*btd_lib_destroy)(int *, void *, void *, void *);
static int btd_lib_loaded;

static pthread_mutex_t btd_pcm_mu = PTHREAD_MUTEX_INITIALIZER;
static volatile int btd_pcm_fd = -1;
static int btd_pcm_ch = 2, btd_pcm_rate = BTD_OUT_RATE;
static uint32_t btd_pcm_route = 0;   /* 0=default, 1=slot1, 2=slot2, 3=both */
static double btd_rs_pos = 0.0;
static int16_t btd_rs_prev[2];

static int btd_pcm_send_all(int fd, const void *buf, size_t len) {
	const uint8_t *p = (const uint8_t *)buf;
	while (len > 0) {
		ssize_t w = send(fd, p, len, MSG_NOSIGNAL);
		if (w <= 0) {
			if (w < 0 && errno == EINTR) continue;
			return -1;
		}
		p += w;
		len -= (size_t)w;
	}
	return 0;
}

static void btd_pcm_close_locked(void) {
	if (btd_pcm_fd >= 0) {
		close(btd_pcm_fd);
		btd_pcm_fd = -1;
	}
}

static int btd_pcm_send_cmd_locked(uint32_t cmd, const void *data, uint32_t len) {
	if (btd_pcm_fd < 0) return -1;
	btd_pcm_hdr_t h = {cmd, len};
	if (btd_pcm_send_all(btd_pcm_fd, &h, sizeof(h)) < 0 ||
	    (len > 0 && btd_pcm_send_all(btd_pcm_fd, data, len) < 0)) {
		btd_pcm_close_locked();
		return -1;
	}
	return 0;
}

static int btd_pcm_connect_locked(void) {
	if (btd_pcm_fd >= 0) return 0;
	if (getenv("CYBERSLATE_NO_DIRECT_A2DP")) return -1;
	if (access(BTD_PCM_SOCK, R_OK | W_OK) != 0) return -1;
	int fd = socket(AF_UNIX, SOCK_STREAM, 0);
	if (fd < 0) return -1;
	struct sockaddr_un sa;
	memset(&sa, 0, sizeof(sa));
	sa.sun_family = AF_UNIX;
	snprintf(sa.sun_path, sizeof(sa.sun_path), "%s", BTD_PCM_SOCK);
	if (connect(fd, (struct sockaddr *)&sa, sizeof(sa)) < 0) {
		close(fd);
		return -1;
	}
	int sb = 65536;
	setsockopt(fd, SOL_SOCKET, SO_SNDBUF, &sb, sizeof(sb));
	btd_pcm_fd = fd;
	if (btd_pcm_route) {
		uint32_t r = btd_pcm_route;
		btd_pcm_send_cmd_locked(BTD_PCM_CMD_ROUTE, &r, sizeof(r));
	}
	return 0;
}

/* Resample mono or stereo 16-bit PCM at src_rate to 48 kHz stereo with -1 dB headroom (29204/32768) */
static int btd_pcm_push_locked(uint32_t cmd, const int16_t *in, int nframes, int ch, int src_rate,
			       double *posp, int16_t prev[2]) {
	static int16_t out[2 * 4096];
	static int16_t ck_out[2 * 16384];
	int is_click = (cmd == BTD_PCM_CMD_CLICK);
	int16_t *dst = is_click ? ck_out : out;
	int cap = is_click ? 16384 : 4096;
	if (nframes <= 0 || src_rate <= 0) return 0;

	if (src_rate == BTD_OUT_RATE && ch == 2) {
		int off = 0;
		while (off < nframes) {
			int k = nframes - off < cap ? nframes - off : cap;
			for (int i = 0; i < 2 * k; i++)
				dst[i] = (int16_t)(((int32_t)in[2 * off + i] * 29204 + 16384) >> 15);
			if (btd_pcm_send_cmd_locked(cmd, dst, (uint32_t)k * 4u) < 0) return -1;
			off += k;
		}
		return 0;
	}

	double step = (double)src_rate / (double)BTD_OUT_RATE;
	double pos = *posp;
	int oc = 0;
	while (pos < (double)nframes) {
		int idx = (int)pos;
		double frac = pos - (double)idx;
		int16_t l0, r0, l1, r1;
		if (idx < 0) {
			l0 = prev[0]; r0 = prev[1];
			l1 = in[0];   r1 = ch == 2 ? in[1] : in[0];
		} else {
			l0 = ch == 2 ? in[2 * idx] : in[idx];
			r0 = ch == 2 ? in[2 * idx + 1] : in[idx];
			int nx = idx + 1 < nframes ? idx + 1 : idx;
			l1 = ch == 2 ? in[2 * nx] : in[nx];
			r1 = ch == 2 ? in[2 * nx + 1] : in[nx];
		}
		int32_t lv = (int32_t)(l0 + (l1 - l0) * frac);
		int32_t rv = (int32_t)(r0 + (r1 - r0) * frac);
		dst[2 * oc]     = (int16_t)((lv * 29204 + 16384) >> 15);
		dst[2 * oc + 1] = (int16_t)((rv * 29204 + 16384) >> 15);
		oc++;
		pos += step;
		if (oc == cap) {
			if (btd_pcm_send_cmd_locked(cmd, dst, (uint32_t)oc * 4u) < 0) return -1;
			oc = 0;
			if (is_click) break;
		}
	}
	if (oc > 0 && btd_pcm_send_cmd_locked(cmd, dst, (uint32_t)oc * 4u) < 0) return -1;
	prev[0] = ch == 2 ? in[2 * (nframes - 1)] : in[nframes - 1];
	prev[1] = ch == 2 ? in[2 * (nframes - 1) + 1] : in[nframes - 1];
	*posp = pos - (double)nframes;
	return 0;
}

static int btd_pcm_load_audio(void) {
	void *a = dlopen("/usr/lib/libaudioClient.so.1", RTLD_LAZY);
	if (a) {
		*(void **)&btd_lib_init    = dlsym(a, "audio_initializeStream");
		*(void **)&btd_lib_samples = dlsym(a, "audio_playWaveSamples");
		*(void **)&btd_lib_pause   = dlsym(a, "audio_pauseStream");
		*(void **)&btd_lib_resume  = dlsym(a, "audio_resumeStream");
		*(void **)&btd_lib_flush   = dlsym(a, "audio_flushStream");
		*(void **)&btd_lib_drain   = dlsym(a, "audio_drainStream");
		*(void **)&btd_lib_destroy = dlsym(a, "audio_destroyStream");
		btd_lib_loaded = btd_lib_init && btd_lib_samples && btd_lib_pause &&
				 btd_lib_resume && btd_lib_flush && btd_lib_drain && btd_lib_destroy;
	}
	if (access(BTD_PCM_SOCK, R_OK | W_OK) == 0 || access(BTD_CTL_SOCK, R_OK | W_OK) == 0)
		return 0;
	return btd_lib_loaded ? 0 : -1;
}

static void btd_pcm_set_route(uint32_t mask) {
	pthread_mutex_lock(&btd_pcm_mu);
	btd_pcm_route = mask & 3u;
	if (btd_pcm_fd >= 0) {
		uint32_t r = btd_pcm_route;
		btd_pcm_send_cmd_locked(BTD_PCM_CMD_ROUTE, &r, sizeof(r));
	}
	pthread_mutex_unlock(&btd_pcm_mu);
}

static int a_init(int *h, int *cfg) {
	int ch = cfg[0] == 1 ? 1 : 2;
	int rate = cfg[2] > 0 ? cfg[2] : BTD_OUT_RATE;
	pthread_mutex_lock(&btd_pcm_mu);
	int direct = btd_pcm_connect_locked() == 0;
	if (direct) {
		if (ch == 2 && rate == 44100 && btd_pcm_ch && *h == 0 && btd_pcm_fd >= 0) {
			/* Distinguishing click stream (44100 stereo) when main stream is mono (TTS) or already open */
		}
		if (btd_pcm_ch != ch || btd_pcm_rate != rate) {
			btd_rs_pos = 0.0;
			btd_rs_prev[0] = btd_rs_prev[1] = 0;
		}
		btd_pcm_ch = ch;
		btd_pcm_rate = rate;
	}
	pthread_mutex_unlock(&btd_pcm_mu);
	if (direct) {
		*h = BTD_PCM_HANDLE;
		return 0;
	}
	if (access(BTD_CTL_SOCK, R_OK | W_OK) == 0) return -1;
	if (!btd_lib_loaded) return -1;
	return btd_lib_init(h, cfg);
}

static int a_init_click(int *h, int *cfg) {
	pthread_mutex_lock(&btd_pcm_mu);
	int direct = btd_pcm_connect_locked() == 0;
	pthread_mutex_unlock(&btd_pcm_mu);
	if (direct) { *h = BTD_CLICK_HANDLE; return 0; }
	if (access(BTD_CTL_SOCK, R_OK | W_OK) == 0) return -1;
	if (!btd_lib_loaded) return -1;
	return btd_lib_init(h, cfg);
}

static int a_samples(int h, const void *buf, int nsamples, void *ud) {
	if (h == BTD_PCM_HANDLE) {
		pthread_mutex_lock(&btd_pcm_mu);
		int rc = -1;
		if (btd_pcm_connect_locked() == 0) {
			int nframes = btd_pcm_ch == 2 ? nsamples / 2 : nsamples;
			rc = btd_pcm_push_locked(BTD_PCM_CMD_PCM, (const int16_t *)buf, nframes,
						 btd_pcm_ch, btd_pcm_rate, &btd_rs_pos, btd_rs_prev);
		}
		pthread_mutex_unlock(&btd_pcm_mu);
		return rc;
	}
	if (h == BTD_CLICK_HANDLE) {
		pthread_mutex_lock(&btd_pcm_mu);
		int rc = -1;
		if (btd_pcm_connect_locked() == 0) {
			double pos = 0.0;
			int16_t prev[2] = {0, 0};
			rc = btd_pcm_push_locked(BTD_PCM_CMD_CLICK, (const int16_t *)buf, nsamples / 2,
						 2, 44100, &pos, prev);
		}
		pthread_mutex_unlock(&btd_pcm_mu);
		return rc;
	}
	if (!btd_lib_loaded) return -1;
	return btd_lib_samples(h, buf, nsamples, ud);
}

static int a_pause(int h) {
	if (h == BTD_PCM_HANDLE) {
		pthread_mutex_lock(&btd_pcm_mu);
		int rc = btd_pcm_fd >= 0 ? btd_pcm_send_cmd_locked(BTD_PCM_CMD_PAUSE, NULL, 0) : 0;
		btd_rs_pos = 0.0;
		btd_rs_prev[0] = btd_rs_prev[1] = 0;
		pthread_mutex_unlock(&btd_pcm_mu);
		return rc;
	}
	if (h == BTD_CLICK_HANDLE) return 0;
	return btd_lib_loaded ? btd_lib_pause(h) : 0;
}

static int a_resume(int h) {
	if (h == BTD_PCM_HANDLE || h == BTD_CLICK_HANDLE) return 0;
	return btd_lib_loaded ? btd_lib_resume(h) : 0;
}

static inline int a_flush(int h) {
	if (h == BTD_PCM_HANDLE) {
		pthread_mutex_lock(&btd_pcm_mu);
		int rc = btd_pcm_fd >= 0 ? btd_pcm_send_cmd_locked(BTD_PCM_CMD_FLUSH, NULL, 0) : 0;
		btd_rs_pos = 0.0;
		btd_rs_prev[0] = btd_rs_prev[1] = 0;
		pthread_mutex_unlock(&btd_pcm_mu);
		return rc;
	}
	if (h == BTD_CLICK_HANDLE) return 0;
	return btd_lib_loaded ? btd_lib_flush(h) : 0;
}

static int a_drain(int h) {
	if (h == BTD_PCM_HANDLE) {
		pthread_mutex_lock(&btd_pcm_mu);
		int rc = 0;
		if (btd_pcm_fd >= 0) {
			rc = btd_pcm_send_cmd_locked(BTD_PCM_CMD_DRAIN, NULL, 0);
			if (rc == 0) {
				uint8_t ack = 0;
				ssize_t r;
				do { r = recv(btd_pcm_fd, &ack, 1, 0); } while (r < 0 && errno == EINTR);
				if (r <= 0) btd_pcm_close_locked(), rc = -1;
			}
		}
		pthread_mutex_unlock(&btd_pcm_mu);
		return rc;
	}
	if (h == BTD_CLICK_HANDLE) return 0;
	return btd_lib_loaded ? btd_lib_drain(h) : 0;
}

static int a_destroy(int *h, void *a, void *b, void *c) {
	if (!h || !*h) return 0;
	if (*h == BTD_PCM_HANDLE) {
		int fd = btd_pcm_fd;
		if (fd >= 0) shutdown(fd, SHUT_RDWR);
		pthread_mutex_lock(&btd_pcm_mu);
		btd_pcm_close_locked();
		btd_rs_pos = 0.0;
		btd_rs_prev[0] = btd_rs_prev[1] = 0;
		pthread_mutex_unlock(&btd_pcm_mu);
		*h = 0;
		return 0;
	}
	if (*h == BTD_CLICK_HANDLE) { *h = 0; return 0; }
	if (!btd_lib_loaded) { *h = 0; return 0; }
	return btd_lib_destroy(h, a, b, c);
}

#endif /* BTD_PCM_H */
