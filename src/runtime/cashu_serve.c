/*
 * cashu_serve.c — nobody-privileged HTTP receive page for Cashu offline receive.
 *
 *   cyberslate cashu-receive-serve PORT MINT AMOUNT PUBKEY [CREQ]
 *
 * Runs as a child while the Cashu Receive screen is open on the slate's own Wi-Fi (`hostnet.sh local`).
 * HTTP parsing runs as `nobody` (`httpd_loop_privsep`); ONLY the validated body (<= 64 KB) crosses the
 * privsep pipe to the parent, which hands it straight to `cyberslate-vault` via stdin/stdout pipe with
 * `"role":"receive", "cmd":"accept"` — never writing plaintext payment bodies to `/tmp`.
 */
#define _GNU_SOURCE
#include "vault.h"

#include <errno.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#include "httpd.h"
#include "jail.h"
#include "json.h"
#include "cyberslate.h"

#define MAX_BODY 65536

static const char *sv_mint, *sv_pubkey, *sv_creq;
static long sv_amount, sv_got;
static char sv_refused[240];

static void say(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
static void say(const char *fmt, ...) {
	va_list ap;
	va_start(ap, fmt);
	vprintf(fmt, ap);
	va_end(ap);
	putchar('\n');
	fflush(stdout);
}

static int find_vault(char *out, size_t n) {
	const char *env = getenv("CYBERSLATE_VAULT_BIN");
	if (env && !access(env, X_OK)) { snprintf(out, n, "%s", env); return 0; }
#ifndef __linux__
	if (self_exe[0]) {
		char dir[600];
		snprintf(dir, sizeof(dir), "%s", self_exe);
		char *sl = strrchr(dir, '/');
		if (sl) {
			*sl = 0;
			snprintf(out, n, "%s/cyberslate-vault-host", dir);
			if (!access(out, X_OK)) return 0;
			snprintf(out, n, "%s/../cashu/cyberslate-vault-host", dir);
			if (!access(out, X_OK)) return 0;
		}
	}
	const char *try[] = {
		".build/cashu/cyberslate-vault-host",
		"../.build/cashu/cyberslate-vault-host",
		"../../.build/cashu/cyberslate-vault-host",
	};
	for (size_t i = 0; i < sizeof(try) / sizeof(try[0]); i++)
		if (!access(try[i], X_OK)) { snprintf(out, n, "%s", try[i]); return 0; }
#endif
	snprintf(out, n, "%s/bin/cyberslate-vault", env_or("CYBERSLATE_DIR", cs_dir));
	if (!access(out, X_OK)) return 0;
	return -1;
}

/* Parent side of httpd_loop_privsep: route validated body through the single persistent
 * `cyberslate-vault` daemon via `pyapp.c` pipe (zero split-brain, zero /tmp files); falls back to
 * a one-shot `cyberslate-vault` only when invoked standalone without CYBERSLATE_CASHU_RX_PIPE=1. */
static size_t priv_accept(char *body, size_t n, char *out, size_t on) {
	out[0] = 0;
	if (!n || n > MAX_BODY) {
		snprintf(out, on, "{\"ok\":false,\"error\":\"payment body empty or too large\"}");
		return strlen(out);
	}
	const char *pipe_mode = getenv("CYBERSLATE_CASHU_RX_PIPE");
	if (pipe_mode && pipe_mode[0] == '1') {
		char *msg = NULL;
		size_t ml = 0, mc = 0;
		const char *pre = "accept {\"payload\":";
		const char *suf = "}\n";
		json_put(&msg, &ml, &mc, pre, strlen(pre));
		json_quote(&msg, &ml, &mc, body, n);
		json_put(&msg, &ml, &mc, suf, strlen(suf));
		if (!msg) {
			snprintf(out, on, "{\"ok\":false,\"error\":\"out of memory\"}");
			return strlen(out);
		}
		size_t off = 0;
		while (off < ml) {
			ssize_t w = write(1, msg + off, ml - off);
			if (w < 0 && errno == EINTR) continue;
			if (w <= 0) break;
			off += (size_t)w;
		}
		free(msg);
		if (off < ml) {
			snprintf(out, on, "{\"ok\":false,\"error\":\"vault pipe write failed\"}");
			return strlen(out);
		}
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
	char bin[700];
	if (find_vault(bin, sizeof(bin)) != 0) {
		snprintf(out, on, "{\"ok\":false,\"error\":\"vault binary not found\"}");
		return strlen(out);
	}
	int mock = getenv("CYBERSLATE_PREVIEW") != NULL || (getenv("CYBERSLATE_VAULT_MOCK") && getenv("CYBERSLATE_VAULT_MOCK")[0] == '1');
	const char *env_dir = getenv("CYBERSLATE_VAULT_DIR");
	const char *dir = (env_dir && env_dir[0]) ? env_dir
	                : (!access("/var/base-local", W_OK) ? "/var/base-local/cashu" : "/var/local/cashu");
#ifdef __linux__
	if (!mock && geteuid() == 0) {
		uid_t vuid = jail_uid("cashu-vault");
		mkdir(dir, 0700);
		if (chown(dir, vuid, vuid) != 0) {}
		chmod(dir, 0700);
	}
#endif
	int in[2], rd[2];
	if (pipe(in) || pipe(rd)) return 0;
	pid_t p = fork();
	if (p < 0) { close(in[0]), close(in[1]), close(rd[0]), close(rd[1]); return 0; }
	if (p == 0) {
		dup2(in[0], 0);
		dup2(rd[1], 1);
		close(in[0]), close(in[1]), close(rd[0]), close(rd[1]);
#ifdef __linux__
		if (!mock && geteuid() == 0) {
			uid_t vuid = jail_uid("cashu-vault");
			char bindir[700];
			snprintf(bindir, sizeof(bindir), "%s", bin);
			char *sl = strrchr(bindir, '/');
			if (sl && sl != bindir) *sl = 0;
			JailPath jp[2] = {{bindir, 0}, {dir, 1}};
			if (jail_enter_with(jp, 2, 0) != 0 || priv_drop_to(vuid, vuid) != 0) _exit(126);
		}
#endif
		if (mock) execl(bin, bin, "--mock", (char *)NULL);
		else execl(bin, bin, "--dir", dir, "--work", "/tmp/vault-rx", (char *)NULL);
		_exit(127);
	}
	close(in[0]), close(rd[1]);
	/* Build JSON line: {"id":1,"role":"receive","cmd":"accept","args":{"payload":"..."}} */
	char *msg = NULL;
	size_t ml = 0, mc = 0;
	const char *pre = "{\"id\":1,\"role\":\"receive\",\"cmd\":\"accept\",\"args\":{\"payload\":";
	const char *suf = "}}\n";
	json_put(&msg, &ml, &mc, pre, strlen(pre));
	json_quote(&msg, &ml, &mc, body, n);
	json_put(&msg, &ml, &mc, suf, strlen(suf));
	if (msg) {
		size_t off = 0;
		while (off < ml) {
			ssize_t w = write(in[1], msg + off, ml - off);
			if (w <= 0) break;
			off += (size_t)w;
		}
		free(msg);
	}
	close(in[1]);
	size_t got = 0;
	while (got < on - 1) {
		ssize_t r = read(rd[0], out + got, on - 1 - got);
		if (r <= 0) break;
		got += (size_t)r;
		if (memchr(out, '\n', got)) break;
	}
	out[got] = 0;
	close(rd[0]);
	int st = 0;
	waitpid(p, &st, 0);
	return got;
}

static int take_body(const char *body, size_t n, long *got, char *why, size_t wn) {
	*got = 0, why[0] = 0;
	char out[4096] = "";
	httpd_priv_call(body, n, out, sizeof(out));
	jtok t[256];
	int c = json_parse(out, strlen(out), t, 256);
	if (c > 0 && t[0].type == J_OBJ) {
		int okk = json_get(out, t, 0, "ok");
		int res = json_get(out, t, 0, "result");
		int err = json_get(out, t, 0, "error");
		if (okk >= 0 && t[okk].type == J_PRIM && (t[okk].end - t[okk].start) == 4 && !memcmp(out + t[okk].start, "true", 4) && res >= 0) {
			int k = json_get(out, t, res, "keep");
			int a = json_get(out, t, res, "accepted");
			*got = json_int(out, t, k >= 0 ? k : a >= 0 ? a : 0);
			out[strcspn(out, "\n")] = 0;
			say("receipt %s", out);
			return 1;
		}
		if (err >= 0) { json_str(out, t, err, why, wn); return 0; }
	}
	snprintf(why, wn, "vault did not accept the payment");
	return 0;
}

static char *pb;
static size_t pl, pc;
static void put(const char *s) { json_put(&pb, &pl, &pc, s, strlen(s)); }
static void esc(const char *s) {
	for (; s && *s; s++) {
		const char *e = *s == '<' ? "&lt;" : *s == '>' ? "&gt;" : *s == '&' ? "&amp;" : *s == '"' ? "&quot;" : NULL;
		if (e) put(e);
		else json_put(&pb, &pl, &pc, s, 1);
	}
}
static void page_head(void) {
	pl = 0;
	put("<!doctype html><html><head><meta charset=utf-8><meta name=viewport content='width=device-width,initial-scale=1'>"
	    "<title>Pay CyberSlate</title><style>body{font:17px -apple-system,system-ui,sans-serif;margin:0 auto;max-width:34em;"
	    "padding:18px;background:#fff;color:#111}h1{font-size:1.5em;margin:.2em 0}.big{font-size:2.6em;font-weight:700}"
	    "code{word-break:break-all;background:#eee;padding:6px 8px;border-radius:6px;display:block;font-size:13px}"
	    "textarea{width:100%;height:8em;font:14px ui-monospace,monospace;box-sizing:border-box}"
	    "button{font:600 1.1em -apple-system,system-ui;padding:14px;width:100%;border:0;border-radius:12px;background:#111;"
	    "color:#fff;margin-top:10px}.btn{display:block;text-align:center;text-decoration:none;font:700 1.25em -apple-system,"
	    "system-ui;padding:18px;border-radius:14px;background:#111;color:#fff;margin:14px 0 6px}summary{margin:14px 0}"
	    ".ok{font-size:1.4em;font-weight:700}.muted{color:#666}</style></head><body>");
}
static void page_pay(int fd) {
	char a[32];
	if (sv_amount > 0) snprintf(a, sizeof(a), "%ld sat", sv_amount);
	else snprintf(a, sizeof(a), "Any amount");
	page_head();
	put("<div id=main><h1>Pay CyberSlate</h1><div class=big>");
	put(a);
	put("</div><p class=muted>Mint: ");
	esc(sv_mint);
	put("</p>");
	if (sv_creq && *sv_creq) {
		put("<a class=btn href='cashu:");
		esc(sv_creq);
		put("'>Pay with Cashu</a><p class=muted id=st>Your Cashu wallet opens and pays; this page updates automatically.</p>"
		    "<details><summary class=muted>Paste ecash manually</summary>");
	}
	put("<ol><li>In your Cashu wallet, send <b>");
	put(a);
	put("</b> from this mint, <b>locked to this pubkey</b>:<code>");
	esc(sv_pubkey);
	put("</code></li><li>Paste the Cashu token below:</li></ol>"
	    "<form method=post action=/paste><textarea name=token placeholder='cashuB…' autocapitalize=off autocorrect=off>"
	    "</textarea><button>Send to CyberSlate</button></form>");
	if (sv_creq && *sv_creq) put("</details>");
	put("<p class=muted>Coins locked to this key are verified offline by the CyberSlate vault using the mint's DLEQ proof.</p></div>"
	    "<script>var t=setInterval(function(){fetch('/status').then(function(r){return r.json()}).then(function(j){"
	    "if(j.received){clearInterval(t);document.getElementById('main').innerHTML='<p class=ok>Received '+j.received+' sat</p>"
	    "<p class=muted>You can close this tab.</p>';}else if(j.refused){document.getElementById('st').textContent='Refused: '+j.refused;}"
	    "}).catch(function(){})},1500);</script></body></html>");
	httpd_reply(fd, 200, "text/html; charset=utf-8", pb, pl);
}

static void serve(int fd) {
	HttpReq req;
	if (httpd_read(fd, &req, MAX_BODY) != 0) return;
	const HttpReq *r = &req;
	say("hit %s %s %zu", r->method, r->path, r->nbody);
	if (!strcmp(r->method, "OPTIONS")) {
		httpd_reply_cors(fd, 204, "text/plain", "", 0);
		return;
	}
	if (!strcmp(r->method, "GET") && !strcmp(r->path, "/")) { page_pay(fd); return; }
	if (!strcmp(r->method, "GET") && !strcmp(r->path, "/status")) {
		char j[400];
		if (sv_got > 0) snprintf(j, sizeof(j), "{\"received\":%ld}", sv_got);
		else if (sv_refused[0]) {
			char *o = NULL;
			size_t ol = 0, oc = 0;
			json_put(&o, &ol, &oc, "{\"waiting\":true,\"refused\":", 26);
			json_quote(&o, &ol, &oc, sv_refused, strlen(sv_refused));
			json_put(&o, &ol, &oc, "}", 1);
			httpd_reply_cors(fd, 200, "application/json", o, ol);
			free(o);
			return;
		} else snprintf(j, sizeof(j), "{\"waiting\":true}");
		httpd_reply_cors(fd, 200, "application/json", j, strlen(j));
		return;
	}
	if (!strcmp(r->method, "POST") && !strcmp(r->path, "/pay")) {
		long got = 0;
		char why[240] = "";
		if (take_body(r->body, r->nbody, &got, why, sizeof(why))) {
			sv_got += got;
			sv_refused[0] = 0;
			say("received %ld", got);
			char okj[64];
			int oklen = snprintf(okj, sizeof(okj), "{\"ok\":true,\"received\":%ld}", got);
			httpd_reply_cors(fd, 200, "application/json", okj, (size_t)oklen);
		} else {
			snprintf(sv_refused, sizeof(sv_refused), "%s", why);
			say("refused %s", why);
			char *o = NULL;
			size_t ol = 0, oc = 0;
			json_put(&o, &ol, &oc, "{\"error\":", 9);
			json_quote(&o, &ol, &oc, why, strlen(why));
			json_put(&o, &ol, &oc, "}", 1);
			httpd_reply_cors(fd, 400, "application/json", o, ol);
			free(o);
		}
		return;
	}
	if (!strcmp(r->method, "POST") && !strcmp(r->path, "/paste")) {
		char tok[MAX_BODY];
		int ok_form = r->body && httpd_form(r->body, "token", tok, sizeof(tok));
		long got = 0;
		char why[240] = "";
		page_head();
		int code = 200;
		if (ok_form && tok[0] && take_body(tok, strlen(tok), &got, why, sizeof(why))) {
			sv_got += got;
			sv_refused[0] = 0;
			say("received %ld", got);
			char m[96];
			snprintf(m, sizeof(m), "<p class=ok>Received %ld sat</p><p class=muted>You can close this tab.</p></body></html>", got);
			put(m);
		} else {
			code = 400;
			snprintf(sv_refused, sizeof(sv_refused), "%s", (ok_form && tok[0]) ? why : "paste a Cashu token first");
			say("refused %s", sv_refused);
			put("<p class=ok>Not accepted</p><p>");
			esc(sv_refused);
			put("</p><p><a href=/>Try again</a></p></body></html>");
		}
		httpd_reply(fd, code, "text/html; charset=utf-8", pb, pl);
		return;
	}
	httpd_text(fd, 404, "not found");
}

int cashu_receive_serve_main(int argc, char **argv) {
	if (argc < 6) {
		fprintf(stderr, "usage: cyberslate cashu-receive-serve PORT MINT AMOUNT PUBKEY [CREQ]\n");
		return 2;
	}
	int port = atoi(argv[2]);
	sv_mint = argv[3];
	sv_amount = atol(argv[4]);
	sv_pubkey = argv[5];
	sv_creq = argc > 6 ? argv[6] : NULL;
	char err[160] = "";
	int srv = httpd_listen(port, err, sizeof(err));
	if (srv < 0) {
		fprintf(stderr, "cashu-receive-serve: listen failed (%s)\n", err);
		return 1;
	}
	say("ready %d", port);
	httpd_loop_privsep(srv, serve, port, 10, priv_accept);
	return 0;
}
