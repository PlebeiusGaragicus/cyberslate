/*
 * net.h — TCP, TLS (BearSSL, with the Kindle's own CA bundle) and HTTP POST (or GET) with a
 * streamed response (an LLM endpoint's server-sent events). Blocking, with timeouts:
 * run it in a child process, never in the UI loop.
 */
#ifndef KAPPS_NET_H
#define KAPPS_NET_H
#include <stddef.h>

/* loads the trust anchors once (KAPPS_CA_FILE, else /etc/ssl/certs/ca-certificates.crt) */
int net_ca_load(void);

#include <signal.h>
/* set from a signal handler (no SA_RESTART): the read or write it interrupts fails, as a timeout would. A relay that
 * keeps sending pings never times out a read: Mints' fetch sets it from SIGALRM, a hard limit a relay (2026-11-13) */
extern volatile sig_atomic_t net_abort;
/* 1: every connection made from here on goes only to an address of the public internet: not this machine, a private
 * network (10/8, 172.16/12, 192.168/16, fc00::/7), a link's own, a carrier's or a VPN's inside (100.64/10). Checked on
 * the address connected to, so a name that resolves inwards, or a redirect there, is refused too. For what fetches an
 * address a model chose (pyapp.c's https-once, "public") */
extern int net_public_only;
typedef struct Conn Ws;
/* ws:// or wss:// URL; timeout_ms for connecting and for each read. NULL + err on failure */
int net_url_host(const char *url, char *host, size_t n);   /* the host a request to URL connects to (as http_open and
							     * ws_open split it): what a login's or a key's host is checked against; -1: none */
Ws *ws_open(const char *url, int timeout_ms, char *err, size_t errn);
int ws_send_text(Ws *w, const char *s, size_t n);
/* next text message (pings answered, close → -1). *msg is owned by w until the next call.
 * 0 = got one, 1 = timed out (timeout_ms), -1 = closed or an error */
int ws_recv(Ws *w, char **msg, size_t *len, int timeout_ms);
void ws_close(Ws *w);
/* ws_recv, but back with 2 after a control frame (a ping answered) between messages: a caller polling with
 * ws_ready never waits in it for a message that isn't coming */
int ws_recv_once(Ws *w, char **msg, size_t *len, int timeout_ms);
/* something to read (or decrypted already): 1; 0 nothing within TIMEOUT_MS; -1 an error. ws_fd: its socket */
int ws_ready(Ws *w, int timeout_ms);
int ws_fd(const Ws *w);

typedef struct Http Http;
/* POST BODY (JSON) to an http:// or https:// URL. HEADERS: extra "Name: value\r\n" lines (or NULL).
 * NULL + err on failure; else *status = the HTTP status and the body is read with http_read */
Http *http_post(const char *url, const char *headers, const char *body, size_t n, int timeout_ms, int *status,
		char *err, size_t errn);
/* any METHOD (BODY NULL: none; its type JSON unless HEADERS have a Content-Type), the same way */
Http *http_open(const char *method, const char *url, const char *headers, const char *body, size_t n, int timeout_ms,
		int *status, char *err, size_t errn);
/* a response header's value (case-insensitive NAME): 1 = found */
int http_header(const Http *h, const char *name, char *out, size_t n);
/* GET (no body), the same way */
Http *http_get(const char *url, const char *headers, int timeout_ms, int *status, char *err, size_t errn);
/* the next bytes of the body (chunked transfer undone): > 0, 0 = the end, -1 = an error or a timeout */
int http_read(Http *h, char *buf, size_t n);
int http_timed_out(const Http *h);
void http_close(Http *h);

#endif
