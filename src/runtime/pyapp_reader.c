/*
 * pyapp_reader.c — SDK Reader Engine bridge, system Player-UI overlays (Light card, Voice picker,
 * Bookmark card, No-headphones card, Volume, Now Playing), and direct cyberslate-tts IPC for Python apps.
 *
 * Also registers the system's OsReader hooks so Storytime, Papers, Blank Slate, and LocalSend open
 * books directly in the Python Books/Reader app (`pyapps/reader/`).
 */
#include <dirent.h>
#include <math.h>

#include "btstate.h"
#include "media_session.h"
#include "os.h"
#include "player_ui.h"
#include "pyapp_internal.h"
#include "reader/bookcache.h"
#include "reader/reader.h"
#include "voices.h"

/* ---- active C Reader layout session (fast native FreeType layout + draw) ------------------------------------------ */
static Chapter *rd_chap;
static Layout *rd_lay;
static char rd_lay_dir[1200];
static int rd_lay_ch = -1;

static void rd_free_lay(void) {
	layout_free(rd_lay), rd_lay = NULL;
	chapter_free(rd_chap), rd_chap = NULL;
	rd_lay_dir[0] = 0, rd_lay_ch = -1;
}

void pa_reader_draw_page(int page, int ul_a, int ul_b, int bold) {
	if (!rd_lay || page < 1 || page > layout_pages(rd_lay)) return;
	int tb = text_bold;
	text_bold = bold < 0 ? 0 : bold > 5 ? 5 : bold;
	layout_draw(rd_lay, page);
	text_bold = tb;
	if (ul_a < 0 || ul_b <= ul_a) return;
	/* Draw Read Aloud underline beneath spoken sentence words ul_a..ul_b-1 on this page. */
	int nw = layout_nwords(rd_lay);
	double lx0 = 0, lx1 = 0, ly = -1, lpt = 10.5;
	int have = 0;
	for (int i = ul_a; i < ul_b && i < nw; i++) {
		LayoutWord w;
		if (!layout_word(rd_lay, i, &w) || w.page != page || w.caption || w.sup || !w.s[0]) continue;
		double ww = text_w(w.font, w.pt, w.s);
		if (have && fabs(w.y - ly) < 4.0) {
			if (w.x + ww > lx1) lx1 = w.x + ww;
		} else {
			if (have) hline(lx0, lx1, ly + line_h(SANS, lpt) - 3.0, 2.5, BLACK);
			lx0 = w.x, lx1 = w.x + ww, ly = w.y, lpt = w.pt, have = 1;
		}
	}
	if (have) hline(lx0, lx1, ly + line_h(SANS, lpt) - 3.0, 2.5, BLACK);
}

/* ---- index.tsv cache (identical format to reader_store.c: SIZE \t MTIME \t SHA \t PATH) --------------------------- */
typedef struct { long sz, mt; char sha[65]; char *path; } RdIdx;
static RdIdx *idx_rows;
static int idx_n, idx_cap;
static char idx_file[1200];
static time_t idx_mt = -1;
static off_t idx_sz = -1;

static void idx_path(char *p, size_t n) { snprintf(p, n, "%s/cache/books/index.tsv", cs_home); }
static void idx_free(void) {
	for (int i = 0; i < idx_n; i++) free(idx_rows[i].path);
	free(idx_rows), idx_rows = NULL, idx_n = idx_cap = 0;
	idx_file[0] = 0, idx_mt = -1, idx_sz = -1;
}
static void idx_sync(void) {
	char ip[1200], line[2048];
	struct stat st;
	idx_path(ip, sizeof(ip));
	if (stat(ip, &st) != 0) { if (idx_n) idx_free(); return; }
	if (!strcmp(idx_file, ip) && idx_mt == st.st_mtime && idx_sz == st.st_size) return;
	idx_free();
	FILE *f = fopen(ip, "r");
	if (!f) return;
	snprintf(idx_file, sizeof(idx_file), "%s", ip);
	idx_mt = st.st_mtime, idx_sz = st.st_size;
	while (fgets(line, sizeof(line), f)) {
		long sz, mt;
		char h[65], *p;
		if (sscanf(line, "%ld\t%ld\t%64s\t", &sz, &mt, h) != 3 || !(p = strchr(line, '\t'))) continue;
		p = strchr(p + 1, '\t'), p = p ? strchr(p + 1, '\t') : NULL;
		if (!p) continue;
		p[strcspn(p, "\n")] = 0;
		if (idx_n == idx_cap) {
			idx_cap = idx_cap ? idx_cap * 2 : 64;
			idx_rows = realloc(idx_rows, sizeof(RdIdx) * (size_t)idx_cap);
		}
		if (!idx_rows) { idx_n = idx_cap = 0; break; }
		idx_rows[idx_n].sz = sz, idx_rows[idx_n].mt = mt;
		memcpy(idx_rows[idx_n].sha, h, 65);
		idx_rows[idx_n].path = strdup(p + 1);
		idx_n++;
	}
	fclose(f);
}
static int idx_find(const char *path, long size, long mtime, char sha[65]) {
	idx_sync();
	int found = 0;
	for (int i = 0; i < idx_n; i++)
		if (idx_rows[i].sz == size && idx_rows[i].mt == mtime && idx_rows[i].path && !strcmp(idx_rows[i].path, path))
			memcpy(sha, idx_rows[i].sha, 65), found = 1;
	return found;
}
int pa_reader_cached(const char *path, char sha[65]) {
	struct stat st;
	char meta[1400];
	if (stat(path, &st) != 0 || !idx_find(path, (long)st.st_size, (long)st.st_mtime, sha)) return 0;
	snprintf(meta, sizeof(meta), "%s/cache/books/%s/meta", cs_home, sha);
	return exists(meta);
}
void pa_reader_remember(const char *path, const char *sha) {
	struct stat st;
	char ip[1200], dir[1200];
	if (stat(path, &st) != 0) return;
	snprintf(dir, sizeof(dir), "%s/cache", cs_home), mkdir(dir, 0755);
	snprintf(dir, sizeof(dir), "%s/cache/books", cs_home), mkdir(dir, 0755);
	idx_path(ip, sizeof(ip));
	FILE *f = fopen(ip, "a");
	if (f) fprintf(f, "%ld\t%ld\t%s\t%s\n", (long)st.st_size, (long)st.st_mtime, sha, path), fclose(f);
	idx_mt = -1, idx_sz = -1;
}
int pa_reader_progress(const char *sha, long *when) {
	char p[1400], b[128];
	snprintf(p, sizeof(p), "%s/books/%s.state", cs_home, sha);
	struct stat st;
	if (stat(p, &st) != 0 || read_file(p, b, sizeof(b)) <= 0) return -1;
	int ch, pg, b0, b1, pct = -1;
	float pt;
	if (sscanf(b, "%d\t%d\t%f\t%d\t%d\t%d", &ch, &pg, &pt, &b0, &b1, &pct) < 6) return -1;
	if (when) *when = (long)st.st_mtime;
	return pct;
}

/* ---- books_scan: scan books_dirs() for DRM-free books + covers + progress ---------------------------------------- */
static int is_pdf_file(const char *loc) {
	char low[1024];
	size_t n = 0;
	for (; loc[n] && n < sizeof(low) - 1; n++)
		low[n] = (char)(loc[n] >= 'A' && loc[n] <= 'Z' ? loc[n] + 32 : loc[n]);
	low[n] = 0;
	return strstr(low, ".pdf_") || (n > 4 && !strcmp(low + n - 4, ".pdf"));
}
static int is_amazon_placeholder(const char *path) {
	struct stat st;
	if (stat(path, &st) != 0 || st.st_size != 961) return 0;
	char sha[65];
	reader_sha256_file(path, sha);
	return !strcmp(sha, "63ae9f8080d631c04129de52e4525484bd1c54f4fa51c09054eff8a220388210");
}
static void clean_book_title(const char *in, char *out, size_t n) {
	char tmp[320];
	snprintf(tmp, sizeof(tmp), "%s", in);
	char *dot = strrchr(tmp, '.');
	if (dot) *dot = 0;
	char *d = strstr(tmp, " -- ");
	if (d) *d = 0;
	size_t k = 0;
	int sp = 1;
	for (const char *r = tmp; *r && k + 1 < n; r++) {
		char c = *r == '_' ? ' ' : *r;
		if (c == ' ' && sp) continue;
		sp = (c == ' ');
		out[k++] = c;
	}
	while (k > 0 && out[k - 1] == ' ') k--;
	out[k] = 0;
}
typedef struct {
	char title[240], author[160], loc[1024], thumb[1024], sha[65];
	int pct, ours;
	long recent;
} ScanBook;

static void scan_books_walk(const char *dir, int depth, ScanBook **arr, int *n, int *cap) {
	if (depth > 4) return;
	DIR *d = opendir(dir);
	if (!d) return;
	struct dirent *de;
	while ((de = readdir(d))) {
		if (de->d_name[0] == '.') continue;
		if (!strcmp(de->d_name, "dictionaries")) continue;
		size_t nl = strlen(de->d_name);
		if (nl > 4 && !strcmp(de->d_name + nl - 4, ".sdr")) continue;
		char full[1024];
		snprintf(full, sizeof(full), "%s/%s", dir, de->d_name);
		struct stat st;
		if (lstat(full, &st) != 0) continue;
		if (S_ISDIR(st.st_mode)) {
			scan_books_walk(full, depth + 1, arr, n, cap);
			continue;
		}
		if (!S_ISREG(st.st_mode) || is_pdf_file(full)) continue;
		if (!book_ingest_ext_ok(full)) continue;
		/* deduplicate by path */
		int dup = 0;
		for (int i = 0; i < *n; i++)
			if (!strcmp((*arr)[i].loc, full)) { dup = 1; break; }
		if (dup) continue;
		if (*n == *cap) {
			*cap = *cap ? *cap * 2 : 64;
			*arr = realloc(*arr, sizeof(ScanBook) * (size_t)*cap);
			if (!*arr) { *n = *cap = 0; break; }
		}
		ScanBook *b = &(*arr)[(*n)++];
		memset(b, 0, sizeof(*b));
		snprintf(b->loc, sizeof(b->loc), "%s", full);
		clean_book_title(de->d_name, b->title, sizeof(b->title));
		b->ours = 1;
		b->pct = -1;
		b->recent = (long)st.st_mtime;
		if (pa_reader_cached(full, b->sha)) {
			char mp[1200], mb[2048] = "";
			snprintf(mp, sizeof(mp), "%s/cache/books/%s/meta", cs_home, b->sha);
			if (read_file(mp, mb, sizeof(mb)) > 0) {
				char t[240] = "", au[160] = "";
				if (book_meta_get(mb, "title", t, sizeof(t)) && t[0]) snprintf(b->title, sizeof(b->title), "%s", t);
				if (book_meta_get(mb, "author", au, sizeof(au)) && au[0]) snprintf(b->author, sizeof(b->author), "%s", au);
			}
			long when = 0;
			int pct = pa_reader_progress(b->sha, &when);
			if (pct >= 0) b->pct = pct;
			if (when > b->recent) b->recent = when;
		}
		/* Cover extraction for EPUBs (cached on disk under cache/books/covers) */
		const char *ext = strrchr(full, '.');
		if (ext && !strcasecmp(ext, ".epub")) {
			char cdir[600], cp[1024];
			snprintf(cdir, sizeof(cdir), "%s/cache/books/covers", cs_home);
			if (reader_epub_cover(full, cdir, cp, sizeof(cp)) && !is_amazon_placeholder(cp))
				snprintf(b->thumb, sizeof(b->thumb), "%s", cp);
		}
	}
	closedir(d);
}

void pa_q_books_scan(PyApp *a, char **o, size_t *ol, size_t *oc) {
	if (a->vibe || pa_sandboxed()) { json_put(o, ol, oc, "[]", 2); return; }
	ScanBook *arr = NULL;
	int n = 0, cap = 0;
	char dirs[1024];
	snprintf(dirs, sizeof(dirs), "%s", books_dirs());
	for (char *sv = NULL, *d = strtok_r(dirs, " \t", &sv); d; d = strtok_r(NULL, " \t", &sv))
		scan_books_walk(d, 0, &arr, &n, &cap);
	json_put(o, ol, oc, "[", 1);
	for (int i = 0; i < n; i++) {
		if (i) json_put(o, ol, oc, ",", 1);
		char num[96];
		json_put(o, ol, oc, "{\"title\":", 9);
		json_quote(o, ol, oc, arr[i].title, strlen(arr[i].title));
		json_put(o, ol, oc, ",\"author\":", 10);
		json_quote(o, ol, oc, arr[i].author, strlen(arr[i].author));
		json_put(o, ol, oc, ",\"loc\":", 7);
		json_quote(o, ol, oc, arr[i].loc, strlen(arr[i].loc));
		json_put(o, ol, oc, ",\"thumb\":", 9);
		json_quote(o, ol, oc, arr[i].thumb, strlen(arr[i].thumb));
		json_put(o, ol, oc, ",\"sha\":", 7);
		json_quote(o, ol, oc, arr[i].sha, strlen(arr[i].sha));
		int m = snprintf(num, sizeof(num), ",\"pct\":%d,\"recent\":%ld,\"ours\":%d}", arr[i].pct, arr[i].recent, arr[i].ours);
		json_put(o, ol, oc, num, (size_t)m);
	}
	json_put(o, ol, oc, "]", 1);
	free(arr);
}

/* ---- book_open: read meta, sizes, toc for an ingested book cache dir --------------------------------------------- */
static void guess_ch_title(const char *dir, int ch, char *out, size_t n) {
	char p[1400], a[240] = "", b2[240] = "";
	snprintf(p, sizeof(p), "%s/ch/%04d.blk", dir, ch + 1);
	out[0] = 0;
	Chapter *c = chapter_load(p);
	if (!c) return;
	int got = 0;
	for (int k = 0; k < c->n && got < 2; k++) {
		if (!c->b[k].text) continue;
		char t[240];
		book_plain_buf(c->b[k].text, t, sizeof(t));
		if (!t[0]) continue;
		if (c->b[k].kind >= BK_H1 && c->b[k].kind <= BK_H3 && !got) {
			snprintf(out, n, "%s", t), chapter_free(c);
			return;
		}
		snprintf(got ? b2 : a, sizeof(a), "%s", t);
		got++;
	}
	chapter_free(c);
	if (a[0] && strlen(a) < 80) {
		if (b2[0] && strlen(a) < 28 && strlen(b2) < 60) snprintf(out, n, "%s \xc2\xb7 %s", a, b2);
		else snprintf(out, n, "%s", a);
	}
}

void pa_q_book_open(PyApp *a, const char *dir, char **o, size_t *ol, size_t *oc) {
	if (a->vibe || pa_sandboxed() || !dir || !dir[0]) { json_put(o, ol, oc, "null", 4); return; }
	char p[1400], mb[4096] = "", title[256] = "", author[256] = "", chs[32] = "";
	snprintf(p, sizeof(p), "%s/meta", dir);
	if (read_file(p, mb, sizeof(mb)) <= 0) { json_put(o, ol, oc, "null", 4); return; }
	book_meta_get(mb, "title", title, sizeof(title));
	book_meta_get(mb, "author", author, sizeof(author));
	book_meta_get(mb, "chapters", chs, sizeof(chs));
	int nc = atoi(chs);
	if (nc < 0) nc = 0;
	if (nc > 10000) nc = 10000;
	const char *sha = strrchr(dir, '/');
	sha = sha ? sha + 1 : dir;

	json_put(o, ol, oc, "{\"dir\":", 7), json_quote(o, ol, oc, dir, strlen(dir));
	json_put(o, ol, oc, ",\"sha\":", 7), json_quote(o, ol, oc, sha, strlen(sha));
	json_put(o, ol, oc, ",\"title\":", 9), json_quote(o, ol, oc, title[0] ? title : "Reader", strlen(title[0] ? title : "Reader"));
	json_put(o, ol, oc, ",\"author\":", 10), json_quote(o, ol, oc, author, strlen(author));
	char nbuf[48];
	int nn = snprintf(nbuf, sizeof(nbuf), ",\"nchapters\":%d,\"sizes\":[", nc);
	json_put(o, ol, oc, nbuf, (size_t)nn);
	for (int i = 0; i < nc; i++) {
		struct stat st;
		snprintf(p, sizeof(p), "%s/ch/%04d.blk", dir, i + 1);
		long sz = stat(p, &st) == 0 ? (long)st.st_size : 0;
		nn = snprintf(nbuf, sizeof(nbuf), "%s%ld", i ? "," : "", sz);
		json_put(o, ol, oc, nbuf, (size_t)nn);
	}
	json_put(o, ol, oc, "],\"toc\":[", 9);
	snprintf(p, sizeof(p), "%s/toc", dir);
	FILE *f = fopen(p, "r");
	int ntoc = 0;
	if (f) {
		char line[1024];
		while (fgets(line, sizeof(line), f)) {
			line[strcspn(line, "\r\n")] = 0;
			int lv = 0, ch = -1, off = 0;
			char *t1 = strchr(line, '\t');
			if (!t1) continue;
			lv = atoi(line);
			char *t2 = strchr(t1 + 1, '\t');
			if (!t2) continue;
			/* toc format: LEVEL \t CH \t OFF \t TITLE  or  LEVEL \t CH[:OFF] \t TITLE */
			ch = atoi(t1 + 1) - 1;
			char *co = strchr(t1 + 1, ':');
			if (co && co < t2) off = atoi(co + 1);
			const char *ttl = t2 + 1;
			char *t3 = strchr(t2 + 1, '\t');
			if (t3) {
				off = atoi(t2 + 1);
				ttl = t3 + 1;
			}
			if (!ttl[0]) continue;
			if (ntoc++) json_put(o, ol, oc, ",", 1);
			nn = snprintf(nbuf, sizeof(nbuf), "[%d,%d,%d,", lv, ch >= 0 && ch < nc ? ch : -1, off > 0 ? off : 0);
			json_put(o, ol, oc, nbuf, (size_t)nn);
			json_quote(o, ol, oc, ttl, strlen(ttl));
			json_put(o, ol, oc, "]", 1);
		}
		fclose(f);
	}
	if (!ntoc && nc > 0) {
		for (int i = 0; i < nc && i < 200; i++) {
			char gt[160] = "";
			guess_ch_title(dir, i, gt, sizeof(gt));
			if (!gt[0]) snprintf(gt, sizeof(gt), "Chapter %d", i + 1);
			if (ntoc++) json_put(o, ol, oc, ",", 1);
			nn = snprintf(nbuf, sizeof(nbuf), "[0,%d,0,", i);
			json_put(o, ol, oc, nbuf, (size_t)nn);
			json_quote(o, ol, oc, gt, strlen(gt));
			json_put(o, ol, oc, "]", 1);
		}
	}
	json_put(o, ol, oc, "]}", 2);
}

/* ---- book_fonts: bundled OFL book fonts + drop-in user fonts in $CYBERSLATE_HOME/fonts/ -------------------------- */
typedef struct {
	char id[48], name[48];
	char reg[600], ital[600], bold[600], bold_ital[600];
} BookFontFam;

static int bf_file_ok(const char *p) {
	struct stat st;
	return p && p[0] && !stat(p, &st) && S_ISREG(st.st_mode) && st.st_size > 1024;
}

static void bf_add_dir_fonts(const char *dir, BookFontFam *out, int *n, int cap) {
	DIR *d = opendir(dir);
	if (!d) return;
	struct dirent *de;
	while ((de = readdir(d))) {
		const char *fn = de->d_name;
		if (fn[0] == '.') continue;
		const char *dot = strrchr(fn, '.');
		if (!dot || (strcasecmp(dot, ".ttf") && strcasecmp(dot, ".otf"))) continue;
		char full[600];
		snprintf(full, sizeof(full), "%s/%s", dir, fn);
		if (!bf_file_ok(full)) continue;

		/* Extract family stem & style suffix (-Regular, -Italic, -Bold, -BoldItalic, _Rg, etc.) */
		char stem[96];
		size_t sl = (size_t)(dot - fn);
		if (sl >= sizeof(stem)) sl = sizeof(stem) - 1;
		memcpy(stem, fn, sl);
		stem[sl] = 0;

		int style = 0; /* 0=reg, 1=ital, 2=bold, 3=bold_ital */
		static const struct { const char *sfx; int st; } S[] = {
			{"-BoldItalic", 3}, {"-BoldOblique", 3}, {"_Bold_Italic", 3}, {"_BdIt", 3}, {"BoldItalic", 3},
			{"-Regular", 0}, {"_Rg", 0}, {"-Medium", 0}, {"_Medium", 0},
			{"-Italic", 1}, {"-Oblique", 1}, {"_RgIt", 1}, {"Italic", 1},
			{"-Bold", 2}, {"_Bd", 2}, {"Bold", 2},
		};
		for (size_t k = 0; k < sizeof(S) / sizeof(S[0]); k++) {
			size_t kl = strlen(S[k].sfx);
			if (sl > kl && !strcasecmp(stem + sl - kl, S[k].sfx)) {
				stem[sl - kl] = 0;
				style = S[k].st;
				break;
			}
		}
		if (!stem[0]) continue;

		char id[48];
		size_t il = 0;
		for (const char *p = stem; *p && il + 1 < sizeof(id); p++) {
			unsigned char c = (unsigned char)*p;
			if ((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9')) id[il++] = (char)c;
			else if (c >= 'A' && c <= 'Z') id[il++] = (char)(c + 32);
			else if (c == '-' || c == '_' || c == ' ') id[il++] = '-';
		}
		id[il] = 0;
		if (!id[0]) continue;

		int idx = -1;
		for (int i = 0; i < *n; i++)
			if (!strcmp(out[i].id, id)) { idx = i; break; }
		if (idx < 0) {
			if (*n >= cap) continue;
			idx = (*n)++;
			memset(&out[idx], 0, sizeof(out[idx]));
			snprintf(out[idx].id, sizeof(out[idx].id), "%s", id);
			/* Pretty display name: insert spaces in CamelCase ("AtkinsonHyperlegible" -> "Atkinson") */
			if (!strcasecmp(stem, "AtkinsonHyperlegible")) snprintf(out[idx].name, sizeof(out[idx].name), "Atkinson");
			else if (!strcasecmp(stem, "OpenDyslexic")) snprintf(out[idx].name, sizeof(out[idx].name), "Dyslexic");
			else snprintf(out[idx].name, sizeof(out[idx].name), "%s", stem);
		}
		if (style == 0 && !out[idx].reg[0]) snprintf(out[idx].reg, sizeof(out[idx].reg), "%s", full);
		else if (style == 1 && !out[idx].ital[0]) snprintf(out[idx].ital, sizeof(out[idx].ital), "%s", full);
		else if (style == 2 && !out[idx].bold[0]) snprintf(out[idx].bold, sizeof(out[idx].bold), "%s", full);
		else if (style == 3 && !out[idx].bold_ital[0]) snprintf(out[idx].bold_ital, sizeof(out[idx].bold_ital), "%s", full);
	}
	closedir(d);
}

static int bf_scan_all(BookFontFam *out, int cap) {
	int n = 0;
	/* Curated bundled OFL reading faces in deliberate order */
	static const struct { const char *id, *name, *r, *i, *b, *bi; } B[] = {
		{"vollkorn", "Vollkorn", "Vollkorn-Regular.ttf", "Vollkorn-Italic.ttf", "Vollkorn-Bold.ttf", "Vollkorn-BoldItalic.ttf"},
		{"bitter", "Bitter", "Bitter-Regular.ttf", "Bitter-Italic.ttf", "Bitter-Bold.ttf", "Bitter-BoldItalic.ttf"},
		{"plex-serif", "Plex Serif", "plex-serif", "", "", ""},
		{"atkinson", "Atkinson", "AtkinsonHyperlegible-Regular.ttf", "AtkinsonHyperlegible-Italic.ttf", "AtkinsonHyperlegible-Bold.ttf", "AtkinsonHyperlegible-BoldItalic.ttf"},
		{"plex-sans", "Plex Sans", "plex-sans", "", "", ""},
		{"opendyslexic", "Dyslexic", "OpenDyslexic-Regular.otf", "OpenDyslexic-Italic.otf", "OpenDyslexic-Bold.otf", "OpenDyslexic-BoldItalic.otf"},
	};
	for (size_t k = 0; k < sizeof(B) / sizeof(B[0]) && n < cap; k++) {
		BookFontFam f;
		memset(&f, 0, sizeof(f));
		snprintf(f.id, sizeof(f.id), "%s", B[k].id);
		snprintf(f.name, sizeof(f.name), "%s", B[k].name);
		if (!strcmp(B[k].r, "plex-serif") || !strcmp(B[k].r, "plex-sans")) {
			snprintf(f.reg, sizeof(f.reg), "%s", B[k].r);
			out[n++] = f;
			continue;
		}
		snprintf(f.reg, sizeof(f.reg), "%s/fonts/books/%s", cs_dir, B[k].r);
		if (!bf_file_ok(f.reg)) continue;
		if (B[k].i[0]) snprintf(f.ital, sizeof(f.ital), "%s/fonts/books/%s", cs_dir, B[k].i);
		if (B[k].b[0]) snprintf(f.bold, sizeof(f.bold), "%s/fonts/books/%s", cs_dir, B[k].b);
		if (B[k].bi[0]) snprintf(f.bold_ital, sizeof(f.bold_ital), "%s/fonts/books/%s", cs_dir, B[k].bi);
		out[n++] = f;
	}
	/* Also discover any user-dropped custom fonts in $CYBERSLATE_HOME/fonts/ (e.g. Bookerly, Literata, Palatino) */
	char udir[600];
	snprintf(udir, sizeof(udir), "%s/fonts", cs_home);
	bf_add_dir_fonts(udir, out, &n, cap);
	snprintf(udir, sizeof(udir), "%s/fonts/books", cs_dir);
	bf_add_dir_fonts(udir, out, &n, cap);
	/* Keep only families that have a valid Regular face */
	int keep = 0;
	for (int i = 0; i < n; i++)
		if (out[i].reg[0]) out[keep++] = out[i];
	return keep;
}

void pa_q_book_fonts(PyApp *a, char **o, size_t *ol, size_t *oc) {
	if (a->vibe || pa_sandboxed()) { json_put(o, ol, oc, "[]", 2); return; }
	BookFontFam fams[24];
	int n = bf_scan_all(fams, 24);
	json_put(o, ol, oc, "[", 1);
	for (int i = 0; i < n; i++) {
		if (i) json_put(o, ol, oc, ",", 1);
		json_put(o, ol, oc, "{\"id\":", 6), json_quote(o, ol, oc, fams[i].id, strlen(fams[i].id));
		json_put(o, ol, oc, ",\"name\":", 8), json_quote(o, ol, oc, fams[i].name, strlen(fams[i].name));
		json_put(o, ol, oc, ",\"path\":", 8), json_quote(o, ol, oc, fams[i].reg, strlen(fams[i].reg));
		json_put(o, ol, oc, "}", 1);
	}
	json_put(o, ol, oc, "]", 1);
}

/* ---- book_layout: load chapter & lay out with Knuth-Plass + Liang hyphenation in C ------------------------------ */
void pa_q_book_layout(PyApp *a, const char *l, const jtok *t, int ai, char **o, size_t *ol, size_t *oc) {
	if (a->vibe || pa_sandboxed()) { json_put(o, ol, oc, "null", 4); return; }
	/* args: [dir, ch, pt, serif, spacing, margin_x, justify, top, bottom, font_id?, hyphen?, cols?, para_gap?, theme?] */
	int e0 = json_at(t, ai, 0), e1 = json_at(t, ai, 1), e2 = json_at(t, ai, 2);
	int e3 = json_at(t, ai, 3), e4 = json_at(t, ai, 4), e5 = json_at(t, ai, 5);
	int e6 = json_at(t, ai, 6), e7 = json_at(t, ai, 7), e8 = json_at(t, ai, 8);
	int e9 = json_at(t, ai, 9), e10 = json_at(t, ai, 10), e11 = json_at(t, ai, 11);
	int e12 = json_at(t, ai, 12), e13 = json_at(t, ai, 13);
	if (e0 < 0 || e1 < 0) { json_put(o, ol, oc, "null", 4); return; }
	char dir[1200] = "", font_id[48] = "";
	json_str(l, t, e0, dir, sizeof(dir));
	int ch = (int)json_int(l, t, e1);
	double pt = e2 >= 0 ? strtod(l + t[e2].start, NULL) : 10.5;
	int serif = e3 >= 0 ? (int)json_int(l, t, e3) : 1;
	double spacing = e4 >= 0 ? strtod(l + t[e4].start, NULL) : 1.24;
	double mx = e5 >= 0 ? strtod(l + t[e5].start, NULL) : 64.0;
	int justify = e6 >= 0 ? (int)json_int(l, t, e6) : 1;
	double top_y = e7 >= 0 ? strtod(l + t[e7].start, NULL) : 40.0;
	double bot_y = e8 >= 0 ? strtod(l + t[e8].start, NULL) : DH - 58.0;
	if (e9 >= 0 && t[e9].type == J_STR) json_str(l, t, e9, font_id, sizeof(font_id));
	int hyphen = e10 >= 0 ? (int)json_int(l, t, e10) : 1;
	int cols = e11 >= 0 ? (int)json_int(l, t, e11) : 1;
	int para_gap = e12 >= 0 ? (int)json_int(l, t, e12) : 0;
	int theme = e13 >= 0 ? (int)json_int(l, t, e13) : 0;

	/* Load requested reading font family into BOOK_R..BOOK_BI slots (no-op if unchanged) */
	if (font_id[0]) {
		BookFontFam fams[24];
		int nf = bf_scan_all(fams, 24);
		for (int i = 0; i < nf; i++) {
			if (!strcmp(fams[i].id, font_id)) {
				if (book_font_load(fams[i].reg, fams[i].ital, fams[i].bold, fams[i].bold_ital) == 0)
					serif = 2;
				break;
			}
		}
	}

	if (!rd_chap || strcmp(rd_lay_dir, dir) || rd_lay_ch != ch) {
		rd_free_lay();
		char p[1400];
		snprintf(p, sizeof(p), "%s/ch/%04d.blk", dir, ch + 1);
		rd_chap = chapter_load(p);
		if (!rd_chap) { json_put(o, ol, oc, "null", 4); return; }
		snprintf(rd_lay_dir, sizeof(rd_lay_dir), "%s", dir);
		rd_lay_ch = ch;
	}
	layout_free(rd_lay), rd_lay = NULL;
	LayoutOpts opt = {
		.pt = pt, .x = mx, .w = DW - 2 * mx, .top = top_y, .bottom = bot_y,
		.justify = justify, .serif = serif, .spacing = spacing, .dir = dir,
		.hyphen = hyphen, .cols = cols, .para_gap = para_gap, .theme = theme,
	};
	rd_lay = layout_chapter(rd_chap, &opt);
	if (!rd_lay) { json_put(o, ol, oc, "null", 4); return; }

	int np = layout_pages(rd_lay), nw = layout_nwords(rd_lay);
	char b[96];
	int n = snprintf(b, sizeof(b), "{\"npages\":%d,\"nwords\":%d,\"nblocks\":%d,\"pages\":[", np, nw, rd_chap->n);
	json_put(o, ol, oc, b, (size_t)n);
	for (int p = 1; p <= np; p++) {
		int b0 = layout_page_first_block(rd_lay, p);
		int b1 = layout_page_last_block(rd_lay, p);
		n = snprintf(b, sizeof(b), "%s[%d,%d]", p > 1 ? "," : "", b0, b1);
		json_put(o, ol, oc, b, (size_t)n);
	}
	json_put(o, ol, oc, "]}", 2);
}

/* ---- book_words: positioned words from active Layout for Read Aloud TTS ------------------------------------------ */
void pa_q_book_words(PyApp *a, int from, int count, char **o, size_t *ol, size_t *oc) {
	if (a->vibe || pa_sandboxed() || !rd_lay) { json_put(o, ol, oc, "[]", 2); return; }
	int nw = layout_nwords(rd_lay);
	if (from < 0) from = 0;
	if (count <= 0 || count > 2000) count = 500;
	json_put(o, ol, oc, "[", 1);
	int emitted = 0;
	for (int i = from; i < nw && emitted < count; i++) {
		LayoutWord w;
		if (!layout_word(rd_lay, i, &w)) break;
		if (emitted++) json_put(o, ol, oc, ",", 1);
		char b[96];
		int n = snprintf(b, sizeof(b), "[%d,%d,%d,%d,%d,%d,%d,", i, w.page, w.blk, w.gap, w.sup, w.caption, w.kind);
		json_put(o, ol, oc, b, (size_t)n);
		json_quote(o, ol, oc, w.s ? w.s : "", w.s ? strlen(w.s) : 0);
		json_put(o, ol, oc, "]", 1);
	}
	json_put(o, ol, oc, "]", 1);
}

/* ---- book_find: locate quote or chapter title in book cache dir -------------------------------------------------- */
static void norm_alnum(const char *s, char *out, size_t n) {
	size_t k = 0;
	int sp = 1;
	for (; s && *s && k + 1 < n; s++) {
		unsigned char c = (unsigned char)*s;
		if ((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9')) out[k++] = (char)c, sp = 0;
		else if (c >= 'A' && c <= 'Z') out[k++] = (char)(c + 32), sp = 0;
		else if (!sp) out[k++] = ' ', sp = 1;
	}
	while (k > 0 && out[k - 1] == ' ') k--;
	out[k] = 0;
}
void pa_q_book_find(PyApp *a, const char *dir, const char *quote, const char *ch_title, char **o, size_t *ol, size_t *oc) {
	if (a->vibe || pa_sandboxed() || !dir || !dir[0]) { json_put(o, ol, oc, "null", 4); return; }
	char mp[1400], mb[2048] = "";
	snprintf(mp, sizeof(mp), "%s/meta", dir);
	int nc = 0;
	if (read_file(mp, mb, sizeof(mb)) > 0) {
		const char *p = strstr(mb, "chapters=");
		if (p) nc = atoi(p + 9);
	}
	char nq[120] = "", nch[120] = "";
	if (quote && quote[0]) {
		norm_alnum(quote, nq, sizeof(nq));
		if (strlen(nq) > 48) {
			nq[48] = 0;
			char *sp = strrchr(nq, ' ');
			if (sp && sp - nq >= 24) *sp = 0;
		}
	}
	if (ch_title && ch_title[0]) norm_alnum(ch_title, nch, sizeof(nch));
	int hit_ch = -1, hit_blk = 0;
	if (nc > 0 && (nq[0] || nch[0])) {
		char *nb = malloc(4096);
		if (nb) {
			for (int pass = 0; pass < 2 && hit_ch < 0; pass++) {
				const char *needle = pass == 0 ? nq : nch;
				if (!needle[0] || strlen(needle) < 4) continue;
				for (int ch = 0; ch < nc && hit_ch < 0; ch++) {
					char cp[1400];
					snprintf(cp, sizeof(cp), "%s/ch/%04d.blk", dir, ch + 1);
					Chapter *c = chapter_load(cp);
					if (!c) continue;
					for (int k = 0; k < c->n && hit_ch < 0; k++) {
						Block *bk = &c->b[k];
						if (!bk->text) continue;
						if (pass == 1 && !(bk->kind >= BK_H1 && bk->kind <= BK_H6) && strlen(bk->text) > 140) continue;
						norm_alnum(bk->text, nb, 4096);
						if (strstr(nb, needle)) hit_ch = ch, hit_blk = k;
					}
					chapter_free(c);
				}
			}
			free(nb);
		}
	}
	if (hit_ch < 0) { json_put(o, ol, oc, "null", 4); return; }
	char b[64];
	int n = snprintf(b, sizeof(b), "[%d,%d]", hit_ch, hit_blk);
	json_put(o, ol, oc, b, (size_t)n);
}

/* ---- book_voices: studio availability, salli availability, voice name lookup ------------------------------------- */
void pa_q_book_voices(PyApp *a, const char *nar_id, const char *chr_id, char **o, size_t *ol, size_t *oc) {
	if (a->vibe || pa_sandboxed()) { json_put(o, ol, oc, "{}", 2); return; }
	char j[700], m[700];
	int salli = voice_files(1, j, sizeof(j), m, sizeof(m)) && voice_files(0, j, sizeof(j), m, sizeof(m));
	int st = studio_here();
	const char *nn = (nar_id && nar_id[0]) ? studio_voice_name(nar_id) : "George";
	const char *cn = (chr_id && chr_id[0]) ? studio_voice_name(chr_id) : "Emma";
	char b[96];
	int n = snprintf(b, sizeof(b), "{\"studio\":%d,\"salli\":%d,\"nar_name\":", st, salli);
	json_put(o, ol, oc, b, (size_t)n);
	json_quote(o, ol, oc, nn, strlen(nn));
	json_put(o, ol, oc, ",\"chr_name\":", 12);
	json_quote(o, ol, oc, cn, strlen(cn));
	json_put(o, ol, oc, "}", 1);
}

/* ---- async book_ingest job (device book path -> cache/books/<sha>) ----------------------------------------------- */
typedef struct {
	PyApp *a;
	long id;
	unsigned gen;
	char path[1200];
	long sz, mt;
} IngestJob;

static void rd_ingest_done(int st, const char *out, void *ctx) {
	IngestJob *j = (IngestJob *)ctx;
	PyApp *a = j->a;
	char sha[65] = "", dir[1300] = "";
	const char *h = out ? strstr(out, "sha256: ") : NULL;
	if (h) snprintf(sha, sizeof(sha), "%.64s", h + 8);
	if (st == 0 && strlen(sha) == 64) {
		pa_reader_remember(j->path, sha);
		snprintf(dir, sizeof(dir), "%s/cache/books/%s", cs_home, sha);
	}
	if (a && a->state == PA_RUNNING && pa_alive(a) && a->jobs_gen == j->gen) {
		char *o = NULL, hd[96];
		size_t ol = 0, oc = 0;
		int ok = (st == 0 && dir[0]);
		int n = snprintf(hd, sizeof(hd), "{\"ev\":\"job\",\"id\":%ld,\"status\":%d,\"out\":", j->id, ok ? 0 : 1);
		json_put(&o, &ol, &oc, hd, (size_t)n);
		if (ok) {
			json_quote(&o, &ol, &oc, dir, strlen(dir));
		} else {
			char why[300];
			const char *r = out ? strstr(out, "REFUSED: ") : NULL;
			if (r) snprintf(why, sizeof(why), "Our reader can't open this book: %.*s", (int)strcspn(r + 9, "\n"), r + 9);
			else snprintf(why, sizeof(why), "Our reader couldn't read this book.");
			json_quote(&o, &ol, &oc, why, strlen(why));
		}
		json_put(&o, &ol, &oc, "}", 1);
		if (o) pa_send_json(a, o), free(o);
	}
	free(j);
}

void pa_start_book_ingest(PyApp *a, const char *l, const jtok *t) {
	int ik = json_get(l, t, 0, "id"), pk = json_get(l, t, 0, "path");
	if (ik < 0 || pk < 0) return;
	long id = (long)json_int(l, t, ik);
	char path[1200] = "";
	json_str(l, t, pk, path, sizeof(path));
	if (a->vibe || pa_sandboxed() || !path[0] || strstr(path, "..")) {
		char *o = NULL, b[120];
		size_t ol = 0, oc = 0;
		int n = snprintf(b, sizeof(b), "{\"ev\":\"job\",\"id\":%ld,\"status\":1,\"out\":\"Invalid path\"}", id);
		json_put(&o, &ol, &oc, b, (size_t)n);
		if (o) pa_send_json(a, o), free(o);
		return;
	}
	char sha[65] = "";
	if (pa_reader_cached(path, sha)) {
		char dir[1300], hd[96];
		snprintf(dir, sizeof(dir), "%s/cache/books/%s", cs_home, sha);
		char *o = NULL;
		size_t ol = 0, oc = 0;
		int n = snprintf(hd, sizeof(hd), "{\"ev\":\"job\",\"id\":%ld,\"status\":0,\"out\":", id);
		json_put(&o, &ol, &oc, hd, (size_t)n);
		json_quote(&o, &ol, &oc, dir, strlen(dir));
		json_put(&o, &ol, &oc, "}", 1);
		if (o) pa_send_json(a, o), free(o);
		return;
	}
	struct stat st;
	if (stat(path, &st) != 0) {
		char *o = NULL, b[120];
		size_t ol = 0, oc = 0;
		int n = snprintf(b, sizeof(b), "{\"ev\":\"job\",\"id\":%ld,\"status\":1,\"out\":\"Book file not found\"}", id);
		json_put(&o, &ol, &oc, b, (size_t)n);
		if (o) pa_send_json(a, o), free(o);
		return;
	}
	IngestJob *j = calloc(1, sizeof(*j));
	if (!j) return;
	j->a = a, j->id = id, j->gen = a->jobs_gen, j->sz = (long)st.st_size, j->mt = (long)st.st_mtime;
	snprintf(j->path, sizeof(j->path), "%s", path);
	char cache[1200], ca[1300], mk[1400];
	snprintf(cache, sizeof(cache), "%s/cache/books", cs_home);
	sh_quote(ca, sizeof(ca), cache);
	snprintf(mk, sizeof(mk), "mkdir -p %s", ca);
	os_sub(mk, (const char *const[]){"reader-ingest", path, cache, NULL}, rd_ingest_done, j);
}

void pa_book_delete(PyApp *a, const char *l, const jtok *t) {
	if (a->vibe || pa_sandboxed()) return;
	int pk = json_get(l, t, 0, "path"), sk = json_get(l, t, 0, "sha");
	char path[1200] = "", sha[65] = "";
	if (pk >= 0) json_str(l, t, pk, path, sizeof(path));
	if (sk >= 0) json_str(l, t, sk, sha, sizeof(sha));
	if (path[0] && !strstr(path, "..")) {
		/* Verify path lives under one of books_dirs() before unlinking */
		char dirs[1024];
		snprintf(dirs, sizeof(dirs), "%s", books_dirs());
		int allowed = 0;
		for (char *sv = NULL, *d = strtok_r(dirs, " \t", &sv); d; d = strtok_r(NULL, " \t", &sv)) {
			size_t dl = strlen(d);
			if (!strncmp(path, d, dl) && path[dl] == '/') { allowed = 1; break; }
		}
		if (allowed) {
			if (unlink(path) == 0) pa_log(a, "books: deleted %s", path);
		}
	}
	if (sha[0] && strlen(sha) == 64) {
		char sp[1400];
		snprintf(sp, sizeof(sp), "%s/books/%s.state", cs_home, sha);
		unlink(sp);
	}
}

/* ---- System UI overlay bridges (Light card, Voice picker, Bookmark card, No-headphones card) --------------------- */
static double pa_lc_y = HEADER_H + 16;
static void pa_lc_enter(void) { os_light_card_open(); }
static Rect pa_lc_area(void) { return os_light_card_area(pa_lc_y); }
static void pa_lc_draw(void) { os_light_card_draw(pa_lc_y); }
static void pa_lc_event(const Ev *e) {
	if (e->type == EV_TAP && !os_light_card_event(e)) pop();
}
static Screen pa_light_screen = {.name = "light", .enter = pa_lc_enter, .draw = pa_lc_draw, .event = pa_lc_event,
				 .overlay = 1, .area = pa_lc_area};

void pa_open_light_card(PyApp *a, double y) {
	if (!a->visible || pa_sandboxed()) return;
	pa_lc_y = y > 0 ? y : (HEADER_H + 16);
	if (top() != &pa_light_screen) push(&pa_light_screen);
}

/* Voice picker overlay (voice_pick -> ev:"voice_pick") */
static PyApp *pa_vp_app;
static char pa_vp_title[80], pa_vp_cur[64], pa_vp_note[160];
static void pa_vp_say(const char *what, const char *id, const char *name) {
	if (!pa_vp_app || !pa_alive(pa_vp_app)) return;
	char *o = NULL;
	size_t ol = 0, oc = 0;
	json_put(&o, &ol, &oc, "{\"ev\":\"voice_pick\",\"what\":", 26);
	json_quote(&o, &ol, &oc, what, strlen(what));
	json_put(&o, &ol, &oc, ",\"id\":", 6);
	json_quote(&o, &ol, &oc, id ? id : "", id ? strlen(id) : 0);
	json_put(&o, &ol, &oc, ",\"name\":", 8);
	json_quote(&o, &ol, &oc, name ? name : "", name ? strlen(name) : 0);
	json_put(&o, &ol, &oc, "}", 1);
	if (o) pa_send_json(pa_vp_app, o), free(o);
}
static void pa_vp_picked(const char *id) {
	const StudioVoice *v = id ? studio_voice(id) : NULL;
	const char *nm = v ? v->name : (id ? studio_voice_name(id) : "");
	if (id && !studio_voice_kokoro(id) && strncmp(id, "kindle:", 7)) {
		char note[180];
		snprintf(note, sizeof(note), "%s: a cloned voice's first words take a few seconds.", nm);
		voice_pick_say(note);
	} else {
		voice_pick_say("");
	}
	pa_vp_say("pick", id ? id : "", nm);
}
static void pa_vp_done(void) {
	pa_vp_say("done", "", "");
	pa_vp_app = NULL;
}
void pa_voice_pick_ex(PyApp *a, const char *l, const jtok *t) {
	if (!a->visible || pa_sandboxed()) return;
	int tk = json_get(l, t, 0, "title"), ck = json_get(l, t, 0, "cur"), nk = json_get(l, t, 0, "note"), ok = json_get(l, t, 0, "own");
	pa_vp_title[0] = pa_vp_cur[0] = pa_vp_note[0] = 0;
	if (tk >= 0) json_str(l, t, tk, pa_vp_title, sizeof(pa_vp_title));
	if (ck >= 0) json_str(l, t, ck, pa_vp_cur, sizeof(pa_vp_cur));
	if (nk >= 0) json_str(l, t, nk, pa_vp_note, sizeof(pa_vp_note));
	int own = ok >= 0 ? (int)json_int(l, t, ok) : 0;
	pa_vp_app = a;
	voice_pick(&(VoicePick){
		.title = pa_vp_title[0] ? pa_vp_title : "Voice",
		.cur = pa_vp_cur,
		.studio = own ? 0 : 1,
		.chose = pa_vp_picked,
		.left = pa_vp_done,
	});
	if (pa_vp_note[0]) voice_pick_say(pa_vp_note);
}

/* Bookmark card overlay (player_mark_card -> ev:"player_mark") */
static PyApp *pa_pm_app;
static int pa_pm_playing;
static int pa_pm_state(void) { return pa_pm_playing ? 1 : 0; }
static void pa_pm_emit(const char *what, const char *text) {
	if (!pa_pm_app || !pa_alive(pa_pm_app)) return;
	char *o = NULL;
	size_t ol = 0, oc = 0;
	json_put(&o, &ol, &oc, "{\"ev\":\"player_mark\",\"what\":", 27);
	json_quote(&o, &ol, &oc, what, strlen(what));
	if (text) {
		json_put(&o, &ol, &oc, ",\"text\":", 8);
		json_quote(&o, &ol, &oc, text, strlen(text));
	}
	json_put(&o, &ol, &oc, "}", 1);
	if (o) pa_send_json(pa_pm_app, o), free(o);
}
static void pa_pm_toggle(void) {
	pa_pm_playing = !pa_pm_playing;
	pa_pm_emit("toggle", NULL);
}
static void pa_pm_undo(void) { pa_pm_emit("undo", NULL); }
static void pa_pm_note(const char *text) { pa_pm_emit("note", text ? text : ""); }

void pa_open_player_mark(PyApp *a, const char *l, const jtok *t) {
	if (!a->visible || pa_sandboxed()) return;
	int wk = json_get(l, t, 0, "when"), pk = json_get(l, t, 0, "playing");
	char when[80] = "";
	if (wk >= 0) json_str(l, t, wk, when, sizeof(when));
	pa_pm_app = a;
	pa_pm_playing = pk >= 0 ? (int)json_int(l, t, pk) : 0;
	player_mark_card(when, pa_pm_state, pa_pm_toggle, pa_pm_undo, pa_pm_note);
}

/* No-headphones card overlay (OutCard) */
static int pa_oc_lost, pa_oc_want, pa_oc_shown;
static double pa_oc_asked;
static char pa_oc_who[32] = "listen";
static char pa_oc_paused[160] = "Listening is paused. This slate plays only through Bluetooth headphones.";
static char pa_oc_waiting[160] = "This slate plays only through Bluetooth headphones. Listening starts when they connect.";
static OutCard pa_oc = {.who = pa_oc_who, .paused = pa_oc_paused, .waiting = pa_oc_waiting,
			.lost = &pa_oc_lost, .want = &pa_oc_want, .asked = &pa_oc_asked};
static Rect pa_oc_area(void) { return out_card_area(); }
static void pa_oc_draw(void) { pa_oc_shown = out_card_look(&pa_oc); out_card_draw(&pa_oc); }
static void pa_oc_event(const Ev *e) { out_card_event(&pa_oc, e); }
static void pa_oc_tick(void) {
	if (out_card_look(&pa_oc) != pa_oc_shown && !redraw_pending()) redraw(RD_FAST);
}
static Screen pa_rd_out_screen = {.name = "no-headphones", .draw = pa_oc_draw, .event = pa_oc_event,
				  .overlay = 1, .area = pa_oc_area, .blur = 1, .tick = pa_oc_tick, .tick_ms = 500};

void pa_open_out_card(PyApp *a, const char *l, const jtok *t) {
	if (!a->visible || pa_sandboxed()) return;
	int wk = json_get(l, t, 0, "who"), lk = json_get(l, t, 0, "lost");
	int pk = json_get(l, t, 0, "paused"), tk = json_get(l, t, 0, "waiting"), nk = json_get(l, t, 0, "name");
	if (wk >= 0) json_str(l, t, wk, pa_oc_who, sizeof(pa_oc_who));
	if (pk >= 0) json_str(l, t, pk, pa_oc_paused, sizeof(pa_oc_paused));
	if (tk >= 0) json_str(l, t, tk, pa_oc_waiting, sizeof(pa_oc_waiting));
	if (nk >= 0) {
		static char sc_nm[40];
		json_str(l, t, nk, sc_nm, sizeof(sc_nm));
		pa_rd_out_screen.name = sc_nm[0] ? sc_nm : "no-headphones";
	} else pa_rd_out_screen.name = "no-headphones";
	pa_oc_lost = lk >= 0 ? (int)json_int(l, t, lk) : 0;
	out_card_auto(&pa_oc);
	if (top() == &pa_rd_out_screen) redraw(RD_FAST);
	else push(&pa_rd_out_screen);
}
void pa_close_out_card(void) {
	if (top() == &pa_rd_out_screen) pop();
}

/* ---- Direct cyberslate-tts helper IPC (pa_tts_start / send / stop) ----------------------------------------------- */
static Helper pa_tts_h = HELPER_INIT;
static PyApp *pa_tts_app;

static void pa_tts_line(char *l) {
	PyApp *a = pa_tts_app;
	if (!a || !pa_alive(a)) return;
	char *o = NULL;
	size_t ol = 0, oc = 0;
	json_put(&o, &ol, &oc, "{\"ev\":\"tts\",\"line\":", 19);
	json_quote(&o, &ol, &oc, l, strlen(l));
	json_put(&o, &ol, &oc, "}", 1);
	if (o) pa_send_json(a, o), free(o);
}
static void pa_tts_poll(void) {
	if (helper_poll(&pa_tts_h, pa_tts_line) < 0) {
		PyApp *a = pa_tts_app;
		helper_stop(&pa_tts_h);
		pa_tts_app = NULL;
		if (a && pa_alive(a)) pa_send_json(a, "{\"ev\":\"tts\",\"line\":\"ended\"}");
	}
}
void pa_tts_stop_any(void) {
	if (helper_running(&pa_tts_h)) helper_stop(&pa_tts_h);
	pa_tts_app = NULL;
}
int pa_tts_active_for(const PyApp *a) { return pa_tts_app == a && helper_running(&pa_tts_h); }

void pa_tts_start(PyApp *a, const char *l, const jtok *t) {
	if (a->vibe || pa_sandboxed()) return;
	pa_tts_stop_any();
	const char *cmd = getenv("CYBERSLATE_READER_TTS");
	if (!cmd || !*cmd) cmd = getenv("CYBERSLATE_TTS_CMD");
	if (!cmd || !*cmd) cmd = speak_cmd;
	if (!cmd || !*cmd) {
		pa_send_json(a, "{\"ev\":\"tts\",\"line\":\"err no voice program\"}");
		return;
	}
	int sk = json_get(l, t, 0, "sha"), stk = json_get(l, t, 0, "studio");
	int nk = json_get(l, t, 0, "narrator"), v2k = json_get(l, t, 0, "voice2");
	char sha[80] = "";
	if (sk >= 0) json_str(l, t, sk, sha, sizeof(sha));
	int use_st = stk >= 0 && json_int(l, t, stk) && studio_here();
	int nar = nk >= 0 ? (int)json_int(l, t, nk) : 0;
	int v2 = v2k >= 0 ? (int)json_int(l, t, v2k) : 0;

	char vd[1400] = "";
	if (use_st && sha[0]) {
		snprintf(vd, sizeof(vd), "%s/voice", cs_home), mkdir(vd, 0755);
		snprintf(vd, sizeof(vd), "%s/voice/%s", cs_home, sha);
	}
	char sv[700] = "", sa[700] = "", jv[700] = "", ja[700] = "";
	voice_files(1, sv, sizeof(sv), sa, sizeof(sa));
	if (!voice_files(0, jv, sizeof(jv), ja, sizeof(ja))) nar = 1;
	const char *env[16];
	int k = 0;
	env[k++] = "TTS_VOICE", env[k++] = nar ? sv : jv;
	env[k++] = "TTS_ADDON", env[k++] = nar ? sa : ja;
	if (v2) {
		env[k++] = "TTS_VOICE2", env[k++] = nar ? jv : sv;
		env[k++] = "TTS_ADDON2", env[k++] = nar ? ja : sa;
	}
	const char *url = NULL, *key = NULL;
	if (vd[0] && studio_voice_key(&url, &key)) {
		env[k++] = "TTS_CLOUD_URL", env[k++] = url;
		env[k++] = "TTS_CLOUD_KEY", env[k++] = key;
		env[k++] = "TTS_CLOUD_DIR", env[k++] = vd;
	}
	env[k] = NULL;
	char *const av[] = {(char *)cmd, NULL};
	if (!helper_start(&pa_tts_h, av, env)) {
		pa_send_json(a, "{\"ev\":\"tts\",\"line\":\"err failed to start voice program\"}");
		return;
	}
	pa_tts_app = a;
	helper_watch(&pa_tts_h, pa_tts_poll);
	logm("listen: %s started (pid %d)%s", cmd, (int)pa_tts_h.pid, vd[0] ? ", the Studio's voices" : "");
}

void pa_tts_send(PyApp *a, const char *l, const jtok *t) {
	if (pa_tts_app != a || pa_tts_h.wfd < 0) return;
	int lk = json_get(l, t, 0, "line");
	if (lk < 0) return;
	char *s = json_strdup(l, t, lk);
	if (!s) return;
	size_t n = strlen(s);
	char *buf = malloc(n + 2);
	if (buf) {
		memcpy(buf, s, n);
		buf[n] = '\n', buf[n + 1] = 0;
		helper_send(&pa_tts_h, buf, n + 1);
		free(buf);
	}
	free(s);
}

/* ---- books/ state, conf, and marks store ($CYBERSLATE_HOME/books/<file>) ----------------------------------------- */
static int book_fname_ok(const char *s) {
	if (!s || !s[0] || s[0] == '.' || strlen(s) > 120) return 0;
	for (; *s; s++) {
		unsigned char c = (unsigned char)*s;
		if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '.' || c == '-' || c == '_'))
			return 0;
	}
	return 1;
}
void pa_q_book_store_get(PyApp *a, const char *name, char **o, size_t *ol, size_t *oc) {
	if (a->vibe || pa_sandboxed() || !book_fname_ok(name)) { json_put(o, ol, oc, "\"\"", 2); return; }
	char p[1400];
	snprintf(p, sizeof(p), "%s/books/%s", cs_home, name);
	FILE *f = fopen(p, "rb");
	if (!f) { json_put(o, ol, oc, "\"\"", 2); return; }
	fseek(f, 0, SEEK_END);
	long sz = ftell(f);
	if (sz < 0 || sz > 256 * 1024) { fclose(f); json_put(o, ol, oc, "\"\"", 2); return; }
	fseek(f, 0, SEEK_SET);
	char *b = malloc((size_t)sz + 1);
	if (!b) { fclose(f); json_put(o, ol, oc, "\"\"", 2); return; }
	size_t n = fread(b, 1, (size_t)sz, f);
	fclose(f);
	b[n] = 0;
	json_quote(o, ol, oc, b, n);
	free(b);
}
void pa_book_store_set(PyApp *a, const char *l, const jtok *t) {
	if (a->vibe || pa_sandboxed()) return;
	int nk = json_get(l, t, 0, "name"), tk = json_get(l, t, 0, "text");
	if (nk < 0 || tk < 0) return;
	char name[140] = "";
	json_str(l, t, nk, name, sizeof(name));
	if (!book_fname_ok(name)) return;
	char *txt = json_strdup(l, t, tk);
	if (!txt) return;
	char d[1200], p[1400];
	snprintf(d, sizeof(d), "%s/books", cs_home), mkdir(d, 0755);
	snprintf(p, sizeof(p), "%s/%s", d, name);
	write_file(p, txt);
	free(txt);
}

/* ---- OsReader registration (Storytime, Papers, Blank Slate, subcommand-test -> pyapps/reader) -------------------- */
static void push_reader_item(const char *json_item) {
	Screen *s = pyapp_screen("reader");
	if (!s) { logm("reader: Python Books app not installed"); return; }
	pyapp_inbox("reader", json_item);
	pyapp_push_at(s, "open");
}

void pa_book_chat(PyApp *a, const char *l, const jtok *t) {
	if (a->vibe || pa_sandboxed() || !a->visible) return;
	char dir[1200] = "", title[300] = "";
	int dk = json_get(l, t, 0, "dir"), tk = json_get(l, t, 0, "title");
	if (dk >= 0 && t[dk].type == J_STR) json_str(l, t, dk, dir, sizeof(dir));
	if (tk >= 0 && t[tk].type == J_STR) json_str(l, t, tk, title, sizeof(title));
	if (!dir[0] || strstr(dir, "..")) return;
	/* Force upright Landscape before stacking a fresh Blank Slate chat with full book context on top of Books. */
	if (fb_rotate != 0) ui_set_rotate_quiet(0);
	chat_about(dir, title[0] ? title : "Book", 1);
}

static void os_rd_open_dir(const char *dir, int from_chat) {
	if (!dir || !dir[0]) return;
	char *o = NULL;
	size_t ol = 0, oc = 0;
	json_put(&o, &ol, &oc, "{\"kind\":\"open_book\",\"dir\":", 26);
	json_quote(&o, &ol, &oc, dir, strlen(dir));
	char b[48];
	int n = snprintf(b, sizeof(b), ",\"from_chat\":%d}", from_chat ? 1 : 0);
	json_put(&o, &ol, &oc, b, (size_t)n);
	if (o) push_reader_item(o), free(o);
}

typedef struct {
	char path[1200], title[300], author[256], cover[600], quote[200], chapter[200];
	int listen;
	void (*failed)(const char *why);
} OpenFileCtx;

static void open_file_ready(const char *dir, const OpenFileCtx *c) {
	char *o = NULL;
	size_t ol = 0, oc = 0;
	json_put(&o, &ol, &oc, "{\"kind\":\"open_book\",\"dir\":", 26);
	json_quote(&o, &ol, &oc, dir, strlen(dir));
	json_put(&o, &ol, &oc, ",\"title\":", 9), json_quote(&o, &ol, &oc, c->title, strlen(c->title));
	json_put(&o, &ol, &oc, ",\"author\":", 10), json_quote(&o, &ol, &oc, c->author, strlen(c->author));
	json_put(&o, &ol, &oc, ",\"cover\":", 9), json_quote(&o, &ol, &oc, c->cover, strlen(c->cover));
	json_put(&o, &ol, &oc, ",\"quote\":", 9), json_quote(&o, &ol, &oc, c->quote, strlen(c->quote));
	json_put(&o, &ol, &oc, ",\"chapter\":", 11), json_quote(&o, &ol, &oc, c->chapter, strlen(c->chapter));
	char b[48];
	int n = snprintf(b, sizeof(b), ",\"listen\":%d}", c->listen);
	json_put(&o, &ol, &oc, b, (size_t)n);
	if (o) push_reader_item(o), free(o);
}

static void open_file_ingested(int st, const char *out, void *ctx) {
	OpenFileCtx *c = (OpenFileCtx *)ctx;
	const char *h = out ? strstr(out, "sha256: ") : NULL;
	char sha[65] = "";
	if (h) snprintf(sha, sizeof(sha), "%.64s", h + 8);
	if (st == 0 && strlen(sha) == 64) {
		pa_reader_remember(c->path, sha);
		char dir[1300];
		snprintf(dir, sizeof(dir), "%s/cache/books/%s", cs_home, sha);
		open_file_ready(dir, c);
	} else if (c->failed) {
		char why[300];
		const char *r = out ? strstr(out, "REFUSED: ") : NULL;
		if (r) snprintf(why, sizeof(why), "Our reader can't open this book: %.*s", (int)strcspn(r + 9, "\n"), r + 9);
		else snprintf(why, sizeof(why), "Our reader couldn't read this book.");
		c->failed(why);
	}
	free(c);
}

static void os_rd_start_file(OpenFileCtx *c) {
	char sha[65] = "";
	if (pa_reader_cached(c->path, sha)) {
		char dir[1300];
		snprintf(dir, sizeof(dir), "%s/cache/books/%s", cs_home, sha);
		open_file_ready(dir, c);
		free(c);
		return;
	}
	char cache[1200], ca[1300], mk[1400];
	snprintf(cache, sizeof(cache), "%s/cache/books", cs_home);
	sh_quote(ca, sizeof(ca), cache);
	snprintf(mk, sizeof(mk), "mkdir -p %s", ca);
	os_sub(mk, (const char *const[]){"reader-ingest", c->path, cache, NULL}, open_file_ingested, c);
}

static void os_rd_open_find(const char *path, const char *title, const char *quote, const char *chapter,
			    void (*failed)(const char *why)) {
	OpenFileCtx *c = calloc(1, sizeof(*c));
	if (!c) return;
	snprintf(c->path, sizeof(c->path), "%s", path ? path : "");
	snprintf(c->title, sizeof(c->title), "%s", title ? title : "");
	snprintf(c->quote, sizeof(c->quote), "%s", quote ? quote : "");
	snprintf(c->chapter, sizeof(c->chapter), "%s", chapter ? chapter : "");
	c->failed = failed;
	os_rd_start_file(c);
}

static void os_rd_open_file(const char *path, const char *title, const char *author, const char *cover,
			    int listen, void (*failed)(const char *why)) {
	OpenFileCtx *c = calloc(1, sizeof(*c));
	if (!c) return;
	snprintf(c->path, sizeof(c->path), "%s", path ? path : "");
	snprintf(c->title, sizeof(c->title), "%s", title ? title : "");
	snprintf(c->author, sizeof(c->author), "%s", author ? author : "");
	snprintf(c->cover, sizeof(c->cover), "%s", cover ? cover : "");
	c->listen = listen;
	c->failed = failed;
	os_rd_start_file(c);
}

static const OsReader pa_os_reader = {
	.open_dir = os_rd_open_dir,
	.open_find = os_rd_open_find,
	.open_file = os_rd_open_file,
};

void pyapp_reader_setup(void) {
	os_reader_register(&pa_os_reader);
}
