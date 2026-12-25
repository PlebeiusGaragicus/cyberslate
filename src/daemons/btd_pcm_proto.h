/*
 * btd_pcm_proto.h — shared 48 kHz stereo PCM UNIX socket protocol & client helpers for /var/run/cyberslate/a2dp.pcm.
 *
 * Used by btd_pcm.h (cyberslate-tts, cyberslate-noise, cyberslate-tone), cyberslate_play.c, and the shell's os_click()
 * (src/shell/os.c). Zero stdio data symbols (no stdout/stderr/stdin).
 */
#ifndef BTD_PCM_PROTO_H
#define BTD_PCM_PROTO_H

#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <sys/un.h>
#include <unistd.h>

#ifndef MSG_NOSIGNAL
#define MSG_NOSIGNAL 0
#endif

#define BTD_PCM_SOCK     "/var/run/cyberslate/a2dp.pcm"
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

static inline const char *btd_pcm_path(void) {
	const char *p = getenv("CYBERSLATE_BTD_PCM");
	return (p && p[0]) ? p : BTD_PCM_SOCK;
}

static inline int btd_pcm_dial(int sndbuf, int snd_ms, int rcv_ms) {
#ifdef SOCK_CLOEXEC
	int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
#else
	int fd = socket(AF_UNIX, SOCK_STREAM, 0);
	if (fd >= 0) fcntl(fd, F_SETFD, FD_CLOEXEC);
#endif
	if (fd < 0) return -1;
	if (sndbuf > 0) setsockopt(fd, SOL_SOCKET, SO_SNDBUF, &sndbuf, sizeof(sndbuf));
	if (snd_ms > 0) {
		struct timeval tv = {snd_ms / 1000, (snd_ms % 1000) * 1000};
		setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
	}
	if (rcv_ms > 0) {
		struct timeval tv = {rcv_ms / 1000, (rcv_ms % 1000) * 1000};
		setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
	}
	struct sockaddr_un sa;
	memset(&sa, 0, sizeof(sa));
	sa.sun_family = AF_UNIX;
	snprintf(sa.sun_path, sizeof(sa.sun_path), "%s", btd_pcm_path());
	if (connect(fd, (struct sockaddr *)&sa, sizeof(sa)) < 0) {
		close(fd);
		return -1;
	}
	return fd;
}

static inline int btd_pcm_send_all(int fd, const void *buf, size_t len) {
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

static inline int btd_pcm_send_cmd(int fd, uint32_t cmd, const void *data, uint32_t len) {
	btd_pcm_hdr_t h = {cmd, len};
	if (btd_pcm_send_all(fd, &h, sizeof(h)) < 0) return -1;
	if (len > 0 && btd_pcm_send_all(fd, data, len) < 0) return -1;
	return 0;
}

#endif /* BTD_PCM_PROTO_H */
