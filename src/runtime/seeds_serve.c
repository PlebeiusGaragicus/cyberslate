/*
 * seeds_serve.c — nobody-privileged LAN upload page for watch-only Bitcoin xpubs:
 *
 *   cyberslate seeds-serve PORT TOKEN
 *
 * Runs as a child while WatchXpubScreen is open. A phone on the same Wi-Fi scans the QR containing
 * the per-session 128-bit TOKEN, pastes an xpub/zpub/tpub/vpub and a custom label, and POSTs to
 * /TOKEN/watch. HTTP parsing runs as `nobody` (`httpd_loop_privsep`); the parent side re-validates
 * both fields and routes JSON directly over stdin/stdout pipe (`CYBERSLATE_SEEDS_SERVE_PIPE=1`) to the
 * persistent `cyberslate-vault` daemon's `seeds_watch_add` command (zero shell interpolation).
 *
 *   GET  /TOKEN/        HTML form (label + xpub)
 *   POST /TOKEN/watch   200 "Watching it..." on ok, 400 with error on refusal
 *   anything else       404
 *
 * Stdout lines to parent (`pyapp.c`):
 *   ready PORT | watch {JSON} | watched ID | refused WHY
 */
#define _GNU_SOURCE
#include "vault.h"

#include <errno.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "httpd.h"
#include "json.h"

static const char *sv_token;

static void say(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
static void say(const char *fmt, ...) {
	va_list ap;
	va_start(ap, fmt);
	vprintf(fmt, ap);
	va_end(ap);
	putchar('\n');
	fflush(stdout);
}

static char *pg_buf;
static size_t pg_len, pg_cap;
static void put(const char *s) { json_put(&pg_buf, &pg_len, &pg_cap, s, strlen(s)); }
static void esc(const char *s) {
	for (; s && *s; s++) {
		const char *e = *s == '<' ? "&lt;" : *s == '>' ? "&gt;" : *s == '&' ? "&amp;" : *s == '"' ? "&quot;" : NULL;
		if (e) put(e);
		else json_put(&pg_buf, &pg_len, &pg_cap, s, 1);
	}
}

static void page(int fd, int code, const char *msg, int form) {
	pg_len = 0;
	put("<!doctype html><html><head><meta charset=utf-8><meta name=viewport content='width=device-width,initial-scale=1'>"
	    "<title>Watch an xpub</title><style>body{font:17px -apple-system,system-ui,sans-serif;margin:0 auto;max-width:34em;"
	    "padding:18px;color:#111}h1{font-size:1.5em}input,textarea{width:100%;box-sizing:border-box;font:15px ui-monospace,"
	    "monospace;padding:10px;border:2px solid #111;border-radius:10px;margin:6px 0 14px}textarea{height:8em}"
	    "button{font:600 1.1em -apple-system,system-ui;padding:14px;width:100%;border:0;border-radius:12px;background:#111;"
	    "color:#fff}.muted{color:#666}.ok{font-size:1.3em;font-weight:700}</style></head><body><h1>Watch an xpub</h1>");
	if (msg) put("<p class=ok>"), esc(msg), put("</p>");
	if (form) {
		put("<form method=post action=\"/");
		put(sv_token);
		put("/watch\"><label>A name<input name=label placeholder='Sparrow wallet' autocapitalize=words>"
		    "</label><label>The account xpub<textarea name=xpub placeholder='vpub\xe2\x80\xa6 / zpub\xe2\x80\xa6 / tpub\xe2\x80\xa6 / xpub\xe2\x80\xa6' "
		    "autocapitalize=off autocorrect=off spellcheck=false></textarea></label>"
		    "<button>Watch on CyberSlate</button></form>"
		    "<p class=muted>Single-sig native segwit (BIP-84): CyberSlate derives receive/change addresses and follows balance. "
		    "Watch-only: it holds no private keys and can never spend.</p>");
	}
	put("</body></html>");
	httpd_reply(fd, code, "text/html; charset=utf-8", pg_buf, pg_len);
}

/* Parent side of httpd_loop_privsep: re-validate "LABEL\nXPUB" from untrusted nobody child
 * and forward JSON directly to persistent `cyberslate-vault` via stdout/stdin pipe. */
static size_t priv_watch(char *req, size_t n, char *out, size_t on) {
	out[0] = 0;
	char *x = memchr(req, '\n', n);
	if (!x) return (size_t)snprintf(out, on, "{\"ok\":false,\"error\":\"malformed form\"}");
	*x++ = 0;
	size_t ll = strlen(req), xl = strlen(x);
	if (ll >= 80 || !xl || xl >= 200)
		return (size_t)snprintf(out, on, "{\"ok\":false,\"error\":\"label or xpub too long\"}");
	for (char *c = req; *c; c++)
		if ((unsigned char)*c < 32 || *c == 127) *c = ' ';
	for (char *c = x; *c; c++)
		if (!((*c >= '0' && *c <= '9') || (*c >= 'a' && *c <= 'z') || (*c >= 'A' && *c <= 'Z')))
			return (size_t)snprintf(out, on, "{\"ok\":false,\"error\":\"that isn't an xpub\"}");

	const char *pipe_mode = getenv("CYBERSLATE_SEEDS_SERVE_PIPE");
	if (!pipe_mode || pipe_mode[0] != '1')
		return (size_t)snprintf(out, on, "{\"ok\":false,\"error\":\"vault pipe unavailable\"}");

	char *msg = NULL;
	size_t ml = 0, mc = 0;
	json_put(&msg, &ml, &mc, "watch {\"label\":", 15);
	json_quote(&msg, &ml, &mc, req, strlen(req));
	json_put(&msg, &ml, &mc, ",\"xpub\":", 8);
	json_quote(&msg, &ml, &mc, x, strlen(x));
	json_put(&msg, &ml, &mc, "}\n", 2);
	if (!msg) return (size_t)snprintf(out, on, "{\"ok\":false,\"error\":\"out of memory\"}");

	size_t off = 0;
	while (off < ml) {
		ssize_t w = write(1, msg + off, ml - off);
		if (w < 0 && errno == EINTR) continue;
		if (w <= 0) break;
		off += (size_t)w;
	}
	free(msg);
	if (off < ml) return (size_t)snprintf(out, on, "{\"ok\":false,\"error\":\"vault pipe write failed\"}");

	size_t got = 0;
	while (got < on - 1) {
		char ch = 0;
		ssize_t r = read(0, &ch, 1);
		if (r < 0 && errno == EINTR) continue;
		if (r <= 0) break;
		if (ch == '\n') break;
		out[got++] = ch;
	}
	out[got] = 0;
	return got;
}

static void serve(int fd) {
	HttpReq q;
	if (httpd_read(fd, &q, 16384) != 0) return;
	size_t tl = strlen(sv_token);
	const char *rest = (q.path[0] == '/' && !strncmp(q.path + 1, sv_token, tl)
	                    && (q.path[1 + tl] == '\0' || q.path[1 + tl] == '/'))
	                   ? q.path + 1 + tl : NULL;
	if (!rest) { httpd_text(fd, 404, "not here"); return; }
	if (!strcmp(q.method, "GET") && (!*rest || !strcmp(rest, "/"))) { page(fd, 200, NULL, 1); return; }
	if (!strcmp(q.method, "POST") && !strcmp(rest, "/watch")) {
		char label[80] = "", xpub[200] = "", req[300], out[1024] = "", why[300] = "";
		httpd_form(q.body, "label", label, sizeof(label));
		httpd_form(q.body, "xpub", xpub, sizeof(xpub));
		char *x = xpub;
		while (*x == ' ' || *x == '\n' || *x == '\r' || *x == '\t') x++;
		x[strcspn(x, " \r\n\t")] = 0;
		for (char *c = label; *c; c++) if (*c == '\n' || *c == '\r') *c = ' ';
		int rn = snprintf(req, sizeof(req), "%s\n%s", label, x);
		httpd_priv_call(req, (size_t)rn, out, sizeof(out));

		jtok t[64];
		int c = json_parse(out, strlen(out), t, 64);
		int ok_k = c > 0 ? json_get(out, t, 0, "ok") : -1;
		int res = c > 0 ? json_get(out, t, 0, "result") : -1;
		int ok = ok_k >= 0 ? (t[ok_k].type == J_PRIM && out[t[ok_k].start] == 't')
		                   : (res >= 0 || (c > 0 && json_get(out, t, 0, "id") >= 0));
		int id_k = (res >= 0) ? json_get(out, t, res, "id") : (c > 0 ? json_get(out, t, 0, "id") : -1);
		if (ok && id_k >= 0 && t[id_k].type == J_STR) {
			char s[80];
			json_str(out, t, id_k, s, sizeof(s));
			say("watched %s", s);
			page(fd, 200, "Watching it. CyberSlate shows it in your Seeds list now; you can close this tab.", 0);
			return;
		}
		int ek = c > 0 ? json_get(out, t, 0, "error") : -1;
		if (ek >= 0) json_str(out, t, ek, why, sizeof(why));
		else snprintf(why, sizeof(why), "vault did not accept that xpub");
		say("refused %s", why);
		char m[400];
		snprintf(m, sizeof(m), "Not kept: %s", why);
		page(fd, 400, m, 1);
		return;
	}
	httpd_text(fd, 404, "not here");
}

int seeds_serve_main(int argc, char **argv) {
	if (argc < 4) { fprintf(stderr, "usage: cyberslate seeds-serve PORT TOKEN\n"); return 2; }
	int port = atoi(argv[2]);
	sv_token = argv[3];
	if (strlen(sv_token) < 16) { say("refused token too short"); return 1; }
	char err[200];
	int s = httpd_listen(port, err, sizeof(err));
	if (s < 0) { say("refused %s", err); return 1; }
	say("ready %d", port);
	httpd_loop_privsep(s, serve, port, 2, priv_watch);
	return 0;
}
