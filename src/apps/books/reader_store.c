/*
 * reader_store.c — Read Along settings, reading state, book metadata/TOC loading,
 * chapter fraction math, mtime-cached index.tsv, and ingest/open helpers.
 */
#include "reader_int.h"

const char *reader_books_dirs(void) { return env_or("CYBERSLATE_BOOKS", "/mnt/us/books /mnt/us/documents"); }
void reader_books_write_dir(char *o, size_t n) {
	const char *p = reader_books_dirs();
	while (*p == ' ' || *p == '\t') p++;
	size_t l = strcspn(p, " \t");
	snprintf(o, n, "%.*s", (int)l, p);
}
void reader_find_cmd(char *cmd, size_t n) {
	/* .azw: Send to Kindle's old MOBI, .kfx its new format (both DRM-free; store books are DRM'd and refused on
	 * open). Not the dictionaries, nor the .kfx sidecars Amazon keeps in <book>.sdr/assets/. */
	snprintf(cmd, n, "find %s -maxdepth 4 -type f \\( -iname '*.epub' -o -iname '*.azw3' -o -iname '*.mobi' -o -iname '*.azw'"
		 " -o -iname '*.kfx' \\) ! -name '.*' ! -path '*/dictionaries/*' ! -path '*.sdr/*' ! -path '*/.kobo/*' ! -path '*/.Spotlight-V100/*' 2>/dev/null | sort",
		 reader_books_dirs());
}

void rd_layout_opts(LayoutOpts *o) {
	memset(o, 0, sizeof(*o));
	o->pt = rd_rs.pt;
	o->x = RD_MARGINS[rd_rs.margin];
	o->w = DW - 2 * RD_MARGINS[rd_rs.margin];
	o->top = TEXT_TOP;
	/* (room for the footer's controls or Read Along: stops cleanly clear of their tops) */
	o->bottom = rd_foot_room() ? DH - FOOT_TALL - 6 : FOOT_Y - 14;
	o->justify = rd_rs.justify;
	o->serif = rd_rs.serif;
	o->spacing = RD_SPACINGS[rd_rs.spacing];
	o->dir = rd_rdir;   /* (its pictures, img/) */
}

/* ---- the cache, meta, toc, settings and position ---------------------------------------- */
static void state_path(char *p, size_t n) { snprintf(p, n, "%s/books/%s.state", cs_home, rd_rsha); }
static void settings_path(char *p, size_t n) { snprintf(p, n, "%s/books/reader.conf", cs_home); }
void rd_books_dir(void) {
	char d[1200];
	snprintf(d, sizeof(d), "%s/books", cs_home);
	mkdir(d, 0755);
}
void rd_save_settings(void) {   /* KEY=value (cfg.h); load_settings also reads legacy positional formats */
	rd_books_dir();
	char p[1400], b[400];
	settings_path(p, sizeof(p));
	snprintf(b, sizeof(b),
		 "pt=%.2f\nserif=%d\nspacing=%d\nmargin=%d\njustify=%d\nbold=%d\nrate=%d\nexpression=%d\nlight_off=%d\nvoice=%d\n"
		 "character=%d\nnarrator_deep=%d\ncharacter_deep=%d\nvolume=%d\n",
		 rd_rs.pt, rd_rs.serif, rd_rs.spacing, rd_rs.margin, rd_rs.justify, rd_rs.bold, rd_rs.rate, rd_rs.expr, rd_rs.dark, rd_rs.voice, rd_rs.chr, rd_rs.ndeep,
		 rd_rs.cdeep, rd_rs.vol);
	write_file(p, b);
}
static void stv_path(char *p, size_t n) { snprintf(p, n, "%s/books/reader-voice.conf", cs_home); }
void rd_save_stv(void) {
	rd_books_dir();
	char p[1400], b[200];
	stv_path(p, sizeof(p));
	snprintf(b, sizeof(b), "on=%d\nnarrator=%s\ncharacter=%s\n", rd_stv.on, rd_stv.nar, rd_stv.chr);
	write_file(p, b);
}
void rd_load_stv(void) {   /* KEY=value; also reads the legacy "ON NARRATOR CHARACTER" format */
	char p[1400], b[160], n[64] = "", c[64] = "";
	int on = 1;
	stv_path(p, sizeof(p));
	if (cfg_has_keys(p)) on = (int)cfg_int(p, "on", 1), cfg_get(p, "narrator", n, sizeof(n)), cfg_get(p, "character", c, sizeof(c));
	else if (read_file(p, b, sizeof(b)) <= 0 || sscanf(b, "%d %63s %63s", &on, n, c) < 1) return;
	rd_stv.on = !!on;
	if (rd_st_id_ok(n)) snprintf(rd_stv.nar, sizeof(rd_stv.nar), "%s", n);
	if (rd_st_id_ok(c)) snprintf(rd_stv.chr, sizeof(rd_stv.chr), "%s", c);
}
void rd_load_settings(void) {
	char p[1400], b[96];
	rd_load_stv();
	settings_path(p, sizeof(p));
	float pt = 10.5f;
	int se = 1, sp = 1, ma = 1, ju = 1, bo = 0, ra = 2, ex = 1, dk = 0, vo = 0, ch = 0, nd = 0, cd = 1, vl = 100, tb = 0, n = 0;
	if (cfg_has_keys(p)) {   /* KEY=value format (n = 15 skips the legacy positional conversions below) */
		char v[32];
		if (cfg_get(p, "pt", v, sizeof(v))) pt = (float)atof(v);
		se = (int)cfg_int(p, "serif", se), sp = (int)cfg_int(p, "spacing", sp), ma = (int)cfg_int(p, "margin", ma);
		ju = (int)cfg_int(p, "justify", ju), bo = (int)cfg_int(p, "bold", bo), ra = (int)cfg_int(p, "rate", ra);
		ex = (int)cfg_int(p, "expression", ex), dk = (int)cfg_int(p, "light_off", dk), vo = (int)cfg_int(p, "voice", vo);
		ch = (int)cfg_int(p, "character", ch), nd = (int)cfg_int(p, "narrator_deep", nd);
		cd = (int)cfg_int(p, "character_deep", cd), vl = (int)cfg_int(p, "volume", vl);
		n = 15;
	} else if (read_file(p, b, sizeof(b)) > 0)   /* legacy positional formats (11–15 fields; the 15th marks the 0.6-based
						 speed table so 15-field files aren't mistaken for the 14-field 0.4-based one) */
		n = sscanf(b, "%f %d %d %d %d %d %d %d %d %d %d %d %d %d %d", &pt, &se, &sp, &ma, &ju, &bo, &ra, &ex, &dk, &vo, &ch, &nd,
			   &cd, &vl, &tb);
	rd_rs.vol = vl >= 0 && vl <= 100 ? vl : 100;
	if (n == 11) cd = ch == 3, ch = ch == 0 ? vo == 1 : ch == 2;   /* 11-field format: 0 Same 1 Joanna 2 Salli 3 Deep */
	rd_rs.chr = ch == 1, rd_rs.ndeep = !!nd, rd_rs.cdeep = !!cd;
	rd_rs.dark = !!dk;
	rd_rs.voice = vo == 1;
	if (n == 14 && ra > 0) ra--;   /* 14-field format: speed index started at 0.4 instead of 0.6 */
	if (n < 14 && ra >= 0 && ra < 10) {   /* <14-field format: speed was an index into OLD[] */
		static const double OLD[] = {0.75, 0.9, 1.0, 1.1, 1.25, 1.5, 1.75, 2.0, 2.5, 3.0};
		ra = (int)lround((OLD[ra] - 0.6) / 0.2);
		if (ra < 0) ra = 0;
	}
	rd_rs.rate = ra >= 0 && ra < PLAYER_NRATES ? ra : 2;
	rd_rs.expr = !!ex;
	rd_rs.bold = bo >= 0 && bo < NBOLD ? bo : 0;
	rd_rs.pt = pt >= 6 && pt <= 30 ? pt : 10.5;
	rd_rs.serif = !!se, rd_rs.justify = !!ju;
	rd_rs.spacing = sp >= 0 && sp < 3 ? sp : 1;
	rd_rs.margin = ma >= 0 && ma < 3 ? ma : 1;
}
/* CHAPTER PAGE PT FIRST_BLOCK LAST_BLOCK PERCENT LISTEN_CHAPTER LISTEN_BLOCK LISTEN_WORD [BACK_CHAPTER BACK_PAGE
 * BACK_BLOCK BACK_PERCENT]: the blocks are the position (the page depends on the settings); BookChat reads the chapter
 * and the blocks (booktools.c) to know what is on the screen, Books the %; then Listen's place (-1: none); then the way
 * back from a Journal bookmark or assignment jump (back.keep), if there is one */
void rd_save_state(void) {
	if (!rd_rsha[0]) return;
	rd_books_dir();
	char p[1400], b[200];
	state_path(p, sizeof(p));
	int last = rd_rlay ? layout_page_last_block(rd_rlay, rd_rpage + 1) : -1;
	int n = snprintf(b, sizeof(b), "%d\t%d\t%.2f\t%d\t%d\t%d\t%d\t%d\t%d", rd_rchapter, rd_rpage, rd_rs.pt, rd_rblock, last < 0 ? rd_rblock : last,
			 (int)(rd_book_frac() * 100 + 0.5), rd_lp_ch, rd_lp_blk, rd_lp_wi);
	if (rd_back.on && rd_back.keep) n += snprintf(b + n, sizeof(b) - (size_t)n, "\t%d\t%d\t%d\t%d", rd_back.ch, rd_back.page, rd_back.blk, rd_back.pct);
	snprintf(b + n, sizeof(b) - (size_t)n, "\n");
	write_file(p, b);
}
int rd_load_state(void) {
	BookState st;
	rd_lp_ch = rd_lp_blk = rd_lp_wi = -1;
	rd_back.on = rd_back.keep = 0;
	if (!book_read_state(cs_home, rd_rsha, &st)) return 0;
	if (st.nfields >= 9) rd_lp_ch = st.lp_ch, rd_lp_blk = st.lp_blk, rd_lp_wi = st.lp_wi;   /* Listen's place (absent in older state files) */
	if (st.nfields >= 13 && st.back_ch >= 0 && st.back_ch < rd_nchapters)
		rd_back.on = rd_back.keep = 1, rd_back.ch = st.back_ch, rd_back.page = st.back_pg, rd_back.blk = st.back_blk, rd_back.pct = st.back_pct;
	if (st.ch >= 0 && st.ch < rd_nchapters) rd_rchapter = st.ch;
	if (st.pg >= 0) rd_rpage = st.pg;
	rd_rblock = st.nfields >= 4 ? st.blk0 : -1;   /* (older states: the page only) */
	return 1;
}

static int meta_get(const char *buf, const char *key, char *out, size_t n) { return book_meta_get(buf, key, out, n); }
void rd_load_meta(void) {
	char p[1400], buf[4096];
	rd_rtitle[0] = 0, rd_nchapters = 0;
	snprintf(p, sizeof(p), "%s/meta", rd_rdir);
	if (read_file(p, buf, sizeof(buf)) <= 0) return;
	char t[256] = "", c[32] = "";
	meta_get(buf, "title", t, sizeof(t));
	meta_get(buf, "chapters", c, sizeof(c));
	snprintf(rd_rtitle, sizeof(rd_rtitle), "%s", t[0] ? t : "Reader");
	rd_nchapters = atoi(c);
	if (rd_nchapters < 0) rd_nchapters = 0;
	if (rd_nchapters > 10000) rd_nchapters = 10000;
	free(rd_csize);
	rd_csize = calloc((size_t)(rd_nchapters > 0 ? rd_nchapters : 1), sizeof(long));
	rd_ctotal = 0;
	if (!rd_csize) { rd_nchapters = 0; return; }
	for (int i = 0; i < rd_nchapters; i++) {
		struct stat st;
		snprintf(p, sizeof(p), "%s/ch/%04d.blk", rd_rdir, i + 1);
		rd_csize[i] = stat(p, &st) == 0 ? (long)st.st_size : 0;
		rd_ctotal += rd_csize[i];
	}
}
static void toc_add(int level, int ch, int off, const char *title, int *cap) {
	if (rd_ntoc == *cap) { *cap = *cap ? *cap * 2 : 64; rd_toc = realloc(rd_toc, *cap * sizeof(TocE)); }
	rd_toc[rd_ntoc].level = level, rd_toc[rd_ntoc].chapter = ch >= 0 && ch < rd_nchapters ? ch : -1, rd_toc[rd_ntoc].off = off > 0 ? off : 0;
	rd_toc[rd_ntoc].cf = 0;
	snprintf(rd_toc[rd_ntoc].title, sizeof(rd_toc[rd_ntoc].title), "%s", title);
	rd_ntoc++;
}
/* plain text of a block (style marks dropped) */
static void block_plain(const char *s, char *out, size_t n) { book_plain_buf(s, out, n); }
/* no TOC (old MOBI): a chapter's heading, or a short first paragraph ("CHAPTER 2" + the next one) */
static void chapter_title_guess(int ch, char *out, size_t n) {
	char p[1400], a[240] = "", b2[240] = "";
	snprintf(p, sizeof(p), "%s/ch/%04d.blk", rd_rdir, ch + 1);
	out[0] = 0;
	Chapter *c = chapter_load(p);
	if (!c) return;
	int got = 0;
	for (int k = 0; k < c->n && got < 2; k++) {
		if (!c->b[k].text) continue;
		char t[240];
		block_plain(c->b[k].text, t, sizeof(t));
		if (!t[0]) continue;
		if (c->b[k].kind >= BK_H1 && c->b[k].kind <= BK_H3 && !got) { snprintf(out, n, "%s", t); chapter_free(c); return; }
		snprintf(got ? b2 : a, sizeof(a), "%s", t);
		got++;
	}
	chapter_free(c);
	if (!a[0] || strlen(a) > 60) return;
	if (book_bare_heading(a) && b2[0] && strlen(b2) <= 80) snprintf(out, n, "%s: %s", a, b2);
	else snprintf(out, n, "%s", a);
}
/* lowercase letters and digits, one space between words: how a Contents title and a heading are compared */
static void norm_title(const char *s, char *o, size_t n) {
	size_t k = 0;
	int gap = 0;
	for (; s && *s && k + 2 < n; s++) {
		unsigned char c = (unsigned char)*s;
		if (c == 0x1f) { if (s[1]) s++; continue; }
		if (!isalnum(c) && c < 0x80) { gap = 1; continue; }
		if (gap && k) o[k++] = ' ';
		gap = 0;
		o[k++] = (char)tolower(c);
	}
	o[k] = 0;
}
static int title_match(const char *t, const char *h) {   /* (normalised) the same, or one begins with the other's words */
	size_t tl = strlen(t), hl = strlen(h);
	if (!tl || !hl) return 0;
	if (!strcmp(t, h)) return 1;
	if (hl >= 4 && hl < tl && !strncmp(t, h, hl) && t[hl] == ' ') return 1;   /* "Chapter 1" for "Chapter 1: The Start" */
	return tl >= 4 && tl < hl && !strncmp(h, t, tl) && h[tl] == ' ';
}
/* Entries that only name a chapter, several of them in one (a single-file KFX or an EPUB whose sections are #anchors
 * in one file): each is matched to its heading in that chapter, in order, so Contents jumps to the section rather than
 * the chapter's start. Then every entry inside a chapter gets its fractional position (cf), for the scrubber's ticks
 * and labels in chapters not laid out. */
static void toc_resolve(void) {
	for (int ch = 0; ch < rd_nchapters; ch++) {
		int at0 = 0, deep = 0;
		for (int i = 0; i < rd_ntoc; i++)
			if (rd_toc[i].chapter == ch) rd_toc[i].off > 0 ? deep++ : at0++;
		if (!deep && at0 < 2) continue;
		char p[1400], t[256], h[256];
		snprintf(p, sizeof(p), "%s/ch/%04d.blk", rd_rdir, ch + 1);
		Chapter *c = chapter_load(p);
		if (!c) continue;
		if (!deep) {   /* (headings first; then a short paragraph that is exactly the title, for books without headings) */
			int from = 0, found_n = 0;
			for (int i = 0; i < rd_ntoc; i++) {
				if (rd_toc[i].chapter != ch) continue;
				norm_title(rd_toc[i].title, t, sizeof(t));
				int found = -1;
				for (int pass = 0; pass < 2 && found < 0; pass++)
					for (int k = from; k < c->n && found < 0; k++) {
						Block *b = &c->b[k];
						int head = b->kind >= BK_H1 && b->kind <= BK_H6;
						if (!b->text || (pass ? head || strlen(b->text) > 120 || strlen(t) < 4 : !head)) continue;
						norm_title(b->text, h, sizeof(h));
						if (pass ? !strcmp(t, h) : title_match(t, h)) found = k;
					}
				if (found >= 0) rd_toc[i].off = found, from = found + 1, found_n++;
			}
			logm("reader: contents: %d of %d entries found in chapter %d", found_n, at0, ch + 1);
		}
		long tot = 0, *cum = malloc(sizeof(long) * (size_t)(c->n + 1));
		for (int k = 0; cum && k < c->n; k++) cum[k] = tot, tot += (long)(c->b[k].text ? strlen(c->b[k].text) : 0) + 1;
		for (int i = 0; cum && tot && i < rd_ntoc; i++)
			if (rd_toc[i].chapter == ch && rd_toc[i].off < c->n) rd_toc[i].cf = (double)cum[rd_toc[i].off] / tot;
		free(cum);
		chapter_free(c);
	}
}
void rd_load_toc(void) {
	free(rd_toc), rd_toc = NULL, rd_ntoc = 0;
	int cap = 0;
	char p[1400];
	snprintf(p, sizeof(p), "%s/toc", rd_rdir);
	FILE *f = fopen(p, "r");
	if (f) {
		char line[512];
		while (fgets(line, sizeof(line), f)) {
			int level = 0, ch = -1, off = 0;
			char title[220] = "";
			if (sscanf(line, "%d\t%d\t%d\t%219[^\n]", &level, &ch, &off, title) < 4) continue;
			toc_add(level, ch, off, title, &cap);
		}
		fclose(f);
	}
	if (rd_ntoc) { toc_resolve(); return; }
	for (int i = 0; i < rd_nchapters; i++) {   /* no TOC: one entry per chapter that has a title */
		char t[220];
		chapter_title_guess(i, t, sizeof(t));
		if (t[0]) toc_add(0, i, 0, t, &cap);
	}
}
/* entries by place: <0 if entry A comes before chapter CH's block BLK, 0 there, >0 after */
int rd_toc_cmp(int a, int ch, int blk) { return rd_toc[a].chapter != ch ? rd_toc[a].chapter - ch : rd_toc[a].off - blk; }
/* the section at chapter CH's block BLK: the last entry at or before it (-1: none, before the first) */
int rd_sec_at(int ch, int blk) {
	int best = -1;
	for (int i = 0; i < rd_ntoc; i++)
		if (rd_toc[i].chapter >= 0 && rd_toc_cmp(i, ch, blk) <= 0 && (best < 0 || rd_toc_cmp(i, rd_toc[best].chapter, rd_toc[best].off) >= 0)) best = i;
	return best;
}
const char *rd_sec_title_at(int ch, int blk) {
	int s = rd_sec_at(ch, blk);
	return s >= 0 ? rd_toc[s].title : "";
}
double rd_book_frac(void) {   /* how far into the book this page is */
	if (!rd_ctotal || !rd_rlay || rd_rchapter >= rd_nchapters) return 0;
	double before = 0;
	for (int i = 0; i < rd_rchapter; i++) before += rd_csize[i];
	int pages = layout_pages(rd_rlay);
	return (before + rd_csize[rd_rchapter] * (double)(rd_rpage + 1) / (pages > 0 ? pages : 1)) / rd_ctotal;
}
double rd_frac_at(int ch, double g) {   /* chapter CH, G (0–1) into it, as a fraction of the book */
	if (!rd_ctotal || ch < 0 || ch >= rd_nchapters) return 0;
	double before = 0;
	for (int i = 0; i < ch; i++) before += rd_csize[i];
	return (before + rd_csize[ch] * g) / rd_ctotal;
}
int rd_chapter_at(double f, double *g) {   /* F of the book: its chapter, and G how far into it */
	double at = f * rd_ctotal, before = 0;
	int last = 0;
	for (int i = 0; i < rd_nchapters; i++) {
		if (rd_csize[i] <= 0) continue;
		last = i;
		if (at < before + rd_csize[i]) { *g = at > before ? (at - before) / rd_csize[i] : 0; return i; }
		before += rd_csize[i];
	}
	*g = 1;
	return last;
}
int rd_npages(void) { int p = rd_rlay ? layout_pages(rd_rlay) : 1; return p > 0 ? p : 1; }
int rd_page_at(double g) { int p = (int)(g * rd_npages()); return p < 0 ? 0 : p >= rd_npages() ? rd_npages() - 1 : p; }
int rd_page_last_block(int page) {   /* (0-based; a page without words: its first paragraph's) */
	int b = rd_rlay ? layout_page_last_block(rd_rlay, page + 1) : -1;
	return b >= 0 ? b : rd_rblock;
}
int rd_block_page(int blk) { return blk > 0 && rd_rlay ? layout_page_of_block(rd_rlay, blk) - 1 : 0; }
/* the sections around this page: the one shown (its heading on this page or before), the next (its heading after
 * this page), the previous (its heading before this page's first paragraph: this section's start when past its first
 * page, else the one before). -1: none */
int rd_sec_here(void) { return rd_sec_at(rd_rchapter, rd_page_last_block(rd_rpage)); }
int rd_sec_next(void) {
	int best = -1, last = rd_page_last_block(rd_rpage);
	for (int i = 0; i < rd_ntoc; i++)
		if (rd_toc[i].chapter >= 0 && rd_toc_cmp(i, rd_rchapter, last) > 0 && (best < 0 || rd_toc_cmp(i, rd_toc[best].chapter, rd_toc[best].off) < 0)) best = i;
	return best;
}
int rd_sec_prev(void) {
	int b = rd_rlay ? layout_page_first_block(rd_rlay, rd_rpage + 1) : rd_rblock;
	return rd_sec_at(rd_rchapter, (b >= 0 ? b : rd_rblock) - 1);
}


/* ---- opening a book file (from Books): mtime-cached index.tsv so scanning 100 books reads it once ---------------- */
static void index_path(char *p, size_t n) { snprintf(p, n, "%s/cache/books/index.tsv", cs_home); }
typedef struct { long sz, mt; char sha[65]; char *path; } IdxEnt;
static IdxEnt *idx_rows;
static int idx_n, idx_cap;
static char idx_file[1200];
static time_t idx_mt = -1;
static off_t idx_sz = -1;
static void idx_free(void) {
	for (int i = 0; i < idx_n; i++) free(idx_rows[i].path);
	free(idx_rows);
	idx_rows = NULL, idx_n = idx_cap = 0, idx_file[0] = 0, idx_mt = -1, idx_sz = -1;
}
static void idx_sync(void) {
	char ip[1200], line[1400];
	struct stat st;
	index_path(ip, sizeof(ip));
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
			idx_rows = realloc(idx_rows, sizeof(IdxEnt) * (size_t)idx_cap);
		}
		if (!idx_rows) { idx_n = idx_cap = 0; break; }
		idx_rows[idx_n].sz = sz, idx_rows[idx_n].mt = mt;
		memcpy(idx_rows[idx_n].sha, h, 65);
		idx_rows[idx_n].path = strdup(p + 1);
		idx_n++;
	}
	fclose(f);
}
static int index_find(const char *path, long size, long mtime, char sha[65]) {
	idx_sync();
	int found = 0;
	for (int i = 0; i < idx_n; i++)
		if (idx_rows[i].sz == size && idx_rows[i].mt == mtime && idx_rows[i].path && !strcmp(idx_rows[i].path, path))
			memcpy(sha, idx_rows[i].sha, 65), found = 1;
	return found;
}
int reader_cached(const char *path, char sha[65]) {
	struct stat st;
	char meta[1400];
	if (stat(path, &st) != 0 || !index_find(path, (long)st.st_size, (long)st.st_mtime, sha)) return 0;
	snprintf(meta, sizeof(meta), "%s/cache/books/%s/meta", cs_home, sha);
	return exists(meta);
}
void reader_remember(const char *path, const char *sha) {
	struct stat st;
	char ip[1200];
	if (stat(path, &st) != 0) return;
	index_path(ip, sizeof(ip));
	FILE *f = fopen(ip, "a");
	if (f) fprintf(f, "%ld\t%ld\t%s\t%s\n", (long)st.st_size, (long)st.st_mtime, sha, path), fclose(f);
	idx_mt = -1, idx_sz = -1;
}
static char ingest_path[1200], preparing[300], ingest_title[300];
static long ingest_size, ingest_mtime;
static void (*ingest_failed)(const char *why);
static void (*ingest_ready)(const char *dir, const char *title);   /* reader_prepare's; NULL: open the Reader */
const char *reader_preparing(void) { return preparing[0] ? preparing : NULL; }
void rd_open_cached(const char *sha) {
	snprintf(rd_rsha, sizeof(rd_rsha), "%s", sha);
	snprintf(rd_rdir, sizeof(rd_rdir), "%s/cache/books/%s", cs_home, rd_rsha);
	push(&reader_screen);
}
static void ingest_done(int st, const char *out, void *ctx) {
	Screen *from = (Screen *)ctx;   /* (the screen that asked: Books) */
	preparing[0] = 0;
	const char *h = out ? strstr(out, "sha256: ") : NULL;
	char sha[65] = "";
	if (h) snprintf(sha, sizeof(sha), "%.64s", h + 8);
	if (st == 0 && strlen(sha) == 64) {
		char ip[1200];
		index_path(ip, sizeof(ip));
		FILE *f = fopen(ip, "a");
		if (f) fprintf(f, "%ld\t%ld\t%s\t%s\n", ingest_size, ingest_mtime, sha, ingest_path), fclose(f);
		if (top() != from) return;
		if (ingest_ready) {
			char d[1300];
			snprintf(d, sizeof(d), "%s/cache/books/%s", cs_home, sha);
			ingest_ready(d, ingest_title);
		} else rd_open_cached(sha);
		return;
	}
	char why[300];
	const char *r = out ? strstr(out, "REFUSED: ") : NULL;
	if (r) snprintf(why, sizeof(why), "Our reader can't open this book: %.*s", (int)strcspn(r + 9, "\n"), r + 9);
	else snprintf(why, sizeof(why), "Our reader couldn't read this book (cyberslate/cache/books/%s/ingest.log).", sha);
	if (top() == from && ingest_failed) ingest_failed(why);
	else if (top() == from) redraw(RD_FULL);
}
/* PATH made ready for our Reader (ingested once, in a child: the calling screen shows reader_preparing() meanwhile;
 * FAILED gets the reason if our reader can't read it), then READY(its cache dir, TITLE), or with READY NULL the book
 * opened in the Reader */
void reader_prepare(const char *path, const char *title, void (*ready)(const char *dir, const char *title),
		    void (*failed)(const char *why)) {
	struct stat st;
	if (preparing[0] || stat(path, &st) != 0) return;
	char sha[65], meta[1400];
	if (index_find(path, (long)st.st_size, (long)st.st_mtime, sha)) {
		snprintf(meta, sizeof(meta), "%s/cache/books/%s/meta", cs_home, sha);
		if (exists(meta)) {   /* already ingested */
			if (!ready) { rd_open_cached(sha); return; }
			snprintf(meta, sizeof(meta), "%s/cache/books/%s", cs_home, sha);
			ready(meta, title ? title : "");
			return;
		}
	}
	snprintf(ingest_path, sizeof(ingest_path), "%s", path);
	snprintf(ingest_title, sizeof(ingest_title), "%s", title ? title : "");
	snprintf(preparing, sizeof(preparing), "Preparing %s…", title && *title ? title : "the book");
	ingest_size = (long)st.st_size, ingest_mtime = (long)st.st_mtime, ingest_failed = failed, ingest_ready = ready;
	char cache[1200], exe[700], ep[1400], ca[1300], cmd[3600];
	snprintf(cache, sizeof(cache), "%s/cache/books", cs_home);
	sh_quote(exe, sizeof(exe), self_exe);
	sh_quote(ep, sizeof(ep), path);
	sh_quote(ca, sizeof(ca), cache);
	snprintf(cmd, sizeof(cmd), "mkdir -p %s; %s reader-ingest %s %s", ca, exe, ep, ca);
	spawn(cmd, ingest_done, top());
	redraw(RD_FAST);
}
/* open PATH in the Reader: at once if it's in the cache, else ingest it in a child first */
void reader_open(const char *path, const char *title, void (*failed)(const char *why)) {
	reader_prepare(path, title, NULL, failed);
}
/* open PATH in the Reader jumped straight to a reading assignment's passage QUOTE (or CHAPTER_TITLE fallback),
 * keeping the prior spot in Back to N% (used by the Academy's reading assignments). */
static char find_q[180], find_ch[180];
static void norm_alnum_copy(const char *s, char *out, size_t n) {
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
static void find_ready(const char *dir, const char *title) {
	(void)title;
	const char *sha = strrchr(dir, '/');
	sha = sha ? sha + 1 : dir;
	char meta_p[1400], mbuf[2048] = "";
	snprintf(meta_p, sizeof(meta_p), "%s/meta", dir);
	int nc = 0;
	if (read_file(meta_p, mbuf, sizeof(mbuf)) > 0) {
		const char *p = strstr(mbuf, "chapters=");
		if (p) nc = atoi(p + 9);
	}
	char nq[120] = "", nch[120] = "";
	if (find_q[0]) {
		norm_alnum_copy(find_q, nq, sizeof(nq));
		if (strlen(nq) > 48) {
			nq[48] = 0;
			char *sp = strrchr(nq, ' ');
			if (sp && sp - nq >= 24) *sp = 0;
		}
	}
	if (find_ch[0]) norm_alnum_copy(find_ch, nch, sizeof(nch));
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
						Block *b = &c->b[k];
						if (!b->text) continue;
						if (pass == 1 && !(b->kind >= BK_H1 && b->kind <= BK_H6) && strlen(b->text) > 140) continue;
						norm_alnum_copy(b->text, nb, 4096);
						if (strstr(nb, needle)) hit_ch = ch, hit_blk = k;
					}
					chapter_free(c);
				}
			}
			free(nb);
		}
	}
	find_q[0] = find_ch[0] = 0;
	if (hit_ch >= 0) {
		rd_open_mark.on = 1, rd_open_mark.ch = hit_ch, rd_open_mark.blk = hit_blk, rd_open_mark.wi = 0;
		logm("reader: open_find matched ch %d blk %d", hit_ch + 1, hit_blk);
	}
	rd_open_cached(sha);
}
void reader_open_find(const char *path, const char *title, const char *quote, const char *chapter_title,
		      void (*failed)(const char *why)) {
	snprintf(find_q, sizeof(find_q), "%s", quote ? quote : "");
	snprintf(find_ch, sizeof(find_ch), "%s", chapter_title ? chapter_title : "");
	reader_prepare(path, title, find_ready, failed);
}
/* open an ingested book's cache dir directly (an arXiv paper, cache/books/arxiv-<id>: Papers on the Kindle Basic 2024);
 * its position goes under the dir's name, as booktools.c looks for it */
void reader_open_dir(const char *dir) {
	const char *b = strrchr(dir, '/');
	snprintf(rd_rsha, sizeof(rd_rsha), "%s", b ? b + 1 : dir);
	snprintf(rd_rdir, sizeof(rd_rdir), "%s", dir);
	push(&reader_screen);
}

int reader_resume_last(const char *sha, const char *author, const char *cover, int play) {
	char meta[1400];
	snprintf(meta, sizeof(meta), "%s/cache/books/%s/meta", cs_home, sha);
	if (strlen(sha) != 64 || !exists(meta)) return 0;
	snprintf(reader_author, sizeof(reader_author), "%s", author ? author : "");
	snprintf(reader_cover, sizeof(reader_cover), "%s", cover ? cover : "");
	reader_listen_next = play ? 1 : 0;   /* (the player over it, playing, as Books' Listen) */
	rd_open_cached(sha);
	return 1;
}
int reader_open_at(const char *sha, int ch, int blk, int wi) {
	char meta[1400];
	snprintf(meta, sizeof(meta), "%s/cache/books/%s/meta", cs_home, sha);
	if (strlen(sha) != 64 || !exists(meta)) { logm("reader: a bookmark's book %s isn't in the cache", sha); return 0; }
	rd_open_mark.on = 1, rd_open_mark.ch = ch, rd_open_mark.blk = blk, rd_open_mark.wi = wi;
	rd_open_cached(sha);
	return 1;
}
/* the Reader's last position in a cached book: % of the book (-1 = never opened here) and when */
int reader_progress(const char *sha, long *when) {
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

