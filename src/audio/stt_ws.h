/*
 * stt_ws.h — shared ABVStudio streaming transcription WebSocket client (/v1/audio/transcriptions/stream).
 *
 * Uses dlopen("libcurl.so.4") with zero stdio data symbols (required by glibc 2.20 audio helpers).
 * Shared by cyberslate-call (voice calls) and cyberslate-mic (live Journal streaming).
 */
#pragma once
#include <signal.h>
#include <stddef.h>
#include <stdint.h>

#define STT_WS_TEXT   1u
#define STT_WS_BINARY 2u
#define STT_WS_CLOSE  8u

typedef struct {
	void *curl;
	void *hdrs;
	int fd;
	unsigned seq;
	size_t sent;
	double fail_at;
	double ping_at;
	char rbuf[8192];
	size_t rlen;
} SttWs;

/* Resolve TRANSCRIBE_WS_URL (or derive from TRANSCRIBE_URL) and ABVStudio API key from CYBERSLATE_SECRETS.
 * Returns 0 on success, -1 if no API key is configured. */
int stt_ws_config(char *ws_url, size_t un, char *api_key, size_t kn);

/* Dynamically load libcurl WebSocket symbols. Returns 0 on success, -1 if unavailable. */
int stt_ws_load(void);

/* Close an active WebSocket connection and reset session fields. */
void stt_ws_close(SttWs *w);

/* Open a WebSocket connection to WS_URL with Bearer API_KEY (4 s backoff after failure).
 * Returns 0 on success, -1 on failure. */
int stt_ws_open(SttWs *w, const char *ws_url, const char *api_key, const char *user_agent);

/* Send a complete WebSocket frame (STT_WS_TEXT or STT_WS_BINARY). Returns 0 on success, -1 on error/abort. */
int stt_ws_send(SttWs *w, const void *buf, size_t n, unsigned flags, const volatile sig_atomic_t *abort_flag);

/* Receive one complete WebSocket text frame (timeout_ms == 0 is non-blocking).
 * Returns 1 if a frame was copied into OUT, 0 if none ready, -1 on close/error. */
int stt_ws_recv(SttWs *w, int timeout_ms, char *out, size_t on, const volatile sig_atomic_t *abort_flag);

/* Parse a JSON frame from /v1/audio/transcriptions/stream into type ("partial"|"final"|"error"|...), text, seq. */
void stt_ws_parse(const char *msg, char *typ, size_t tn, char *txt, size_t xn, unsigned *seq_out);
