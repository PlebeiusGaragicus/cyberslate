/*
 * httpd.h — a tiny HTTP server for helper processes (abook_serve.c, webconfig.c, etc.).
 * Serves one connection at a time with Connection: close and a per-server read timeout.
 * The port is opened in the firewall while it runs and closed at the end; the child ends with its parent
 * (PDEATHSIG), on SIGTERM or SIGINT (accept and read return: no SA_RESTART).
 *
 *   int s = httpd_listen(port, err, n);     (-1: ERR) — the firewall hole, the signals
 *   httpd_loop(s, serve, port, idle_s);      until a signal or httpd_done; then the hole closed
 *   in SERVE(fd): HttpReq q; if (httpd_read(fd, &q, max_body) == 0) …q.method, q.path, q.query, q.body…
 */
#ifndef CYBERSLATE_HTTPD_H
#define CYBERSLATE_HTTPD_H
#include <signal.h>
#include <stddef.h>

typedef struct {
	char method[8], path[2048], query[2048], host[256];
	char *head;          /* the request's header lines (NUL-terminated) */
	char *body;          /* what came after them (NUL-terminated; ≤ the MAX_BODY asked for, read whole for a POST) */
	size_t nbody;
	long long length;    /* Content-Length, -1 if none */
} HttpReq;

extern volatile sig_atomic_t httpd_done;   /* (set it to end the loop after this request) */
int httpd_listen(int port, char *err, size_t n);
void httpd_loop(int s, void (*serve)(int fd), int port, int idle_s);   /* IDLE_S: a read's timeout (one connection at
									       a time: a browser's idle extra connection holds the next request that long) */
int httpd_read(int fd, HttpReq *q, size_t max_body);   /* 0: a request; -1: none (closed, too big, malformed) */
/* the same, but a POST's body is never read here: BODY is what came with the header lines, the rest is the handler's to
 * read from FD (an upload of any size, a chunked body: localsend_serve.c) */
int httpd_read_head(int fd, HttpReq *q);
void httpd_reply(int fd, int code, const char *type, const char *body, size_t n);
void httpd_text(int fd, int code, const char *s);
/* httpd_reply with CORS and Chrome Private Network Access headers so web pages can POST to the device.
 * CODE 204 with no body answers an OPTIONS preflight. */
void httpd_reply_cors(int fd, int code, const char *type, const char *body, size_t n);
void httpd_redirect(int fd, const char *to);   /* 303 See Other */
int httpd_url_decode(char *s);                 /* in place, '+' as a space too if FORM; 0 if malformed */
int httpd_form(char *body, const char *key, char *out, size_t n);   /* a urlencoded field's value: 1 if there */
void httpd_firewall(int port, int open);
/* S as HTML text or an attribute's value (< > & " ' as entities), appended to a json_put buffer */
void httpd_html_put(char **o, size_t *ol, size_t *oc, const char *s);
/* httpd_loop, but SERVE runs in a child that is nobody (setuid, no new privileges; only S and the way back open);
 * this process stays root and answers the child's httpd_priv_call with PRIV (REQ NUL-terminated; it must check REQ
 * itself: the child isn't trusted), the length of OUT. Until a signal or the child ends; then the hole closed. */
void httpd_loop_privsep(int s, void (*serve)(int fd), int port, int idle_s,
			size_t (*priv)(char *req, size_t n, char *out, size_t on));
size_t httpd_priv_call(const char *req, size_t n, char *out, size_t on);   /* from SERVE: answer length (0: none) */
/* drop this process to nobody permanently: setgroups, setgid, setuid (setuid(0) must fail after), no new privileges,
 * not dumpable. 0: done (or never root: the Mac). Call before reading untrusted network input. */
int priv_drop(void);
#endif
