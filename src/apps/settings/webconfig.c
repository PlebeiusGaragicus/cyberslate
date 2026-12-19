/*
 * webconfig.c — Web Config HTTP server (`rossini web-config PORT TOKEN [direct]`), spawned as a helper child of
 * app_webconfig.c while that screen is open so endpoints, keys, calendars, and Wi-Fi networks can be entered from a
 * phone or computer browser.
 *
 *   GET  /TOKEN/        the settings page: the current values (keys masked: the last 4), a form per section
 *   POST /TOKEN/save    SECTION's fields written (a blank field keeps its value, "-" clears it), then back to the page
 *   anything else       direct (the Kindle's own network, hostnet.sh: every name is the Kindle): the phones' internet
 *                       checks answered as online (iOS: no captive sheet; the page opens in the browser from the
 *                       screen's second QR code), any other address a page that opens /TOKEN/; else 404
 *
 * Writes go through cfg.h: the keys' files are secrets (secret_path: /var/local/cyberslate, 0600), written atomically.
 * Wi-Fi networks are queued in the secrets folder (wifi-pending: "ESSID\tSMETHOD\tPSK" lines) and made by hostnet.sh
 * wifi-apply when the session ends: while the Kindle hosts its own network wifid isn't running, and a new network
 * made on the home Wi-Fi might take the Kindle off it under the phone.
 * TOKEN: 32 hex characters (128 bits) in every path: this page writes keys. Lines on stdout, for the screen:
 * ready PORT | saved SECTION | wifi ESSID | bad WHY.
 */
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "cab_web.h"
#include "cfg.h"
#include "httpd.h"
#include "json.h"
#include "cyberslate.h"
#include "sshshare.h"

static const char *token;
static int direct;

static void say(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
static void say(const char *fmt, ...) {
	va_list ap;
	va_start(ap, fmt);
	vprintf(fmt, ap);
	va_end(ap);
	putchar('\n');
	fflush(stdout);
}

/* ---- the page ------------------------------------------------------------------------------------------------- */
static char *o;
static size_t ol, oc;
static void put(const char *s) { json_put(&o, &ol, &oc, s, strlen(s)); }
static void esc(const char *s) {   /* HTML text and attribute values */
	for (; s && *s; s++) {
		const char *e = *s == '<' ? "&lt;" : *s == '>' ? "&gt;" : *s == '&' ? "&amp;" : *s == '"' ? "&quot;" : *s == '\'' ? "&#39;" : NULL;
		if (e) put(e);
		else json_put(&o, &ol, &oc, s, 1);
	}
}
static void field(const char *label, const char *name, const char *file, const char *key, const char *hint) {
	char v[1200];
	secret_get(file, key, v, sizeof(v));
	put("<label>"), esc(label), put("<input name=\""), put(name), put("\" value=\""), esc(v), put("\" autocapitalize=off autocorrect=off spellcheck=false");
	if (hint) put(" placeholder=\""), esc(hint), put("\"");
	put("></label>\n");
}
static void key_field(const char *label, const char *name, const char *file, const char *key) {   /* masked */
	char v[1200], ph[80];
	secret_get(file, key, v, sizeof(v));
	size_t n = strlen(v);
	if (n) snprintf(ph, sizeof(ph), "set: ••••%s (blank keeps it)", n > 4 ? v + n - 4 : "");
	else snprintf(ph, sizeof(ph), "not set");
	memset(v, 0, sizeof(v));
	put("<label>"), esc(label), put("<input type=password name=\""), put(name), put("\" placeholder=\""), esc(ph),
		put("\" autocomplete=off></label>\n");
}
static void form_start(const char *section, const char *title, const char *what) {
	put("<form method=post action=\"/"), put(token), put("/save\"><h2>"), esc(title), put("</h2>");
	if (what) put("<p class=w>"), esc(what), put("</p>");
	put("<input type=hidden name=section value=\""), put(section), put("\">\n");
}
static void form_end(void) { put("<button>Save</button></form>\n"); }

/* SSH setup section: offers sshshare.c's key as a downloadable file (/TOKEN/ssh/cyberslate_ed25519) with setup steps
 * and a copyable Terminal snippet, or a button to generate the key if none exists yet. */
static void ssh_section(void) {
	const char *h = ssh_share_host();
	put("<form method=post action=\"/"), put(token), put("/ssh-make\"><h2>SSH from a computer</h2>");
	if (!ssh_share_have()) {
		put("<p class=w>Makes a key that logs in to the Kindle as root, for this computer. Anyone who gets it can log in: "
		    "forget it on the Kindle (SSH › Add a computer) if it's been seen.</p><button>Make the key</button></form>\n");
		return;
	}
	put("<p class=w>The Kindle's key for computers: anyone who has it can log in as root. Forget it on the Kindle (SSH › "
	    "Add a computer) when you don't need it.</p>"
	    "<a class=dl href=\"/"), put(token), put("/ssh/" SSH_SHARE_FILE "\" download=\"" SSH_SHARE_FILE "\">Download "
	    SSH_SHARE_FILE "</a><ol>"
	    "<li>Put it in your .ssh folder (macOS and Linux: <code>~/.ssh/</code>; Windows: <code>%USERPROFILE%\\.ssh\\</code>) "
	    "and on macOS or Linux: <code>chmod 600 ~/.ssh/" SSH_SHARE_FILE "</code></li>"
	    "<li>On the Kindle turn SSH on (the control center's SSH), on the same Wi-Fi as the computer.</li>"
	    "<li>Connect: <code>ssh -i ~/.ssh/" SSH_SHARE_FILE " -p 2222 root@"), esc(h), put("</code></li>"
	    "<li>Or add this to <code>~/.ssh/config</code> and type <code>ssh cyberslate</code>:"
	    "<pre>Host cyberslate\n  HostName "), esc(h), put("\n  Port 2222\n  User root\n  IdentityFile ~/.ssh/" SSH_SHARE_FILE
	    "\n  IdentitiesOnly yes</pre></li></ol>"
	    "<p class=w>All at once: paste this into a Terminal (it saves the key and connects).</p><textarea readonly rows=8>");
	char s[2400];
	if (ssh_share_script(s, sizeof(s))) esc(s), memset(s, 0, sizeof(s));
	put("</textarea></form>\n");
}
static void page(int fd, const char *query) {
	o = NULL, ol = oc = 0;
	put("<!doctype html><html><head><meta charset=utf-8><meta name=viewport content=\"width=device-width,initial-scale=1\">"
	    "<title>CyberSlate settings</title><style>"
	    "body{font:16px -apple-system,system-ui,sans-serif;margin:0;background:#f4f4f2;color:#111}"
	    "header{background:#111;color:#fff;padding:18px 16px}header h1{margin:0;font-size:22px}header p{margin:4px 0 0;color:#bbb;font-size:14px}"
	    "form{background:#fff;margin:14px 12px;padding:14px 14px 16px;border-radius:12px;border:1px solid #ddd}"
	    "h2{margin:0 0 4px;font-size:18px}.w{margin:0 0 10px;color:#555;font-size:14px}"
	    "label{display:block;margin:10px 0 0;font-size:14px;color:#333}"
	    "input,select,textarea{display:block;width:100%;box-sizing:border-box;margin-top:4px;padding:10px;font:16px ui-monospace,monospace;"
	    "border:1px solid #bbb;border-radius:8px;background:#fafafa}textarea{min-height:110px}"
	    "button{margin-top:14px;width:100%;padding:12px;font-size:17px;font-weight:600;border:0;border-radius:10px;background:#111;color:#fff}"
	    ".ok{margin:14px 12px 0;padding:12px 14px;border-radius:10px;background:#e4f4e4;border:1px solid #9c9}"
	    ".dl{display:block;margin-top:10px;padding:12px;text-align:center;font-weight:600;border-radius:10px;background:#111;color:#fff;text-decoration:none}"
	    "code,pre{font:14px ui-monospace,monospace;background:#f0f0ee;border-radius:4px;padding:1px 4px}pre{padding:8px;white-space:pre-wrap}"
	    "ol{padding-left:22px;font-size:15px}li{margin:6px 0}"
	    "</style></head><body><header><h1>CyberSlate settings</h1><p>Saved on the Kindle as you tap Save. A blank key keeps the one "
	    "it has; a single - clears a field.</p></header>\n");
	char ok[120] = "", qcopy[2048];
	snprintf(qcopy, sizeof(qcopy), "%s", query);
	httpd_form(qcopy, "ok", ok, sizeof(ok));
	if (ok[0]) put("<div class=ok>Saved: "), esc(ok), put(". It's in use from the next request.</div>\n");

	form_start("ai", "AI endpoint", "The Agent, Quizme and Papers. An OpenAI-compatible URL (…/v1), its key, the model.");
	field("URL", "LLM_URL", "llm.env", "LLM_URL", "https://…/v1");
	key_field("API key", "API_KEY", "llm.env", "API_KEY");
	field("Model", "MODEL", "llm.env", "MODEL", NULL);
	field("Context (tokens)", "CONTEXT", "llm.env", "CONTEXT", "128000");
	char e[32];
	secret_get("llm.env", "REASONING_EFFORT", e, sizeof(e));
	put("<label>Thinking<select name=REASONING_EFFORT>");
	static const char *EFF[] = {"", "none", "minimal", "low", "medium", "high"};
	for (int i = 0; i < 6; i++) {
		put("<option value=\""), put(i ? EFF[i] : "-"), put("\""), put(!strcmp(e, EFF[i]) ? " selected" : ""), put(">");
		put(i ? EFF[i] : "(the model's own)"), put("</option>");
	}
	put("</select></label>\n");
	form_end();

	form_start("abv", "ABVStudio", "Storytime, Photos and Read Along's voices. Blank keys: the AI endpoint's.");
	field("Storytime URL", "st_url", "storytime.env", "STORY_URL", "https://api.abvstudio.net/storytime");
	key_field("Storytime key", "st_key", "storytime.env", "STORY_KEY");
	field("Photos URL", "ph_url", "photos.env", "PHOTOS_URL", "(from Storytime's)");
	key_field("Photos key", "ph_key", "photos.env", "PHOTOS_KEY");
	field("Voices URL", "vo_url", "voice.env", "VOICE_URL", "https://api.abvstudio.net/v1/audio/speech");
	key_field("Voices key", "vo_key", "voice.env", "API_KEY");
	form_end();

	form_start("cal", "Calendars", "One calendar a line: NAME URL (Google: the secret address in iCal format).");
	char cp[1300], cb[8192] = "";
	secret_path(cp, sizeof(cp), "calendars.txt");
	read_file(cp, cb, sizeof(cb));
	put("<label>Calendars<textarea name=cals autocapitalize=off autocorrect=off spellcheck=false>"), esc(cb), put("</textarea></label>\n");
	memset(cb, 0, sizeof(cb));
	field("New event: Apps Script URL", "ev_url", "add-event.env", "URL", NULL);
	key_field("New event: token", "ev_token", "add-event.env", "TOKEN");
	field("New event: calendar", "ev_cal", "add-event.env", "CALENDAR", NULL);
	form_end();

	put("<div style=\"background:#fff;margin:14px 12px;padding:14px 14px 16px;border-radius:12px;border:1px solid #ddd\">"
	    "<h2>Assistant notes</h2><p class=w>Read-only view of your Assistant's Markdown notes on this Kindle.</p>"
	    "<a class=dl href=\"/"), put(token), put("/files/\">Open Assistant notes &rsaquo;</a></div>\n");
	ssh_section();
	form_start("wifi", "Add a Wi-Fi network", direct ? "Joined after this session, when the Kindle is back on Wi-Fi."
							    : "Saved when you leave Web Config on the Kindle.");
	put("<label>Network name<input name=essid autocapitalize=off autocorrect=off></label>"
	    "<label>Password<input type=password name=psk autocomplete=off placeholder=\"(none: an open network)\"></label>\n");
	form_end();
	put("</body></html>\n");
	httpd_reply(fd, 200, "text/html; charset=utf-8", o, ol);
	memset(o, 0, ol), free(o), o = NULL;
}

/* ---- saving --------------------------------------------------------------------------------------------------- */
static int set_secret(const char *file, const char *key, const char *v) {   /* "" keeps, "-" clears; 1 if written */
	if (!v[0]) return 0;
	char p[1300];
	secret_path(p, sizeof(p), file);
	if (cfg_set(p, key, strcmp(v, "-") ? v : "") != 0) { say("bad can't write %s", file); return 0; }
	chmod(p, 0600);
	return 1;
}
static int take(char *body, const char *name, const char *file, const char *key) {
	char v[2000];
	httpd_form(body, name, v, sizeof(v));
	if (strpbrk(v, "\r\n")) return 0;
	int r = set_secret(file, key, v);
	memset(v, 0, sizeof(v));
	return r;
}
static const char *save(char *b) {   /* the section's name, for the page; NULL: nothing done */
	char sec[16] = "";
	httpd_form(b, "section", sec, sizeof(sec));
	int n = 0;
	if (!strcmp(sec, "ai")) {
		static const char *K[] = {"LLM_URL", "API_KEY", "MODEL", "CONTEXT", "REASONING_EFFORT"};
		for (int i = 0; i < 5; i++) n += take(b, K[i], "llm.env", K[i]);
		return n ? "AI endpoint" : "nothing changed";
	}
	if (!strcmp(sec, "abv")) {
		n += take(b, "st_url", "storytime.env", "STORY_URL") + take(b, "st_key", "storytime.env", "STORY_KEY");
		n += take(b, "ph_url", "photos.env", "PHOTOS_URL") + take(b, "ph_key", "photos.env", "PHOTOS_KEY");
		n += take(b, "vo_url", "voice.env", "VOICE_URL") + take(b, "vo_key", "voice.env", "API_KEY");
		return n ? "ABVStudio" : "nothing changed";
	}
	if (!strcmp(sec, "cal")) {
		static char c[8192], t[8192];
		if (httpd_form(b, "cals", c, sizeof(c))) {   /* (the whole list as typed: CRLF → LF, blank lines out) */
			size_t k = 0;
			for (char *sv, *l = strtok_r(c, "\r\n", &sv); l; l = strtok_r(NULL, "\r\n", &sv)) {
				while (*l == ' ') l++;
				if (*l && k + strlen(l) + 2 < sizeof(t)) k += (size_t)snprintf(t + k, sizeof(t) - k, "%s\n", l);
			}
			t[k] = 0;
			char p[1300], cur[8192] = "";
			secret_path(p, sizeof(p), "calendars.txt");
			read_file(p, cur, sizeof(cur));
			if (strcmp(cur, t)) {
				if (write_file(p, t) == 0) chmod(p, 0600), n++;
				else say("bad can't write calendars.txt");
			}
			memset(c, 0, sizeof(c)), memset(t, 0, sizeof(t)), memset(cur, 0, sizeof(cur));
		}
		n += take(b, "ev_url", "add-event.env", "URL") + take(b, "ev_token", "add-event.env", "TOKEN") +
		     take(b, "ev_cal", "add-event.env", "CALENDAR");
		return n ? "Calendars" : "nothing changed";
	}
	if (!strcmp(sec, "wifi")) {
		char essid[100], psk[100], p[1300], line[260];
		httpd_form(b, "essid", essid, sizeof(essid)), httpd_form(b, "psk", psk, sizeof(psk));
		if (!essid[0] || strpbrk(essid, "\"\\\t\r\n") || strpbrk(psk, "\"\\\t\r\n")) return "nothing changed (a name, without quotes or tabs)";
		if (psk[0] && (strlen(psk) < 8 || strlen(psk) > 63)) return "nothing changed (a WPA password is 8–63 characters)";
		secret_path(p, sizeof(p), "wifi-pending");
		snprintf(line, sizeof(line), "%s\t%s\t%s\n", essid, psk[0] ? "wpa2" : "none", psk);
		FILE *f = fopen(p, "a");
		if (f) fchmod(fileno(f), 0600), fputs(line, f), fclose(f);
		memset(psk, 0, sizeof(psk)), memset(line, 0, sizeof(line));
		if (!f) return "nothing changed (can't write)";
		say("wifi %s", essid);
		return "Wi-Fi network (joined when this session ends)";
	}
	return NULL;
}

static void serve(int fd) {
	HttpReq q;
	if (httpd_read(fd, &q, 65536) != 0) return;
	size_t tl = strlen(token);
	int mine = q.path[0] == '/' && !strncmp(q.path + 1, token, tl) && (!q.path[1 + tl] || q.path[1 + tl] == '/');
	if (!mine) {
		if (!direct) { httpd_text(fd, 404, "not here"); return; }
		/* Answer phone connectivity probes as online (Apple "Success", Android 204) so phones do not pop a
		 * restricted captive-portal sheet; the screen's second QR code opens the settings in a normal browser tab. */
		if (strstr(q.path, "hotspot-detect") || strstr(q.host, "captive.apple.com") || strstr(q.host, "apple.com") ||
		    strstr(q.host, "airport.us") || strstr(q.host, "thinkdifferent.us")) {
			static const char OK[] = "<HTML><HEAD><TITLE>Success</TITLE></HEAD><BODY>Success</BODY></HTML>";
			httpd_reply(fd, 200, "text/html", OK, sizeof(OK) - 1);
			return;
		}
		if (strstr(q.path, "generate_204") || strstr(q.path, "gen_204")) {
			static const char NC[] = "HTTP/1.1 204 No Content\r\nContent-Length: 0\r\nConnection: close\r\n\r\n";
			if (write(fd, NC, sizeof(NC) - 1) < 0) {}
			return;
		}
		char h[400], to[120];   /* (the phone's captive-portal check, or anything else typed: the settings) */
		snprintf(to, sizeof(to), "http://10.42.0.1/%s/", token);
		int k = snprintf(h, sizeof(h), "<!doctype html><meta name=viewport content=\"width=device-width\"><meta http-equiv=refresh "
					       "content=\"0;url=%s\"><p><a href=\"%s\">CyberSlate settings</a></p>", to, to);
		httpd_reply(fd, 200, "text/html; charset=utf-8", h, (size_t)k);
		return;
	}
	const char *rest = q.path + 1 + tl;
	if (!strcmp(q.method, "GET") && (!*rest || !strcmp(rest, "/"))) { page(fd, q.query); return; }
	if (!strcmp(q.method, "GET")) {
		char base[96];
		snprintf(base, sizeof(base), "/%s", token);
		if (cab_web_serve(fd, rest, q.query, base, "", "Settings")) return;
	}
	if (!strcmp(q.method, "GET") && !strcmp(rest, "/ssh/" SSH_SHARE_FILE)) {   /* (the key, as a file) */
		static char pem[1200];
		if (!ssh_share_pem(pem, sizeof(pem))) { httpd_text(fd, 404, "no key: make it on the page first"); return; }
		httpd_reply(fd, 200, "application/octet-stream", pem, strlen(pem));
		memset(pem, 0, sizeof(pem));
		say("ssh key downloaded");
		return;
	}
	if (!strcmp(q.method, "POST") && !strcmp(rest, "/ssh-make")) {
		char err[160] = "", to[200];
		int ok = ssh_share_have() || ssh_share_make(err, sizeof(err)) == 0;
		if (ok) say("saved ssh key");
		else say("bad %s", err);
		snprintf(to, sizeof(to), "/%s/?ok=%s", token, ok ? "the+SSH+key" : "nothing+(the+key+couldn%27t+be+made)");
		httpd_redirect(fd, to);
		return;
	}
	if (!strcmp(q.method, "POST") && !strcmp(rest, "/save")) {
		const char *what = save(q.body);
		memset(q.body, 0, q.nbody);
		char to[300], ok[200];
		snprintf(ok, sizeof(ok), "%s", what ? what : "nothing");
		for (char *c = ok; *c; c++) if (*c == ' ') *c = '+';
		snprintf(to, sizeof(to), "/%s/?ok=%s", token, ok);
		if (what && strncmp(what, "nothing", 7)) say("saved %s", what);
		httpd_redirect(fd, to);
		return;
	}
	httpd_text(fd, 404, "not here");
}

int web_config_main(int argc, char **argv) {
	if (argc < 4) { fprintf(stderr, "usage: cyberslate web-config PORT TOKEN [direct]\n"); return 2; }
	cs_dir = env_or("CYBERSLATE_DIR", "/mnt/us/cyberslate");
	cs_home = env_or("CYBERSLATE_HOME", cs_dir);
	int port = atoi(argv[2]);
	token = argv[3];
	direct = argc > 4 && !strcmp(argv[4], "direct");
	if (strlen(token) < 16) { say("bad a short token"); return 1; }
	char err[200];
	int s = httpd_listen(port, err, sizeof(err));
	if (s < 0) { say("bad %s", err); return 1; }
	say("ready %d", port);
	httpd_loop(s, serve, port, 2);   /* short 2 s read timeout: iOS opens an idle speculative connection that stalls longer timeouts */
	return 0;
}
