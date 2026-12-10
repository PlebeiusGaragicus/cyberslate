/*
 * Books — every book on this Kindle in one place (this was Library + Reader until 2026-10-15).
 *
 * The list: Amazon's catalog (/var/local/cc.db, with the sqlite3 tool) of *documents*, what you
 * put on the Kindle yourself over USB or with Send to Kindle (LIBRARY_WHERE in apps.h), plus the
 * book files our Reader can read that the catalog doesn't list (EPUBs in books/, reader_find_cmd).
 * A 5x4 grid of covers (the catalog's thumbnail; without one, the title on a plain card) with a thin
 * progress bar (our Reader's, if you read it there, else Amazon's). Recent (last opened, by either
 * reader) or A–Z: the header's right button, remembered in kapps/library.sort. Swipe or the page keys
 * turn pages; the page dots at the bottom are the only chrome.
 *
 * Tap a cover: its details, with Read (our Reader, app_reader.c reader_open: a DRM-free EPUB, AZW3,
 * MOBI, AZW or KFX, ingested once in a child) and Read in Kindle (a book in Amazon's catalog), which
 * hands the screen back to Amazon's UI, which opens the book at its last-read position:
 *   lipc-set-prop com.lab126.appmgrd start app://com.lab126.booklet.reader<path, %-encoded>
 * (run by the launcher once Amazon's UI is back: the reader can't open while that UI is paused).
 *
 * The Kindle Basic 2024 (books_modal, 2026-11-04: "Library", from Apps' Reader): a tap on a cover opens a sheet over
 * the grid instead: the title, author and progress, then Read | Listen (our Reader, or its audiobook-style player
 * playing; Listen only where the Reader has a voice), Read and Listen (the page,
 * read aloud) and Chat (the Agent's chat about this book, ingested first like Read); Read in Kindle only for a book
 * our Reader can't open. A tap outside closes it; back from the Reader or the Agent is the grid again.
 */
#include <errno.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include "apps.h"
#include "icons.h"
#include "reader/reader.h"
#include "rossini.h"

typedef struct {
	char *title, *loc, *thumb, *uuid;   /* uuid "" = not in Amazon's catalog (a file only we read) */
	int pct, sample, tw, th, ours, cov_tried;   /* ours: our Reader reads this format */
	long recent;                        /* last opened, by either reader */
	Gray cover;   /* fitted to the grid's card, while on a nearby page */
} Book;
static Book *books;
static int nbooks, loading, loaded_once;
static char sort_mode[8] = "recent";
static char stamp[64], note[300];
static int page;
static Book *sel;
extern Screen book_sheet_screen;

#define COLS 5
#define ROWS 4
#define PER_PAGE (COLS * ROWS)
#define GRID_Y (HEADER_H + 22)
#define PAGER_Y (DH - 64)
#define CW ((DW - 2 * MARGIN) / COLS)
#define GRID_BOT (DH - 14)
#define RH ((GRID_BOT - GRID_Y) / ROWS)
#define CB_H (RH - 26)
#define CB_W (CW - 16)
enum { HOT_SORT = 1, HOT_LOCALSEND = 2, HOT_BOOK0 = 100, HOT_READ = 50, HOT_KINDLE = 51 };

/* pages: first page 19 + ›, middle pages ‹ + 18 + ›, last ‹ + up to 19 (single page: all 20) */
static int npages(void) {
	if (!nbooks || nbooks <= PER_PAGE) return 1;
	int rest = nbooks - (PER_PAGE - 1);
	return rest <= PER_PAGE - 1 ? 2 : 2 + (rest - (PER_PAGE - 1) + PER_PAGE - 3) / (PER_PAGE - 2);
}
static int page_start(int p) {   /* first book index on page P */
	if (p <= 0) return 0;
	return (PER_PAGE - 1) + (p - 1) * (PER_PAGE - 2);
}
static int page_end(int p) {     /* one past last */
	int e = p + 1 >= npages() ? nbooks : page_start(p + 1);
	return e > nbooks ? nbooks : e;
}
static int first_slot(int p) { return p > 0 ? 1 : 0; }

static void free_books(void) {
	for (int i = 0; i < nbooks; i++) {
		free(books[i].title), free(books[i].loc), free(books[i].thumb), free(books[i].uuid);
		gray_free(&books[i].cover);
	}
	free(books);
	books = NULL, nbooks = 0;
}

/* "Title -- Author -- … -- Anna's Archive" (files named so): keep the title */
static char *clean_title(const char *t) {
	char *s = strdup(t), *d = strstr(s, " -- ");
	if (d) *d = 0;
	char *w = s;
	int sp = 1;
	for (char *r = s; *r; r++) {
		char c = *r == '_' ? ' ' : *r;
		if (c == ' ' && sp) continue;
		sp = c == ' ';
		*w++ = c;
	}
	while (w > s && w[-1] == ' ') w--;
	*w = 0;
	return s;
}
static int ours_ext(const char *path) {   /* the formats our Reader ingests */
	const char *e = strrchr(path, '.');
	return e && (!strcasecmp(e, ".epub") || !strcasecmp(e, ".azw3") || !strcasecmp(e, ".mobi") || !strcasecmp(e, ".azw") ||
		     !strcasecmp(e, ".kfx"));
}
static Book *add_book(int *cap) {
	if (nbooks == *cap) books = realloc(books, sizeof(Book) * (*cap *= 2));
	Book *b = &books[nbooks++];
	memset(b, 0, sizeof(*b));
	return b;
}

/* a PDF: one as sent (.pdf), or Send to Kindle's print-replica conversion ("220418.pdf_<ASIN>.kfx": page images, nothing
 * our Reader or its voice can read). Read Along (books_modal) leaves them out (the user, 2026-11-07) */
static int is_pdf(const char *loc) {
	char low[1024];
	size_t n = 0;
	for (; loc[n] && n < sizeof(low) - 1; n++) low[n] = (char)(loc[n] >= 'A' && loc[n] <= 'Z' ? loc[n] + 32 : loc[n]);
	low[n] = 0;
	return strstr(low, ".pdf_") || (n > 4 && !strcmp(low + n - 4, ".pdf"));
}
/* Amazon's stock "No image available" smile-arrow placeholder in /mnt/us/system/thumbnails/
 * (961 bytes, identical across every sideloaded/unmatched entry): skip it so our clean title card draws instead. */
static int is_amazon_placeholder(const char *path) {
	struct stat st;
	if (stat(path, &st) != 0 || st.st_size != 961) return 0;
	char sha[65];
	reader_sha256_file(path, sha);
	return !strcmp(sha, "63ae9f8080d631c04129de52e4525484bd1c54f4fa51c09054eff8a220388210");
}
static void ensure_cover(Book *b) {
	if (!b || b->thumb || b->cov_tried || !b->loc) return;
	b->cov_tried = 1;
	const char *e = strrchr(b->loc, '.');
	if (!e || strcasecmp(e, ".epub")) return;
	char cdir[600], cp[1024];
	snprintf(cdir, sizeof(cdir), "%s/cache/books/covers", kapps_home);
	if (reader_epub_cover(b->loc, cdir, cp, sizeof(cp)) && image_size(cp, &b->tw, &b->th) == 0)
		b->thumb = strdup(cp);
}
static char *catalog;   /* the sqlite3 rows, until the file list arrives */
static void parse(const char *rows, const char *files) {
	free_books();
	int cap = 64;
	books = calloc(cap, sizeof(Book));
	for (const char *p = rows; p && *p;) {
		size_t len = strcspn(p, "\n");
		char *row = strndup(p, len);
		p += len + (p[len] == '\n');
		char *f[8] = {0};
		int n = 0;
		for (char *q = row; n < 8;) {
			f[n++] = q;
			char *s = strchr(q, '\037');
			if (!s) break;
			*s = 0;
			q = s + 1;
		}
		if (n == 8 && f[1][0]) {
			Book *b = add_book(&cap);
			b->title = clean_title(f[0]);
			b->loc = strdup(f[1]);
			b->uuid = strdup(f[5]);
			if (f[7][0] != '1') b->ours = -1;   /* hidden by LIBRARY_WHERE: only its path counts (dropped below) */
			else {
				b->pct = (int)(atof(f[3]) + 0.5);
				if (b->pct > 100) b->pct = 100;
				b->sample = !strcmp(f[4], "EBSP");
				b->recent = atol(f[6]);
				b->ours = ours_ext(b->loc) && !b->sample;
				if (f[2][0] && !is_amazon_placeholder(f[2]) && image_size(f[2], &b->tw, &b->th) == 0) b->thumb = strdup(f[2]);
				if (is_pdf(b->loc)) b->ours = -1;   /* dropped below; path stays known so it isn't re-added */
			}
		}
		free(row);
	}
	int ncat = nbooks;
	for (const char *p = files; p && *p;) {   /* files the catalog doesn't list (EPUBs) */
		size_t len = strcspn(p, "\n");
		char *path = strndup(p, len);
		p += len + (p[len] == '\n');
		int known = !*path;
		for (int i = 0; i < ncat && !known; i++) known = !strcmp(books[i].loc, path);
		if (known) { free(path); continue; }
		const char *base = strrchr(path, '/');
		char t[400];
		snprintf(t, sizeof(t), "%s", base ? base + 1 : path);
		char *dot = strrchr(t, '.');
		if (dot) *dot = 0;
		struct stat st;
		Book *b = add_book(&cap);
		b->title = clean_title(t);
		b->loc = path;
		b->uuid = strdup("");
		b->ours = 1;
		b->recent = stat(path, &st) == 0 ? (long)st.st_mtime : 0;
	}
	int k = 0;   /* drop the catalog's hidden entries */
	for (int i = 0; i < nbooks; i++) {
		if (books[i].ours >= 0) { books[k++] = books[i]; continue; }
		free(books[i].title), free(books[i].loc), free(books[i].thumb), free(books[i].uuid);
	}
	nbooks = k;
	for (int i = 0; i < nbooks; i++) {   /* our Reader's progress and last opening, where it has them */
		Book *b = &books[i];
		char sha[65];
		long when = 0;
		if (!b->ours || !reader_cached(b->loc, sha)) continue;
		int pct = reader_progress(sha, &when);
		if (pct >= 0) b->pct = pct;
		if (when > b->recent) b->recent = when;
	}
}
static int by_recent(const void *a, const void *b) {
	long x = ((const Book *)a)->recent, y = ((const Book *)b)->recent;
	return x < y ? 1 : x > y ? -1 : 0;
}
static int by_title(const void *a, const void *b) { return strcasecmp(((const Book *)a)->title, ((const Book *)b)->title); }

static void files_listed(int st, const char *out, void *ctx) {
	(void)st, (void)ctx;
	loading = 0;
	parse(catalog, out);
	free(catalog), catalog = NULL;
	qsort(books, nbooks, sizeof(Book), strcmp(sort_mode, "az") ? by_recent : by_title);
	loaded_once = 1;
	if (page >= npages()) page = npages() - 1;
	const char *kp = getenv("KAPPS_PAGE");   /* (previews: that page) */
	if (kp && atoi(kp) > 0 && atoi(kp) <= npages()) page = atoi(kp) - 1;
	logm("books: %d (%s)", nbooks, sort_mode);
	if (top() == &books_screen) redraw(RD_FULL);
}
static void catalog_read(int st, const char *out, void *ctx) {
	(void)ctx;
	if (st != 0) logm("books: sqlite3 exit %d", st);
	free(catalog);
	catalog = strdup(out ? out : "");
	char cmd[1024];
	reader_find_cmd(cmd, sizeof(cmd));
	spawn(cmd, files_listed, NULL);
}

static void load(int force) {
	struct stat s;
	char st[64];
	snprintf(st, sizeof(st), "%s %ld", sort_mode, stat("/var/local/cc.db", &s) == 0 ? (long)s.st_mtime : 0L);
	if (!force && loaded_once && !strcmp(st, stamp)) return;
	snprintf(stamp, sizeof(stamp), "%s", st);
	char cmd[2048];
	snprintf(cmd, sizeof(cmd),
		 "sqlite3 -separator \"$(printf '\\037')\" /var/local/cc.db \"SELECT replace(replace(p_titles_0_nominal, "
		 "char(10), ' '), char(31), ' '), p_location, ifnull(p_thumbnail, ''), ifnull(p_percentFinished, 0), "
		 "ifnull(p_cdeType, ''), p_uuid, ifnull(p_lastAccess, 0), CASE WHEN %s THEN 1 ELSE 0 END FROM Entries "
		 "WHERE p_location LIKE '/mnt/us/%%';\"",
		 LIBRARY_WHERE);   /* every entry with a file: the hidden ones (store books, …) keep their files out too */
	loading = 1;
	spawn(cmd, catalog_read, NULL);
}

static void enter(void) {
	char p[512], v[16];
	snprintf(p, sizeof(p), "%s/library.sort", kapps_home);
	if (read_file(p, v, sizeof(v)) > 0 && !strncmp(v, "az", 2)) snprintf(sort_mode, sizeof(sort_mode), "az");
	else snprintf(sort_mode, sizeof(sort_mode), "recent");
	note[0] = 0;
	unsigned m = spawn_mark();
	load(0);
	ui_run_since(m, getenv("KAPPS_PREVIEW") ? 5000 : 1500);
}
static void resume(void) {   /* back from the Reader: its progress and order changed */
	note[0] = 0;
	unsigned m = spawn_mark();
	load(1);
	ui_run_since(m, 1500);
}

/* covers: keep this page and its neighbours decoded */
static void covers_for_page(void) {
	int lo = page_start(page - 1), hi = page + 2 >= npages() ? nbooks : page_start(page + 2);
	for (int i = 0; i < nbooks; i++) {
		Book *b = &books[i];
		if (i < lo || i >= hi) { gray_free(&b->cover); continue; }
		if (i >= page_start(page) && i < page_end(page)) {
			ensure_cover(b);
			if (b->thumb && !b->cover.px) b->cover = image_load(b->thumb, px(CB_W), px(CB_H));
		}
	}
}

static void title_card(double x, double y, double w, double h, const char *t, double pt, int lines) {
	round_rect(x, y, w, h, 6, WHITE);
	round_frame(x, y, w, h, 6, 2.5, BLACK);
	text_wrap(SEMI, pt, x + 8, y + 12, w - 16, lines, line_h(SEMI, pt) * 0.95, CENTRE, BLACK, t);
}

static void draw_book(int i, int slot) {
	Book *b = &books[i];
	double cx = MARGIN + (slot % COLS) * CW, ry = GRID_Y + (slot / COLS) * RH;
	double cw, ch;
	if (b->cover.px) cw = b->cover.w / U, ch = b->cover.h / U;
	else cw = CB_H * 2 / 3 > CB_W ? CB_W : CB_H * 2 / 3, ch = CB_H;
	double x = cx + (CW - cw) / 2, y = ry + CB_H - ch;
	if (b->cover.px) {
		image_draw(&b->cover, (int)lround(X(x)), (int)lround(Y(y)));
		round_frame(x - 1, y - 1, cw + 2, ch + 2, 2, 1.2, BLACK);
	} else {
		title_card(x, y, cw, ch, b->title, 7.5, 6);
	}
	if (b->sample) {
		round_rect(x, y + ch - 24, 80, 24, 4, BLACK);
		text_box(SEMI, 6.5, x, y + ch - 24, 80, 24, CENTRE, WHITE, "SAMPLE");
	}
	if (b->pct > 0) {
		round_rect(x, ry + CB_H + 8, cw, 6, 3, LIGHT);
		round_rect(x, ry + CB_H + 8, cw * b->pct / 100 < 6 ? 6 : cw * b->pct / 100, 6, 3, BLACK);
	}
	/* (the press never inverts the cover: a picture inverted with DU leaves its ghost; a strip under it does, where the
	 * progress bar is) */
	hot_shape(HOT_BOOK0 + i, cx + 2, ry - 4, CW - 4, RH - 2, x, ry + CB_H + 4, cw, 14, 4);
}

/* a slot that turns the page: a card like a title card, a big chevron, "2 / 5" under it */
static void arrow_card(int slot, int d) {
	double cx = MARGIN + (slot % COLS) * CW, ry = GRID_Y + (slot / COLS) * RH;
	double cw = CB_H * 2 / 3 > CB_W ? CB_W : CB_H * 2 / 3, ch = CB_H, x = cx + (CW - cw) / 2, y = ry, mx = x + cw / 2, my = y + ch / 2 - 14;
	round_rect(x, y, cw, ch, 6, WHITE);
	round_frame(x, y, cw, ch, 6, 2.5, BLACK);
	line(mx - 12 * d, my - 26, mx + 12 * d, my, 6, BLACK);
	line(mx + 12 * d, my, mx - 12 * d, my + 26, 6, BLACK);
	char s[24];
	snprintf(s, sizeof(s), "%d / %d", page + 1 + d, npages());
	text_box(SEMI, 8, x, my + 40, cw, 30, CENTRE, DARK, s);
	hot(d > 0 ? HOT_NEXT : HOT_PREV, cx + 2, ry - 4, CW - 4, RH - 2, 10);
}

static void draw(void) {
	clear_screen(WHITE);
	HeaderBtn hb[] = {{strcmp(sort_mode, "az") ? "Recent" : "A–Z", HOT_SORT}, {"+", HOT_LOCALSEND}};   /* (+: books from a phone, LocalSend) */
	header_n("Read Along", hb, 2);
	if (!loaded_once) {
		text_box(SANS, 12, MARGIN, 420, DW - 2 * MARGIN, 60, CENTRE, DARK, "Loading…");
		return;
	}
	if (!nbooks) {
		text_box(SEMI, 14, MARGIN, 380, DW - 2 * MARGIN, 60, CENTRE, BLACK, "No books yet");
		text_wrap(SANS, 10, MARGIN + 30, 460, DW - 2 * MARGIN - 60, 0, 0, CENTRE, DARK,
			  "Tap + to send books from your phone or computer with the LocalSend app, copy them over USB, or use "
			  "Send to Kindle. Books only in the cloud aren't listed: download them in Amazon's Library first.");
		return;
	}
	covers_for_page();
	int i0 = page_start(page), i1 = page_end(page), s0 = first_slot(page);
	for (int i = i0; i < i1; i++) draw_book(i, s0 + i - i0);
	if (page > 0) arrow_card(0, -1);
	if (page + 1 < npages()) arrow_card(PER_PAGE - 1, 1);
}


extern Screen book_screen;
static void cant_read(const char *why) {   /* our Reader refused (DRM, a format it doesn't know): the details */
	snprintf(note, sizeof(note), "%s", why);
	if (top() == &book_screen || top() == &book_sheet_screen) redraw(RD_FULL);
	else push(&book_sheet_screen);
}
static void event(const Ev *e) {
	if (pager_event(e, &page, npages(), PG_WRAP | PG_POP1 | PG_FULL)) return;   /* (covers: greys need GC16) */
	if (e->type != EV_TAP) return;
	if (e->hot == HOT_BACK) { pop(); return; }
	if (e->hot == HOT_LOCALSEND) { localsend_books(); return; }   /* (what comes is in the library at the card's close: resume) */
	if (e->hot == HOT_SORT) {
		const char *m = strcmp(sort_mode, "az") ? "az" : "recent";
		snprintf(sort_mode, sizeof(sort_mode), "%s", m);
		char p[512];
		snprintf(p, sizeof(p), "%s/library.sort", kapps_home);
		write_file(p, m);
		qsort(books, nbooks, sizeof(Book), strcmp(sort_mode, "az") ? by_recent : by_title);
		for (int i = 0; i < nbooks; i++) gray_free(&books[i].cover);
		page = 0;
		redraw(RD_FULL);
		return;
	}
	if (e->hot >= HOT_BOOK0 && e->hot < HOT_BOOK0 + nbooks) {
		sel = &books[e->hot - HOT_BOOK0], note[0] = 0;
		push(&book_sheet_screen);
	}
}

static void leave(void) {
	for (int i = 0; i < nbooks; i++) gray_free(&books[i].cover);
}

Screen books_screen = {.name = "books", .enter = enter, .draw = draw, .event = event, .resume = resume, .leave = leave};

/* ---- details ------------------------------------------------------------------------------ */
static struct { char title[512], authors[256], fmt[16], size[24], added[32], opened[32], pub[128], year[8]; } d;
static Gray big;

static void fmt_date(char *out, size_t n, long t) {
	static const char *mon[] = {"Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"};
	out[0] = 0;
	if (t <= 0) return;
	time_t tt = t;
	struct tm *tm = localtime(&tt);
	snprintf(out, n, "%s %d, %d", mon[tm->tm_mon], tm->tm_mday, tm->tm_year + 1900);
}
/* "First Last, First Last" from the catalog's credits JSON */
static void authors_of(const char *json, char *out, size_t n) {
	out[0] = 0;
	const char *p = json;
	while ((p = strstr(p, "\"display\":\""))) {
		p += 11;
		size_t len = strcspn(p, "\"");
		char name[128];
		snprintf(name, sizeof(name), "%.*s", (int)len, p);
		p += len;
		char *c = strstr(name, ", "), fixed[160];
		if (c && !strstr(c + 2, ", ")) {   /* "Last, First" */
			*c = 0;
			snprintf(fixed, sizeof(fixed), "%s %s", c + 2, name);
		} else snprintf(fixed, sizeof(fixed), "%s", name);
		size_t k = strlen(out);
		snprintf(out + k, n - k, "%s%s", k ? ", " : "", fixed);
	}
}
static const char *format_of(const char *mime) {
	if (strstr(mime, "kfx")) return "KFX";
	if (strstr(mime, "mobi8")) return "AZW3";
	if (strstr(mime, "mobipocket")) return "MOBI";
	if (strstr(mime, "topaz")) return "Topaz";
	if (strstr(mime, "pdf")) return "PDF";
	if (!strcmp(mime, "text/plain")) return "Text";
	const char *s = strchr(mime, '/');
	return s ? s + 1 : mime;
}

static void got_details(int st, const char *out, void *ctx) {
	(void)st, (void)ctx;
	char *row = strndup(out, strcspn(out, "\n")), *f[8] = {0};
	int n = 0;
	for (char *q = row; n < 8;) {
		f[n++] = q;
		char *s = strchr(q, '\037');
		if (!s) break;
		*s = 0;
		q = s + 1;
	}
	if (n == 8) {
		snprintf(d.title, sizeof(d.title), "%s", f[0]);
		authors_of(f[1], d.authors, sizeof(d.authors));
		snprintf(d.fmt, sizeof(d.fmt), "%s", format_of(f[2]));
		double b = atof(f[3]);
		if (b >= 1048576) snprintf(d.size, sizeof(d.size), "%.1f MB", b / 1048576);
		else snprintf(d.size, sizeof(d.size), "%.0f KB", b / 1024);
		fmt_date(d.added, sizeof(d.added), atol(f[4]));
		fmt_date(d.opened, sizeof(d.opened), atol(f[5]));
		snprintf(d.pub, sizeof(d.pub), "%s", f[6]);
		/* personal documents often carry an epoch here (the send date): only a real year */
		d.year[0] = 0;
		if ((f[7][0] == '1' || f[7][0] == '2') && strlen(f[7]) >= 5 && f[7][4] == '-')
			snprintf(d.year, sizeof(d.year), "%.4s", f[7]);
	}
	free(row);
	if (top() == &book_screen || top() == &book_sheet_screen) redraw(RD_FULL);
}

static void fill_file_details(const Book *b) {
	if (!b || !b->loc || !b->loc[0]) return;
	struct stat st;
	const char *e = strrchr(b->loc, '.');
	snprintf(d.fmt, sizeof(d.fmt), "%s", e ? e + 1 : "?");
	for (char *c = d.fmt; *c; c++) if (*c >= 'a' && *c <= 'z') *c -= 32;
	if (stat(b->loc, &st) == 0) {
		double sz = (double)st.st_size;
		if (sz >= 1048576) snprintf(d.size, sizeof(d.size), "%.1f MB", sz / 1048576);
		else snprintf(d.size, sizeof(d.size), "%.0f KB", sz / 1024);
		fmt_date(d.added, sizeof(d.added), (long)st.st_mtime);
	}
}

#define COV_W 290.0
#define COV_H 430.0
static void book_enter(void) {
	if (!sel && nbooks) sel = &books[0];   /* (previews) */
	if (!sel) { pop(); return; }
	memset(&d, 0, sizeof(d));
	snprintf(d.title, sizeof(d.title), "%s", sel->title);
	ensure_cover(sel);
	if (sel->thumb) big = image_load(sel->thumb, px(COV_W), px(COV_H));
	if (!sel->uuid[0]) {   /* a file only we read: what the file says */
		fill_file_details(sel);
		return;
	}
	char cmd[1024];
	snprintf(cmd, sizeof(cmd),
		 "sqlite3 -separator \"$(printf '\\037')\" /var/local/cc.db \"SELECT replace(p_titles_0_nominal, char(10), ' '), "
		 "ifnull(j_credits, ''), ifnull(p_mimeType, ''), ifnull(p_diskUsage, 0), ifnull(p_modificationTime, 0), "
		 "ifnull(p_lastAccess, 0), ifnull(p_publisher, ''), ifnull(p_publicationDate, '') FROM Entries "
		 "WHERE p_uuid = '%s';\"",
		 sel->uuid);
	unsigned m = spawn_mark();
	spawn(cmd, got_details, NULL);
	ui_run_since(m, getenv("KAPPS_PREVIEW") ? 3000 : 800);
}
static void book_leave(void) { gray_free(&big); }

static void book_draw(void) {
	clear_screen(WHITE);
	header("Books", NULL, 0);
	double cx = MARGIN, cy = HEADER_H + 30;
	if (big.px) {
		image_draw(&big, (int)lround(X(cx)), (int)lround(Y(cy)));
		round_frame(cx - 1, cy - 1, big.w / U + 2, big.h / U + 2, 2, 1.5, BLACK);
	} else {
		title_card(cx, cy, COV_W, COV_H, d.title, 12, 9);
	}
	double rx = MARGIN + COV_W + 30, rw = DW - MARGIN - rx, y = cy - 6;
	y = text_wrap(SEMI, 13, rx, y, rw, 5, 0, LEFT, BLACK, d.title) + 10;
	if (d.authors[0]) y = text_wrap(SANS, 11, rx, y, rw, 3, 0, LEFT, BLACK, d.authors) + 22;
	char s[200];
	snprintf(s, sizeof(s), "%s · %s", d.fmt[0] ? d.fmt : "…", d.size);
	if (d.fmt[0]) y = text_wrap(SANS, 10, rx, y, rw, 1, 0, LEFT, DARK, s);
	if (d.added[0]) snprintf(s, sizeof(s), "Added %s", d.added), y = text_wrap(SANS, 10, rx, y, rw, 1, 0, LEFT, DARK, s);
	if (d.opened[0]) snprintf(s, sizeof(s), "Last read %s", d.opened), y = text_wrap(SANS, 10, rx, y, rw, 1, 0, LEFT, DARK, s);
	if (d.pub[0]) y = text_wrap(SANS, 10, rx, y, rw, 2, 0, LEFT, DARK, d.pub);
	if (d.year[0]) snprintf(s, sizeof(s), "Published %s", d.year), y = text_wrap(SANS, 10, rx, y, rw, 1, 0, LEFT, DARK, s);

	double gy = cy + (big.px ? big.h / U : COV_H) + 40;
	if (y + 24 > gy) gy = y + 24;
	if (sel->pct > 0) snprintf(s, sizeof(s), "%d%% read", sel->pct);
	else snprintf(s, sizeof(s), "Not started");
	text(SEMI, 11, MARGIN, gy, BLACK, s);
	progress_bar(MARGIN, gy + 48, DW - 2 * MARGIN, 30, sel->pct / 100.0);
	if (sel->sample) text(SANS, 10, MARGIN, gy + 96, DARK, "Sample");
	/* Read (ours) and Read in Kindle (Amazon's reader), whichever apply */
	int ours = sel->ours && !note[0], kindle = sel->uuid[0] != 0;
	const char *msg = reader_preparing() ? reader_preparing() : note[0] ? note : NULL;
	if (msg) text_wrap(SANS, 10, MARGIN, DH - 330, DW - 2 * MARGIN, 3, 0, CENTRE, DARK, msg);
	if (ours && kindle) {
		button(HOT_READ, MARGIN, DH - 270, DW - 2 * MARGIN, 110, "Read", 1);
		button(HOT_KINDLE, MARGIN, DH - 140, DW - 2 * MARGIN, 100, "Read in Kindle", 0);
	} else if (ours) button(HOT_READ, MARGIN, DH - 160, DW - 2 * MARGIN, 120, "Read", 1);
	else if (kindle) button(HOT_KINDLE, MARGIN, DH - 160, DW - 2 * MARGIN, 120, "Read in Kindle", 1);
}

static void read_in_kindle(void);
static void book_event(const Ev *e) {
	if (e->type == EV_TAP && e->hot == HOT_BACK) { pop(); return; }
	if (e->type != EV_TAP || reader_preparing()) return;
	if (e->hot == HOT_READ) { reader_open(sel->loc, sel->title, cant_read); return; }
	if (e->hot == HOT_KINDLE && sel->uuid[0]) read_in_kindle();
}
static void read_in_kindle(void) {
	/* the reader wants the path percent-encoded ("URI Syntax" errors on spaces) */
	char uri[2048] = "app://com.lab126.booklet.reader", *o = uri + strlen(uri);
	for (const unsigned char *p = (const unsigned char *)sel->loc; *p && o < uri + sizeof(uri) - 4; p++) {
		if ((*p >= 'a' && *p <= 'z') || (*p >= 'A' && *p <= 'Z') || (*p >= '0' && *p <= '9') || strchr("/._-", *p))
			*o++ = (char)*p;
		else o += sprintf(o, "%%%02X", *p);
	}
	*o = 0;
	char line[2300];
	snprintf(line, sizeof(line), "%s/logs/library.txt", kapps_home);
	FILE *f = fopen(line, "a");
	if (f) {
		time_t t = time(NULL);
		char ts[32];
		strftime(ts, sizeof(ts), "%F %T", localtime(&t));
		fprintf(f, "%s open %s\n", ts, uri);
		fclose(f);
	}
	char q[2100];
	sh_quote(q, sizeof(q), uri);
	snprintf(line, sizeof(line), "lipc-set-prop com.lab126.appmgrd start %s", q);
	/* say so at once: Amazon's UI takes a moment */
	clear_screen(WHITE);
	char m[600];
	snprintf(m, sizeof(m), "Opening %s…", sel->title);
	text_wrap(SEMI, 13, MARGIN + 30, 440, DW - 2 * MARGIN - 60, 3, 0, CENTRE, BLACK, m);
	update_all(WF_GL16, 0);
	after_exit(line);
}

static void book_resume(void) { note[0] = 0; }

/* ---- the sheet (books_modal): the book, lifted (the user, 2026-11-07, after an open book in three versions and four
 * styles: "as if the book is closed … as if we've lifted the book up and are about to open it"; "the popup to be a large
 * closed book … with smaller buttons below it"; then "make the book larger … just the percent read over the cover") ----
 * Over the grid: a large hardcover seen from the front, a little turned (the page block along its right and bottom
 * edges, the back board behind them), a grey shadow; the cover on its front (no cover: black, the title and authors in
 * white), a hinge groove, and how far you are on a bookmark ribbon hanging from its top. The grid behind it blurred and
 * faded ("so the other book covers aren't a distraction"). Along the screen's foot a bar of small black tiles (of two
 * layouts tried, "buttons along the bottom are great"): Read | Read and Listen | Listen | Chat. Without a voice (the PW2, the Oasis): Read and Chat. Not ours
 * (DRM): Read in Kindle, the only way to read it. */
#define CL_Y (HEADER_H + 18)
#define CL_T 24.0                        /* the book's thickness as seen: right and down */
#define BAR_H 112.0                      /* the tiles' bar along the screen's foot */
static double cl_x0(void) { return MARGIN - 6; }   /* the book's room: from here … */
static double cl_x1(void) { return DW - MARGIN + 6; }   /* … to here */
static double cl_hmax(void) { return DH - BAR_H - 16 - CL_Y - CL_T; }
#define CL_W fmin(cl_x1() - cl_x0() - CL_T, cl_hmax() * 2 / 3)   /* the cover: as large as fits, 2:3 */
#define CL_H (CL_W * 3 / 2)
enum { HOT_ASK_AGENT = 52, HOT_LISTEN_BOOK = 53, HOT_READ_ALONG = 55, HOT_BOOK_MORE = 57, HOT_BOOKFACE = 58, HOT_TRAY = 59 };
static Gray small;   /* the cover, fitted to CL_W × CL_H */
static int keep_sheet;   /* 1 while the ... info popup is over book_sheet_screen */
extern Screen book_info_screen;
extern Screen book_del_screen;
static int sh_ours(void) { return sel->ours && !note[0]; }
static int sh_voice(void) { return sh_ours() && reader_tts_cmd; }
static Rect sheet_area(void) { return drect(0, 0, DW, DH); }

/* the tiles' drawings (white on black) */
static void icon_headphones(double cx, double cy, double s, int g) {
	arc(cx, cy + s * 0.06, s * 0.36, s * 0.07, 180, 360, g);
	round_rect(cx - s * 0.46, cy + s * 0.02, s * 0.2, s * 0.36, s * 0.07, g);
	round_rect(cx + s * 0.26, cy + s * 0.02, s * 0.2, s * 0.36, s * 0.07, g);
}
static void icon_open_book(double cx, double cy, double s, int g) {   /* an open book, lines on its pages */
	double l[] = {cx - s * 0.48, cy - s * 0.26, cx - s * 0.03, cy - s * 0.18, cx - s * 0.03, cy + s * 0.30, cx - s * 0.48, cy + s * 0.22};
	double r[] = {cx + s * 0.03, cy - s * 0.18, cx + s * 0.48, cy - s * 0.26, cx + s * 0.48, cy + s * 0.22, cx + s * 0.03, cy + s * 0.30};
	polygon(l, 4, g), polygon(r, 4, g);
	int ink = g == WHITE ? BLACK : WHITE;
	for (int k = 0; k < 3; k++) {
		double y = cy - s * 0.08 + k * s * 0.11;
		line(cx - s * 0.38, y - s * 0.02, cx - s * 0.12, y + s * 0.02, s * 0.035, ink);
		line(cx + s * 0.12, y + s * 0.02, cx + s * 0.38, y - s * 0.02, s * 0.035, ink);
	}
}
typedef struct { int id; const char *label; void (*ic)(double, double, double, int); } SheetBtn;
static int sheet_buttons(SheetBtn *b) {   /* Read | Read and Listen | Listen | Chat, whichever apply */
	int n = 0;
	if (sh_ours()) {
		b[n++] = (SheetBtn){HOT_READ, "Read", icon_open_book};
		if (sh_voice()) {
			b[n++] = (SheetBtn){HOT_READ_ALONG, "Read and Listen", icon_speaking_head};
			b[n++] = (SheetBtn){HOT_LISTEN_BOOK, "Listen", icon_headphones};
		}
		b[n++] = (SheetBtn){HOT_ASK_AGENT, "Chat", icon_bot_head};
	} else if (sel->uuid[0]) b[n++] = (SheetBtn){HOT_KINDLE, "Read in Kindle", icon_open_book};
	return n;
}

static void sheet_enter(void) {
	if (!sel && nbooks) sel = &books[0];   /* (previews) */
	if (!sel) { pop(); return; }
	keep_sheet = 0;
	memset(&d, 0, sizeof(d));
	snprintf(d.title, sizeof(d.title), "%s", sel->title);
	ensure_cover(sel);
	if (sel->thumb) small = image_load(sel->thumb, px(CL_W), px(CL_H));
	if (!sel->uuid[0]) { fill_file_details(sel); return; }
	char cmd[1024];   /* (the author, from the catalog: book_enter's query) */
	snprintf(cmd, sizeof(cmd),
		 "sqlite3 -separator \"$(printf '\\037')\" /var/local/cc.db \"SELECT replace(p_titles_0_nominal, char(10), ' '), "
		 "ifnull(j_credits, ''), ifnull(p_mimeType, ''), ifnull(p_diskUsage, 0), ifnull(p_modificationTime, 0), "
		 "ifnull(p_lastAccess, 0), ifnull(p_publisher, ''), ifnull(p_publicationDate, '') FROM Entries "
		 "WHERE p_uuid = '%s';\"",
		 sel->uuid);
	unsigned m = spawn_mark();
	spawn(cmd, got_details, NULL);
	ui_run_since(m, getenv("KAPPS_PREVIEW") ? 3000 : 400);
}
static void sheet_leave(void) { gray_free(&small); }
static void sheet_draw(void) {
	double w = small.px ? small.w / U : CL_W, h = small.px ? small.h / U : CL_H, t = CL_T;
	double x = cl_x0() + (cl_x1() - cl_x0() - w - t) / 2, y = CL_Y + (cl_hmax() - h) / 2;
	HeaderBtn shb[] = {{"\xe2\x80\xa6", HOT_BOOK_MORE}};   /* ... info & delete popup; no + or Recent while book is lifted */
	header_n("Read Along", shb, 1);
	blur_rect(drect(0, HEADER_H, DW, DH - BAR_H - HEADER_H), px(9), 150);   /* (the grid behind: soft, faded) */
	round_rect(x + t + 10, y + t + 12, w, h, 8, 0x99);   /* (the shadow: lifted off the blurred shelf) */
	round_rect(x + t, y + t, w, h, 6, BLACK);              /* the back board */
	double pb[] = {x + w - 2, y + 5, x + w + t - 5, y + t + 2, x + w + t - 5, y + h + t - 5, x + 5, y + h + t - 5, x + 3, y + h - 2};
	polygon(pb, 5, WHITE);                                 /* the page block between the boards */
	for (int k = 1; k <= 4; k++) {                         /* its pages, as lines */
		double o = k * (t - 6) / 5.0;
		line(x + w + o - 1, y + 5 + o, x + w + o - 1, y + h - 2 + o, 1, BLACK);
		line(x + 5 + o, y + h + o - 1, x + w + o - 1, y + h + o - 1, 1, BLACK);
	}
	if (small.px) image_draw(&small, (int)lround(X(x)), (int)lround(Y(y)));
	else {
		round_rect(x, y, w, h, 6, BLACK);
		double ay = y + h - 140;   /* (the authors at the foot; the title above them, as many lines as fit) */
		text_wrap(BOLD, 20, x + 56, y + 110, w - 100, (int)((ay - 40 - (y + 110)) / line_h(BOLD, 20)), 0, CENTRE, WHITE, d.title);
		if (d.authors[0]) text_wrap(SANS, 12, x + 56, ay, w - 100, 2, 0, CENTRE, WHITE, d.authors);
	}
	round_frame(x - 1, y - 1, w + 2, h + 2, 6, 2.5, BLACK);   /* the front board's edge */
	line(x + 20, y + 3, x + 20, y + h - 3, 1.8, small.px ? BLACK : DARK);   /* the hinge, a groove */
	/* how far you are: a bookmark ribbon hanging from the top, near the right (white-edged: it reads on any cover) */
	char pl[32] = "";
	if (sel->pct > 0) snprintf(pl, sizeof(pl), "%d%%", sel->pct);
	else if (sel->sample) snprintf(pl, sizeof(pl), "Sample");
	if (pl[0]) {
		double rw = sel->pct > 0 ? 76 : 100, rh = 118, rx = x + w - 40 - rw, ry = y - 8;
		double rib[] = {rx, ry, rx + rw, ry, rx + rw, ry + rh, rx + rw / 2, ry + rh - 20, rx, ry + rh};
		double out[] = {rx - 3, ry, rx + rw + 3, ry, rx + rw + 3, ry + rh + 4, rx + rw / 2, ry + rh - 16, rx - 3, ry + rh + 4};
		polygon(out, 5, WHITE), polygon(rib, 5, BLACK);
		text_box(BOLD, sel->pct > 0 ? 11 : 9, rx, ry + 22, rw, 50, CENTRE, WHITE, pl);
	}
	hot_plain(HOT_BOOKFACE, x, y, w + t, h + t);   /* (the cover takes the tap, so it isn't "outside"; nothing inverts on it) */
	const char *m = reader_preparing() ? reader_preparing() : note[0] ? note : NULL;
	if (m) {   /* (a book being made ready, or why it can't be read: on a card over the cover's foot) */
		double mw = w - 60, mh = 100, mx = x + 30, my = y + h - mh - 30;
		round_rect(mx, my, mw, mh, 14, WHITE);
		round_frame(mx, my, mw, mh, 14, 2.5, BLACK);
		text_wrap(SANS, 9, mx + 16, my + 14, mw - 32, 2, 0, CENTRE, BLACK, m);
	}
	SheetBtn b[4];
	int n = sheet_buttons(b);
	/* the bar along the screen's foot, the tiles in a row, each word under its tile */
	double by = DH - BAR_H;
	fill_rect(0, by, DW, BAR_H, WHITE);
	hline(0, DW, by, 2.5, BLACK);
	hot(HOT_TRAY, 0, by, DW, BAR_H, 0);
	double ts = 54, cell = (DW - 2 * MARGIN) / (n > 0 ? n : 1), gy = by + 10, pt = 8.5;
	for (int i = 0; i < n; i++)   /* (one size for all the words: the longest fits) */
		while (pt > 6.5 && text_w(BOLD, pt, b[i].label) > cell - 10) pt -= 0.25;
	for (int i = 0; i < n; i++) {
		double cx = MARGIN + cell * (i + 0.5);
		round_rect(cx - ts / 2, gy, ts, ts, ts * 0.24, BLACK);
		if (b[i].ic) b[i].ic(cx, gy + ts / 2, ts * 0.6, WHITE);
		text_box(BOLD, pt, cx - cell / 2 + 4, gy + ts + 4, cell - 8, 36, CENTRE, BLACK, b[i].label);
		hot(b[i].id, cx - cell / 2 + 4, by + 2, cell - 8, BAR_H - 2, 14);
	}
}
static void ask_ready(const char *dir, const char *title) {   /* (the book in the cache: the Agent's chat about it) */
	if (top() != &book_sheet_screen) return;
	agent_ask(dir, title && *title ? title : sel->title);
}
static void open_ours(int listen) {   /* 0 read, 1 the player, 2 read along (the page, the voice going) */
	snprintf(reader_cover, sizeof(reader_cover), "%s", sel->thumb ? sel->thumb : "");
	snprintf(reader_author, sizeof(reader_author), "%s", d.authors);
	reader_listen_next = listen;
	reader_open(sel->loc, sel->title, cant_read);
}
static void sheet_event(const Ev *e) {
	if (e->type == EV_SWIPE && e->dir == 'd') { pop(); return; }
	if (e->type != EV_TAP) return;
	if (reader_preparing()) return;   /* (a book being made ready: it opens by itself) */
	if (e->hot == HOT_BOOK_MORE) { keep_sheet = 1; push(&book_info_screen); return; }
	if (e->hot == HOT_BACK) { pop(); return; }
	if (e->hot == HOT_READ) { open_ours(0); return; }
	if (e->hot == HOT_LISTEN_BOOK) { open_ours(1); return; }
	if (e->hot == HOT_READ_ALONG) { open_ours(2); return; }
	if (e->hot == HOT_KINDLE && sel->uuid[0]) { read_in_kindle(); return; }
	if (e->hot == HOT_ASK_AGENT) { reader_prepare(sel->loc, sel->title, ask_ready, cant_read); return; }
	if (e->hot == HOT_BOOKFACE) return;   /* (the book itself: nothing, not a close) */
	if (e->hot == HOT_TRAY) return;   /* (the tray between its tiles: nothing) */
	pop();   /* (off the book and its tray: close) */
}
static void sheet_resume(void) {   /* back from the Reader or the Agent: the grid; back from ... info: keep sheet */
	if (keep_sheet) { keep_sheet = 0; redraw(RD_FAST); return; }
	if (!quit) pop();
}
Screen book_sheet_screen = {.name = "book_sheet", .enter = sheet_enter, .draw = sheet_draw, .event = sheet_event,
			    .resume = sheet_resume, .leave = sheet_leave, .overlay = 1, .area = sheet_area};

/* ---- Book Info popup (...) and separate Delete Confirmation popup (AGENTS.md: no single-tap delete) ---- */
#define BI_X MARGIN
#define BI_W (DW - 2 * MARGIN)
#define BI_H 540.0
#define BI_Y 236.0
enum { HOT_BI_CARD = 70, HOT_BI_CLOSE, HOT_BI_DEL, HOT_BD_CANCEL, HOT_BD_DELETE };

static int book_can_delete(const Book *b) {
	if (!b || !b->loc || !b->loc[0]) return 0;
	if (strstr(b->loc, "/dictionaries/")) return 0;
	struct stat st;
	return stat(b->loc, &st) == 0 && S_ISREG(st.st_mode);
}

static Rect bi_area(void) { return drect(BI_X - 6, BI_Y - 6, BI_W + 18, BI_H + 18); }
static void bi_draw(void) {
	if (!sel) return;
	card_frame(BI_X, BI_Y, BI_W, BI_H);
	hot_plain(HOT_BI_CARD, BI_X, BI_Y, BI_W, BI_H);
	double x = BI_X + 30, w = BI_W - 60, y = BI_Y + 26;
	y = text_wrap(BOLD, 13, x, y, w, 3, 0, LEFT, BLACK, d.title[0] ? d.title : sel->title) + 8;
	if (d.authors[0]) y = text_wrap(SANS, 10.5, x, y, w, 2, 0, LEFT, DARK, d.authors) + 8;
	hline(x, x + w, y + 4, 1.5, LIGHT);
	y += 18;
	char s[260];
	if (d.fmt[0] || d.size[0]) {
		snprintf(s, sizeof(s), "%s%s%s", d.fmt[0] ? d.fmt : "Book", (d.fmt[0] && d.size[0]) ? " \xc2\xb7 " : "", d.size);
		y = text_wrap(SEMI, 10, x, y, w, 1, 0, LEFT, BLACK, s) + 6;
	}
	if (sel->pct > 0) snprintf(s, sizeof(s), "Progress: %d%% read", sel->pct);
	else snprintf(s, sizeof(s), "Progress: Not started");
	y = text_wrap(SANS, 10, x, y, w, 1, 0, LEFT, DARK, s) + 4;
	if (d.added[0]) snprintf(s, sizeof(s), "Added %s", d.added), y = text_wrap(SANS, 10, x, y, w, 1, 0, LEFT, DARK, s) + 4;
	if (d.opened[0]) snprintf(s, sizeof(s), "Last read %s", d.opened), y = text_wrap(SANS, 10, x, y, w, 1, 0, LEFT, DARK, s) + 4;
	if (d.pub[0]) y = text_wrap(SANS, 9.5, x, y, w, 1, 0, LEFT, DARK, d.pub) + 4;
	if (d.year[0]) snprintf(s, sizeof(s), "Published %s", d.year), y = text_wrap(SANS, 9.5, x, y, w, 1, 0, LEFT, DARK, s) + 4;
	if (sel->loc && sel->loc[0]) {
		const char *base = strrchr(sel->loc, '/');
		base = base ? base + 1 : sel->loc;
		if (y + 44 < BI_Y + BI_H - 108)
			text_wrap(SANS, 8.5, x, y + 6, w, 2, 0, LEFT, GRAY, base);
	}
	double by = BI_Y + BI_H - 102, bh = 74;
	if (book_can_delete(sel)) {
		double dw = 78;
		button(HOT_BI_CLOSE, x, by, w - dw - 16, bh, "Close", 1);
		double dx = x + w - dw;
		round_rect(dx, by, dw, bh, 18, WHITE);
		round_frame(dx, by, dw, bh, 18, 2.5, BLACK);
		icon_trash(dx + dw / 2, by + bh / 2 + 2, 38, BLACK);
		hot(HOT_BI_DEL, dx - 4, by - 4, dw + 8, bh + 8, 18);
	} else {
		button(HOT_BI_CLOSE, x, by, w, bh, "Close", 1);
	}
}
static void bi_event(const Ev *e) {
	if (e->type != EV_TAP) return;
	if (e->hot == HOT_BI_DEL && book_can_delete(sel)) { push(&book_del_screen); return; }
	if (e->hot == HOT_BI_CARD) return;
	pop();   /* (Close, or tap outside card: return to lifted book sheet) */
}
Screen book_info_screen = {.name = "book_info", .draw = bi_draw, .event = bi_event, .overlay = 1, .area = bi_area, .blur = 1};

/* Delete confirmation card sits high (y=196..516), far away from the trash icon at y=674..748 */
#define BD_X MARGIN
#define BD_W (DW - 2 * MARGIN)
#define BD_H 320.0
#define BD_Y 196.0
static Rect bd_area(void) { return drect(BD_X - 6, BD_Y - 6, BD_W + 18, BD_H + 18); }
static void bd_draw(void) {
	card_frame(BD_X, BD_Y, BD_W, BD_H);
	icon_trash(BD_X + 58, BD_Y + 60, 48, BLACK);
	text_box(SEMI, 14, BD_X + 98, BD_Y + 28, BD_W - 128, 64, LEFT, BLACK, "Delete this book?");
	text_wrap(SANS, 10, BD_X + 30, BD_Y + 102, BD_W - 60, 2, 0, LEFT, DARK,
		  sel && sel->title ? sel->title : "This book");
	text_box(SANS, 9, BD_X + 30, BD_Y + 170, BD_W - 60, 32, LEFT, GRAY, "The file will be removed from this Kindle.");
	double bw = (BD_W - 90) / 2;
	button(HOT_BD_CANCEL, BD_X + 30, BD_Y + BD_H - 110, bw, 82, "Cancel", 1);
	button(HOT_BD_DELETE, BD_X + 60 + bw, BD_Y + BD_H - 110, bw, 82, "Delete", 0);
}
static void bd_event(const Ev *e) {
	if (e->type != EV_TAP) return;
	if (e->hot != HOT_BD_DELETE) { pop(); return; }
	int ok = 0;
	if (sel && sel->loc && sel->loc[0]) {
		char cov_prefix[700];
		snprintf(cov_prefix, sizeof(cov_prefix), "%s/cache/books/covers/", kapps_home);
		if (sel->thumb && !strncmp(sel->thumb, cov_prefix, strlen(cov_prefix))) unlink(sel->thumb);
		if (unlink(sel->loc) == 0) {
			logm("books: deleted %s", sel->loc);
			ok = 1;
		} else {
			logm("books: delete failed %s (%s)", sel->loc, strerror(errno));
		}
	}
	keep_sheet = 0;
	sel = NULL;
	pop();   /* close delete confirmation */
	if (top() == &book_info_screen) pop();   /* close ... info popup (sheet_resume pops book_sheet_screen -> books_screen reloads!) */
	toast(ok ? "Book deleted" : "Could not delete that file");
}
Screen book_del_screen = {.name = "book_delete", .draw = bd_draw, .event = bd_event, .overlay = 1, .area = bd_area, .blur = 1};

Screen book_screen = {.name = "book", .enter = book_enter, .draw = book_draw, .event = book_event, .resume = book_resume,
		      .leave = book_leave};
