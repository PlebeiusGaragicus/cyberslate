/*
 * cab_web.c — read-only Markdown -> HTML viewer over CYBERSLATE_HOME/assistant/cabinet/.
 * Shared by Web Config (settings over home Wi-Fi or direct AP) and Piggyback (once the
 * browser's session is approved on the Kindle).
 *
 * Security boundaries:
 * - Strictly read-only; no writes, no dotfiles, no .git, no symlinks (open_beneath + S_ISREG).
 * - Only .md and .txt files under the cabinet root are listed or served (<= 512 KiB).
 * - All Markdown text is HTML-escaped; links only allow http:// and https:// schemes.
 */
#include <ctype.h>
#include <dirent.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include "cab_web.h"
#include "cyberslate.h"
#include "httpd.h"
#include "jail.h"
#include "json.h"

#define CAB_MAX_BYTES (512 * 1024)
#define CAB_MAX_FILES 512

typedef struct { char *s; size_t len, cap; } Buf;
static void bput(Buf *b, const char *s, size_t n) { if (n) json_put(&b->s, &b->len, &b->cap, s, n); }
static void bstr(Buf *b, const char *s) { if (s && *s) bput(b, s, strlen(s)); }
static void bch(Buf *b, char c) { bput(b, &c, 1); }

static void besc(Buf *b, const char *s, size_t n) {
	for (size_t i = 0; i < n; i++) {
		char c = s[i];
		if (c == '<') bstr(b, "&lt;");
		else if (c == '>') bstr(b, "&gt;");
		else if (c == '&') bstr(b, "&amp;");
		else if (c == '"') bstr(b, "&quot;");
		else if (c == '\'') bstr(b, "&#39;");
		else bch(b, c);
	}
}
static void bescs(Buf *b, const char *s) { if (s) besc(b, s, strlen(s)); }

static void burl(Buf *b, const char *s) {   /* percent-encode a relative path, preserving '/' */
	static const char HEX[] = "0123456789ABCDEF";
	for (const unsigned char *p = (const unsigned char *)s; p && *p; p++) {
		unsigned char c = *p;
		if (isalnum(c) || c == '-' || c == '_' || c == '.' || c == '/' || c == '~') bch(b, (char)c);
		else { char e[3] = {'%', HEX[c >> 4], HEX[c & 15]}; bput(b, e, 3); }
	}
}

static int query_flag(const char *query, const char *key) {
	char q[2048], v[32] = "";
	if (!query || !query[0]) return 0;
	snprintf(q, sizeof(q), "%s", query);
	return httpd_form(q, key, v, sizeof(v)) && !strcmp(v, "1");
}

static int has_note_ext(const char *name) {
	size_t n = strlen(name);
	return (n > 3 && !strcmp(name + n - 3, ".md")) || (n > 4 && !strcmp(name + n - 4, ".txt"));
}

/* ---- cabinet listing -------------------------------------------------------------------------------------------- */
typedef struct {
	char rel[320];
	char title[120];
	time_t mtime;
	off_t size;
} CabEntry;

typedef struct {
	CabEntry *rows;
	int n, cap;
	int include_archive;
} CabList;

static void first_title(const char *root, const char *rel, char *out, size_t cap) {
	char full[1024], buf[512];
	snprintf(full, sizeof(full), "%s/%s", root, rel);
	out[0] = 0;
	int fd = open_beneath(root, full, O_RDONLY | O_NONBLOCK | O_CLOEXEC, 0);
	if (fd < 0) return;
	struct stat st;
	ssize_t r = (fstat(fd, &st) == 0 && S_ISREG(st.st_mode)) ? read(fd, buf, sizeof(buf) - 1) : -1;
	close(fd);
	if (r <= 0) return;
	buf[r] = 0;
	for (char *sv, *ln = strtok_r(buf, "\r\n", &sv); ln; ln = strtok_r(NULL, "\r\n", &sv)) {
		while (*ln == ' ' || *ln == '\t') ln++;
		if (!*ln || !strncmp(ln, "<!--", 4)) continue;
		while (*ln == '#') ln++;
		while (*ln == ' ' || *ln == '\t') ln++;
		if (*ln) { snprintf(out, cap, "%s", ln); return; }
	}
}

static void walk_cab(const char *root, const char *rel, int depth, CabList *cl) {
	if (depth > 4 || cl->n >= CAB_MAX_FILES) return;
	char dir[1024];
	if (rel[0]) snprintf(dir, sizeof(dir), "%s/%s", root, rel);
	else snprintf(dir, sizeof(dir), "%s", root);
	DIR *d = opendir(dir);
	if (!d) return;
	struct dirent *e;
	while ((e = readdir(d)) && cl->n < CAB_MAX_FILES) {
		const char *nm = e->d_name;
		if (nm[0] == '.') continue;
		size_t nl = strlen(nm);
		if (nl > 4 && !strcmp(nm + nl - 4, ".tmp")) continue;
		char child_rel[320], full[1024];
		if (rel[0]) {
			if (snprintf(child_rel, sizeof(child_rel), "%s/%s", rel, nm) >= (int)sizeof(child_rel)) continue;
		} else {
			if (snprintf(child_rel, sizeof(child_rel), "%s", nm) >= (int)sizeof(child_rel)) continue;
		}
		if (snprintf(full, sizeof(full), "%s/%s", root, child_rel) >= (int)sizeof(full)) continue;
		struct stat st;
		if (lstat(full, &st) != 0 || S_ISLNK(st.st_mode)) continue;
		if (S_ISDIR(st.st_mode)) {
			if (!cl->include_archive && !strcmp(child_rel, "archive")) continue;
			walk_cab(root, child_rel, depth + 1, cl);
		} else if (S_ISREG(st.st_mode) && has_note_ext(nm)) {
			if (cl->n >= cl->cap) {
				int nc = cl->cap ? cl->cap * 2 : 32;
				CabEntry *nr = realloc(cl->rows, (size_t)nc * sizeof(*nr));
				if (!nr) break;
				cl->rows = nr, cl->cap = nc;
			}
			CabEntry *row = &cl->rows[cl->n++];
			snprintf(row->rel, sizeof(row->rel), "%s", child_rel);
			row->mtime = st.st_mtime;
			row->size = st.st_size;
			first_title(root, child_rel, row->title, sizeof(row->title));
			if (!row->title[0]) snprintf(row->title, sizeof(row->title), "%s", nm);
		}
	}
	closedir(d);
}

static int entry_rank(const char *rel) {
	if (!strcmp(rel, "me.md")) return 0;
	if (!strcmp(rel, "recurring.md")) return 1;
	if (!strncmp(rel, "archive/", 8)) return 3;
	return 2;
}
static int entry_cmp(const void *a, const void *b) {
	const CabEntry *x = a, *y = b;
	int rx = entry_rank(x->rel), ry = entry_rank(y->rel);
	if (rx != ry) return rx - ry;
	return strcmp(x->rel, y->rel);
}

/* ---- Markdown -> safe HTML -------------------------------------------------------------------------------------- */
static void md_inline(Buf *b, const char *s, size_t n) {
	size_t i = 0;
	while (i < n) {
		if (s[i] == '`') {
			const char *e = memchr(s + i + 1, '`', n - i - 1);
			if (e && e > s + i + 1) {
				bstr(b, "<code>"), besc(b, s + i + 1, (size_t)(e - (s + i + 1))), bstr(b, "</code>");
				i = (size_t)(e - s) + 1;
				continue;
			}
		}
		if (s[i] == '[') {
			const char *rb = memchr(s + i + 1, ']', n - i - 1);
			if (rb && (size_t)(rb - s) + 2 < n && rb[1] == '(') {
				const char *rp = memchr(rb + 2, ')', n - (size_t)(rb + 2 - s));
				if (rp) {
					const char *u = rb + 2;
					size_t ul = (size_t)(rp - u);
					if ((ul > 8 && !strncmp(u, "https://", 8)) || (ul > 7 && !strncmp(u, "http://", 7))) {
						bstr(b, "<a href=\""), besc(b, u, ul), bstr(b, "\" rel=\"noopener noreferrer\">");
						besc(b, s + i + 1, (size_t)(rb - (s + i + 1)));
						bstr(b, "</a>");
						i = (size_t)(rp - s) + 1;
						continue;
					}
				}
			}
		}
		if (i + 3 < n && s[i] == '*' && s[i + 1] == '*') {
			const char *e = NULL;
			for (size_t j = i + 2; j + 1 < n; j++)
				if (s[j] == '*' && s[j + 1] == '*') { e = s + j; break; }
			if (e && e > s + i + 2) {
				bstr(b, "<strong>"), md_inline(b, s + i + 2, (size_t)(e - (s + i + 2))), bstr(b, "</strong>");
				i = (size_t)(e - s) + 2;
				continue;
			}
		}
		if (i + 2 < n && (s[i] == '*' || s[i] == '_') && s[i + 1] != ' ' && s[i + 1] != s[i]) {
			char mk = s[i];
			const char *e = memchr(s + i + 1, mk, n - i - 1);
			if (e && e > s + i + 1 && e[-1] != ' ' && (mk == '*' || i == 0 || !isalnum((unsigned char)s[i - 1]))) {
				bstr(b, "<em>"), besc(b, s + i + 1, (size_t)(e - (s + i + 1))), bstr(b, "</em>");
				i = (size_t)(e - s) + 1;
				continue;
			}
		}
		besc(b, s + i, 1);
		i++;
	}
}

static int is_hr(const char *s, size_t n) {
	char c = 0;
	int k = 0;
	for (size_t i = 0; i < n; i++) {
		if (s[i] == ' ' || s[i] == '\t') continue;
		if (s[i] != '-' && s[i] != '*' && s[i] != '_') return 0;
		if (!c) c = s[i];
		else if (s[i] != c) return 0;
		k++;
	}
	return k >= 3;
}

static int is_table_sep(const char *s, size_t n) {
	int dashes = 0, pipes = 0;
	for (size_t i = 0; i < n; i++) {
		char c = s[i];
		if (c == '-') dashes++;
		else if (c == '|') pipes++;
		else if (c != ':' && c != ' ' && c != '\t') return 0;
	}
	return dashes >= 3 && pipes >= 1;
}

static void md_table_row(Buf *b, const char *s, size_t n, int head) {
	size_t i = 0;
	while (i < n && (s[i] == ' ' || s[i] == '\t')) i++;
	if (i < n && s[i] == '|') i++;
	while (n > i && (s[n - 1] == ' ' || s[n - 1] == '\t')) n--;
	if (n > i && s[n - 1] == '|') n--;
	bstr(b, "<tr>");
	while (i <= n) {
		const char *bar = (i < n) ? memchr(s + i, '|', n - i) : NULL;
		size_t end = bar ? (size_t)(bar - s) : n;
		size_t a = i, z = end;
		while (a < z && (s[a] == ' ' || s[a] == '\t')) a++;
		while (z > a && (s[z - 1] == ' ' || s[z - 1] == '\t')) z--;
		bstr(b, head ? "<th>" : "<td>");
		md_inline(b, s + a, z - a);
		bstr(b, head ? "</th>" : "</td>");
		if (!bar) break;
		i = end + 1;
	}
	bstr(b, "</tr>\n");
}

static void md_render(Buf *b, const char *src, size_t len) {
	int in_code = 0, in_p = 0, in_bq = 0, list_kind = 0, in_tbl = 0;
	size_t pos = 0;
	while (pos < len) {
		size_t eol = pos;
		while (eol < len && src[eol] != '\n') eol++;
		size_t ll = eol - pos;
		if (ll && src[pos + ll - 1] == '\r') ll--;
		const char *ln = src + pos;
		pos = (eol < len) ? eol + 1 : len;

		if (in_code) {
			if (ll >= 3 && !strncmp(ln, "```", 3)) { bstr(b, "</code></pre>\n"); in_code = 0; }
			else { besc(b, ln, ll); bch(b, '\n'); }
			continue;
		}
		if (ll >= 3 && !strncmp(ln, "```", 3)) {
			if (in_p) bstr(b, "</p>\n"), in_p = 0;
			if (in_bq) bstr(b, "</blockquote>\n"), in_bq = 0;
			if (list_kind) bstr(b, list_kind == 1 ? "</ul>\n" : "</ol>\n"), list_kind = 0;
			if (in_tbl) bstr(b, "</tbody></table></div>\n"), in_tbl = 0;
			bstr(b, "<pre><code>");
			in_code = 1;
			continue;
		}
		/* skip HTML comments (e.g. archived_from metadata) */
		if (ll >= 7 && !strncmp(ln, "<!--", 4)) continue;
		size_t trim = 0;
		while (trim < ll && (ln[trim] == ' ' || ln[trim] == '\t')) trim++;
		if (trim == ll) {
			if (in_p) bstr(b, "</p>\n"), in_p = 0;
			if (in_bq) bstr(b, "</blockquote>\n"), in_bq = 0;
			if (list_kind) bstr(b, list_kind == 1 ? "</ul>\n" : "</ol>\n"), list_kind = 0;
			if (in_tbl) bstr(b, "</tbody></table></div>\n"), in_tbl = 0;
			continue;
		}
		/* Table detection: current line has '|' and either we're in a table or the next line is a separator */
		if (in_tbl) {
			if (memchr(ln, '|', ll)) { md_table_row(b, ln, ll, 0); continue; }
			bstr(b, "</tbody></table></div>\n"), in_tbl = 0;
		} else if (memchr(ln, '|', ll) && pos < len) {
			size_t neol = pos;
			while (neol < len && src[neol] != '\n') neol++;
			size_t nll = neol - pos;
			if (nll && src[pos + nll - 1] == '\r') nll--;
			if (is_table_sep(src + pos, nll)) {
				if (in_p) bstr(b, "</p>\n"), in_p = 0;
				if (in_bq) bstr(b, "</blockquote>\n"), in_bq = 0;
				if (list_kind) bstr(b, list_kind == 1 ? "</ul>\n" : "</ol>\n"), list_kind = 0;
				bstr(b, "<div class=tw><table><thead>\n");
				md_table_row(b, ln, ll, 1);
				bstr(b, "</thead><tbody>\n");
				in_tbl = 1;
				pos = (neol < len) ? neol + 1 : len;   /* consume separator line */
				continue;
			}
		}
		/* Heading */
		if (ln[trim] == '#') {
			size_t h = 0;
			while (trim + h < ll && ln[trim + h] == '#' && h < 4) h++;
			if (trim + h < ll && ln[trim + h] == ' ') {
				if (in_p) bstr(b, "</p>\n"), in_p = 0;
				if (in_bq) bstr(b, "</blockquote>\n"), in_bq = 0;
				if (list_kind) bstr(b, list_kind == 1 ? "</ul>\n" : "</ol>\n"), list_kind = 0;
				char tag[8];
				snprintf(tag, sizeof(tag), "<h%zu>", h);
				bstr(b, tag);
				md_inline(b, ln + trim + h + 1, ll - (trim + h + 1));
				snprintf(tag, sizeof(tag), "</h%zu>\n", h);
				bstr(b, tag);
				continue;
			}
		}
		if (is_hr(ln, ll)) {
			if (in_p) bstr(b, "</p>\n"), in_p = 0;
			if (in_bq) bstr(b, "</blockquote>\n"), in_bq = 0;
			if (list_kind) bstr(b, list_kind == 1 ? "</ul>\n" : "</ol>\n"), list_kind = 0;
			bstr(b, "<hr>\n");
			continue;
		}
		/* Blockquote */
		if (ln[trim] == '>' && (trim + 1 == ll || ln[trim + 1] == ' ')) {
			if (in_p) bstr(b, "</p>\n"), in_p = 0;
			if (list_kind) bstr(b, list_kind == 1 ? "</ul>\n" : "</ol>\n"), list_kind = 0;
			if (!in_bq) bstr(b, "<blockquote>"), in_bq = 1;
			else bstr(b, "<br>");
			size_t off = trim + 1 + (trim + 1 < ll && ln[trim + 1] == ' ');
			md_inline(b, ln + off, ll - off);
			continue;
		}
		if (in_bq) bstr(b, "</blockquote>\n"), in_bq = 0;
		/* Unordered list */
		if ((ln[trim] == '-' || ln[trim] == '*') && trim + 1 < ll && ln[trim + 1] == ' ') {
			if (in_p) bstr(b, "</p>\n"), in_p = 0;
			if (list_kind == 2) bstr(b, "</ol>\n"), list_kind = 0;
			if (!list_kind) bstr(b, "<ul>\n"), list_kind = 1;
			bstr(b, "<li>"), md_inline(b, ln + trim + 2, ll - (trim + 2)), bstr(b, "</li>\n");
			continue;
		}
		/* Ordered list */
		size_t d = trim;
		while (d < ll && isdigit((unsigned char)ln[d])) d++;
		if (d > trim && d + 1 < ll && ln[d] == '.' && ln[d + 1] == ' ') {
			if (in_p) bstr(b, "</p>\n"), in_p = 0;
			if (list_kind == 1) bstr(b, "</ul>\n"), list_kind = 0;
			if (!list_kind) bstr(b, "<ol>\n"), list_kind = 2;
			bstr(b, "<li>"), md_inline(b, ln + d + 2, ll - (d + 2)), bstr(b, "</li>\n");
			continue;
		}
		if (list_kind) bstr(b, list_kind == 1 ? "</ul>\n" : "</ol>\n"), list_kind = 0;
		if (!in_p) bstr(b, "<p>"), in_p = 1;
		else bch(b, ' ');
		md_inline(b, ln + trim, ll - trim);
	}
	if (in_code) bstr(b, "</code></pre>\n");
	if (in_p) bstr(b, "</p>\n");
	if (in_bq) bstr(b, "</blockquote>\n");
	if (list_kind) bstr(b, list_kind == 1 ? "</ul>\n" : "</ol>\n");
	if (in_tbl) bstr(b, "</tbody></table></div>\n");
}

/* ---- HTML shell ------------------------------------------------------------------------------------------------- */
static void html_head(Buf *b, const char *title) {
	bstr(b, "<!doctype html><html lang=en><head><meta charset=utf-8>"
	        "<meta name=viewport content=\"width=device-width,initial-scale=1\"><title>");
	bescs(b, title);
	bstr(b, " — CyberSlate Notes</title><style>"
	        "body{font:16px/1.55 -apple-system,system-ui,sans-serif;margin:0;background:#f4f4f2;color:#111}"
	        "header{background:#111;color:#fff;padding:14px 16px;display:flex;align-items:center;justify-content:space-between;gap:10px}"
	        "header a{color:#fff;text-decoration:none;font-size:14px;padding:6px 10px;border:1px solid #555;border-radius:8px;white-space:nowrap}"
	        "header h1{margin:0;font-size:18px;overflow:hidden;text-overflow:ellipsis;white-space:nowrap;flex:1}"
	        "main{max-width:740px;margin:14px auto;padding:0 12px 32px}"
	        ".card{background:#fff;border:1px solid #ddd;border-radius:12px;padding:14px 16px;margin-bottom:14px}"
	        ".sec{font-size:12px;font-weight:700;text-transform:uppercase;letter-spacing:.05em;color:#666;margin:14px 4px 6px}"
	        ".row{display:block;text-decoration:none;color:inherit;padding:11px 4px;border-top:1px solid #eee}"
	        ".row:first-child{border-top:0}.rt{font-weight:600;font-size:16px}.rs{font-size:13px;color:#666;margin-top:2px}"
	        ".meta{font-size:13px;color:#666;margin:0 0 12px;padding-bottom:8px;border-bottom:1px solid #eee}"
	        ".md h1{font-size:22px;margin:16px 0 8px}.md h2{font-size:18px;margin:16px 0 6px}.md h3,.md h4{font-size:16px;margin:14px 0 4px}"
	        ".md p{margin:8px 0}.md ul,.md ol{padding-left:22px;margin:8px 0}.md li{margin:4px 0}"
	        ".md blockquote{margin:10px 0;padding:4px 12px;border-left:3px solid #bbb;color:#444}"
	        ".md code{font:14px ui-monospace,monospace;background:#f0f0ee;padding:1px 4px;border-radius:4px}"
	        ".md pre{background:#f0f0ee;padding:10px 12px;border-radius:8px;overflow-x:auto}.md pre code{padding:0;background:none}"
	        ".tw{overflow-x:auto;margin:10px 0}table{border-collapse:collapse;width:100%;font-size:14px}"
	        "th,td{border:1px solid #ddd;padding:6px 8px;text-align:left}th{background:#f7f7f5;font-weight:600}"
	        "hr{border:0;border-top:1px solid #ddd;margin:14px 0}.muted{color:#666;font-size:14px}"
	        ".bar{display:flex;justify-content:space-between;align-items:center;margin:8px 4px 12px;font-size:14px}"
	        ".bar a{color:#111}"
	        "</style></head><body>");
}

static void put_qs_param(Buf *b, const char *qs_suffix, const char *kv) {
	if (qs_suffix && qs_suffix[0]) bstr(b, qs_suffix), bch(b, '&'), bstr(b, kv);
	else bch(b, '?'), bstr(b, kv);
}

static int decode_rel(const char *raw, char *out, size_t cap) {
	if (!raw || !raw[0] || strlen(raw) >= cap) return 0;
	size_t ol = 0;
	const char *p = raw;
	while (*p) {
		const char *sl = strchr(p, '/');
		size_t slen = sl ? (size_t)(sl - p) : strlen(p);
		if (slen == 0 || slen >= 256) return 0;
		char seg[256];
		memcpy(seg, p, slen);
		seg[slen] = 0;
		if (!httpd_url_decode(seg)) return 0;
		if (!seg[0] || seg[0] == '.' || strchr(seg, '/') || strchr(seg, '\\')) return 0;
		for (const unsigned char *c = (const unsigned char *)seg; *c; c++)
			if (*c < 0x20 || *c == 0x7f) return 0;
		size_t dl = strlen(seg);
		if (ol + dl + 2 >= cap) return 0;
		if (ol) out[ol++] = '/';
		memcpy(out + ol, seg, dl);
		ol += dl;
		if (!sl) break;
		p = sl + 1;
	}
	out[ol] = 0;
	return ol > 0 && has_note_ext(out);
}

static void serve_index(int fd, const char *root, const char *query, const char *base,
                        const char *qs_suffix, const char *back_label) {
	int show_arch = query_flag(query, "archive");
	CabList cl = {0};
	cl.include_archive = show_arch;
	walk_cab(root, "", 0, &cl);
	if (cl.n > 1) qsort(cl.rows, (size_t)cl.n, sizeof(*cl.rows), entry_cmp);

	Buf b = {0};
	html_head(&b, "Assistant Notes");
	bstr(&b, "<header><a href=\""), bstr(&b, base), bstr(&b, "/"), bstr(&b, qs_suffix), bstr(&b, "\">&lsaquo; ");
	bescs(&b, back_label && back_label[0] ? back_label : "Back");
	bstr(&b, "</a><h1>Assistant Notes</h1></header><main>");
	bstr(&b, "<div class=bar><span class=muted>Read-only view of your Assistant cabinet</span>");
	bstr(&b, "<a href=\""), bstr(&b, base), bstr(&b, "/files/");
	if (show_arch) bstr(&b, qs_suffix), bstr(&b, "\">Hide archive</a>");
	else put_qs_param(&b, qs_suffix, "archive=1"), bstr(&b, "\">Show archive</a>");
	bstr(&b, "</div>");

	if (cl.n == 0) {
		bstr(&b, "<div class=card><p class=muted>No notes in the Assistant cabinet yet.</p></div>");
	} else {
		char cur_sec[128] = "\x01";
		int open_card = 0;
		for (int i = 0; i < cl.n; i++) {
			const CabEntry *r = &cl.rows[i];
			const char *sl = strchr(r->rel, '/');
			char sec[128];
			if (!sl) snprintf(sec, sizeof(sec), "Core");
			else {
				size_t l = (size_t)(sl - r->rel);
				if (l >= sizeof(sec)) l = sizeof(sec) - 1;
				memcpy(sec, r->rel, l);
				sec[l] = 0;
			}
			if (strcmp(sec, cur_sec)) {
				if (open_card) bstr(&b, "</div>\n");
				snprintf(cur_sec, sizeof(cur_sec), "%s", sec);
				bstr(&b, "<div class=sec>"), bescs(&b, sec), bstr(&b, "</div><div class=card>");
				open_card = 1;
			}
			char dt[32] = "";
			struct tm tm;
			if (localtime_r(&r->mtime, &tm)) strftime(dt, sizeof(dt), "%b %d, %Y", &tm);
			bstr(&b, "<a class=row href=\""), bstr(&b, base), bstr(&b, "/files/"), burl(&b, r->rel), bstr(&b, qs_suffix);
			bstr(&b, "\"><div class=rt>"), bescs(&b, r->title), bstr(&b, "</div><div class=rs>");
			bescs(&b, r->rel);
			if (dt[0]) bstr(&b, " &middot; "), bescs(&b, dt);
			bstr(&b, "</div></a>\n");
		}
		if (open_card) bstr(&b, "</div>\n");
	}
	bstr(&b, "</main></body></html>\n");
	httpd_reply(fd, 200, "text/html; charset=utf-8", b.s ? b.s : "", b.len);
	free(b.s);
	free(cl.rows);
}

static void serve_note(int fd, const char *root, const char *rel_raw, const char *query,
                       const char *base, const char *qs_suffix) {
	char rel[320], full[1024];
	if (!decode_rel(rel_raw, rel, sizeof(rel))) {
		httpd_text(fd, 404, "not found");
		return;
	}
	if (snprintf(full, sizeof(full), "%s/%s", root, rel) >= (int)sizeof(full)) {
		httpd_text(fd, 404, "not found");
		return;
	}
	int f = open_beneath(root, full, O_RDONLY | O_NONBLOCK | O_CLOEXEC, 0);
	if (f < 0) { httpd_text(fd, 404, "not found"); return; }
	struct stat st;
	if (fstat(f, &st) != 0 || !S_ISREG(st.st_mode) || st.st_size < 0 || st.st_size > CAB_MAX_BYTES) {
		close(f);
		httpd_text(fd, 404, "not found");
		return;
	}
	size_t cap = (size_t)st.st_size;
	char *raw = malloc(cap + 1);
	if (!raw) { close(f); httpd_text(fd, 500, "out of memory"); return; }
	size_t got = 0;
	while (got < cap) {
		ssize_t r = read(f, raw + got, cap - got);
		if (r <= 0) break;
		got += (size_t)r;
	}
	close(f);
	raw[got] = 0;

	if (query_flag(query, "raw")) {
		httpd_reply(fd, 200, "text/plain; charset=utf-8", raw, got);
		free(raw);
		return;
	}

	Buf b = {0};
	html_head(&b, rel);
	bstr(&b, "<header><a href=\""), bstr(&b, base), bstr(&b, "/files/"), bstr(&b, qs_suffix), bstr(&b, "\">&lsaquo; Notes</a>");
	bstr(&b, "<h1>"), bescs(&b, rel), bstr(&b, "</h1>");
	bstr(&b, "<a href=\""), bstr(&b, base), bstr(&b, "/files/"), burl(&b, rel);
	put_qs_param(&b, qs_suffix, "raw=1");
	bstr(&b, "\">Raw</a></header><main><div class=card>");
	char dt[48] = "";
	struct tm tm;
	if (localtime_r(&st.st_mtime, &tm)) strftime(dt, sizeof(dt), "%b %d, %Y %H:%M", &tm);
	bstr(&b, "<div class=meta>"), bescs(&b, rel);
	if (dt[0]) bstr(&b, " &middot; Updated "), bescs(&b, dt);
	bstr(&b, "</div><div class=md>\n");
	md_render(&b, raw, got);
	bstr(&b, "</div></div></main></body></html>\n");
	httpd_reply(fd, 200, "text/html; charset=utf-8", b.s ? b.s : "", b.len);
	free(b.s);
	free(raw);
}

int cab_web_serve(int fd, const char *rest, const char *query, const char *base,
                  const char *qs_suffix, const char *back_label) {
	if (!rest || (strcmp(rest, "/files") && strncmp(rest, "/files/", 7))) return 0;
	char root[900];
	snprintf(root, sizeof(root), "%s/assistant/cabinet", cs_home ? cs_home : "/mnt/us/cyberslate");
	const char *sub = rest + 6;
	if (*sub == '/') sub++;
	if (!*sub) serve_index(fd, root, query, base, qs_suffix ? qs_suffix : "", back_label);
	else serve_note(fd, root, sub, query, base, qs_suffix ? qs_suffix : "");
	return 1;
}
