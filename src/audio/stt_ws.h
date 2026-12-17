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
#define STT_WS_CONT   4u
#define STT_WS_CLOSE  8u
#define STT_WS_PING   16u
#define STT_WS_PONG   32u

typedef struct {
	void *curl;
	void *hdrs;
	int fd;
	unsigned seq;
	size_t sent;
	double fail_at;
	double ping_at;
	double out_since;   /* when bytes first waited unacknowledged in the socket's send queue (0: none wait) */
	long http;          /* the HTTP status a refused open got (0: none, the link never answered) */
	char *rbuf;
	size_t rlen;
	size_t rcap;
	int rready;
	int in_text;
} SttWs;

/* Resolve TRANSCRIBE_WS_URL (or derive from TRANSCRIBE_URL) and ABVStudio API key from CYBERSLATE_SECRETS.
 * Returns 0 on success, -1 if no API key is configured. */
int stt_ws_config(char *ws_url, size_t un, char *api_key, size_t kn);

/* Dynamically load libcurl WebSocket symbols. Returns 0 on success, -1 if unavailable. */
int stt_ws_load(void);

/* Close an active WebSocket connection and reset session fields (frees rbuf). */
void stt_ws_close(SttWs *w);

/* Open a WebSocket connection to WS_URL with Bearer API_KEY (2 s backoff after failure, 90 s after a refused key).
 * Optional ABORT_FLAG interrupts the handshake quickly if non-zero. Returns 0 on success, -1 on failure: w->http then
 * holds the status of a server that answered and refused (not a streaming one, a bad key), 0 when none answered. */
int stt_ws_open_ex(SttWs *w, const char *ws_url, const char *api_key, const char *user_agent,
		   const volatile sig_atomic_t *abort_flag);
int stt_ws_open(SttWs *w, const char *ws_url, const char *api_key, const char *user_agent);

/* Send a complete WebSocket frame (STT_WS_TEXT or STT_WS_BINARY). Returns 0 on success, -1 on error/abort, and when
 * the socket takes no more and the link has stalled (stt_ws_stalled). */
int stt_ws_send(SttWs *w, const void *buf, size_t n, unsigned flags, const volatile sig_atomic_t *abort_flag);

/* A Wi-Fi link that stops passing packets leaves the socket open: sends go on filling the kernel's queue and nothing
 * says so until TCP gives up, minutes later. This does: 1 when bytes have waited in the send queue for SECS and no TCP
 * acknowledgement has come in that time; 0 otherwise (a server that is only slow acknowledges what it is sent), and
 * always where the kernel can't be asked. The caller closes the socket and opens another. */
#define STT_WS_STALL_S 4.0
int stt_ws_stalled(SttWs *w, double secs);

/* Receive one complete WebSocket text frame into w->rbuf (growable up to 2 MiB; timeout_ms == 0 is non-blocking).
 * Returns 1 if a complete NUL-terminated frame is ready in w->rbuf (length w->rlen), 0 if none ready, -1 on error. */
int stt_ws_recv_dyn(SttWs *w, int timeout_ms, const volatile sig_atomic_t *abort_flag);

/* Receive one complete WebSocket text frame copied into OUT (truncating at ON-1).
 * Returns 1 if a frame was copied into OUT, 0 if none ready, -1 on close/error. */
int stt_ws_recv(SttWs *w, int timeout_ms, char *out, size_t on, const volatile sig_atomic_t *abort_flag);

/* Parse a JSON frame from /v1/audio/transcriptions/stream into type ("partial"|"final"|"error"|...), text, seq.
 * Handles arbitrarily large frames (e.g. final frames containing a "sentences" array). */
void stt_ws_parse(const char *msg, char *typ, size_t tn, char *txt, size_t xn, unsigned *seq_out);

/* Extended parse: returns heap-allocated text (caller frees; NULL if absent/empty) and sets *has_sentences_out = 1
 * when the frame carries a non-empty "sentences" array. */
char *stt_ws_parse_ex(const char *msg, char *typ, size_t tn, unsigned *seq_out, int *has_sentences_out);

/* Parse optional "locked" (confirmed) and "tail" (provisional) fields from a WS partial JSON frame.
 * Returns 1 if either field was present in JSON (caller frees non-NULL *locked_out and *tail_out), 0 otherwise. */
int stt_ws_parse_split(const char *msg, char **locked_out, char **tail_out);
