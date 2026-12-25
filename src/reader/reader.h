/*
 * reader.h — the book reader engine: ingest a book once into the normalised
 * format, then lay out and draw a chapter.
 *
 * Everything here is plain C with no UI dependency except layout.c, which uses
 * the toolkit's text/draw helpers (ui.h). Ingest (zip.c, xml.c, html.c, mobi.c,
 * kfx.c, latexml.c, ingest.c) runs on the Mac host and on the device with the
 * same code.
 */
#ifndef CYBERSLATE_READER_H
#define CYBERSLATE_READER_H

#include <stddef.h>

/* ---- the block model --------------------------------------------------------- */
enum {
	BK_P = 0, BK_H1, BK_H2, BK_H3, BK_H4, BK_H5, BK_H6,
	BK_QUOTE, BK_LI, BK_VERSE, BK_PRE, BK_HR, BK_IMG, BK_NOTE, BK_BREAK,
};
enum { AL_LEFT = 0, AL_CENTER, AL_RIGHT };
enum { BF_KEEP = 1, BF_NOINDENT = 2, BF_BULLET = 4, BF_AFTER_IMG = 8 /* html.c's, during a parse only */ };

/* A block's text uses two control markers (kept out of real text at ingest):
 *   \x1f<f>  a style run: f is r (regular), b (bold), i (italic), m (mono),
 *            s (superscript) or u (subscript); the style lasts until the next mark
 *   \x1e     a hard line break inside the block (verse, pre, <br>) */
int reader_words(const char *s);   /* (ingest.c) the words in a block's text, its markers left out */
typedef struct {
	int kind, align, indent, space_before, space_after, flags;
	char *text;
} Block;

typedef struct { Block *b; int n, cap; } Chapter;

Chapter *chapter_new(void);
Block *chapter_add(Chapter *c, int kind);
void chapter_free(Chapter *c);
int chapter_write(const Chapter *c, const char *path);
Chapter *chapter_load(const char *path);

/* html.c: one parsed XHTML tree → blocks (appends to OUT) */
struct XNode;
void html_to_blocks(struct XNode *root, Chapter *out, char *log, size_t logn);

/* ---- ingest (once per book) -------------------------------------------------- */
/* Returns 0 on success, -1 on refusal/error. LOG (if given) receives the human
 * ingest report. OUT_DIR is created; the normalised book goes under it. */
int reader_ingest(const char *epub_path, const char *out_dir, char *log, size_t logn);
/* Extract & cache an EPUB's embedded cover image (JPEG/PNG/GIF/BMP) under CACHE_DIR, keyed by
 * path + size + mtime. Writes the cached file path to OUT and returns 1, or returns 0 if none. */
int reader_epub_cover(const char *epub_path, const char *cache_dir, char *out, size_t outn);

/* ---- arXiv papers (latexml.c) ---------------------------------------------------- */
/* DIR/info (the Papers app's: id=, title=, authors=, published=, primary=, cats=, comment=, abstract=) and
 * DIR/source.html (arXiv's LaTeXML HTML, if it has one) → the book in DIR (meta kind=paper, toc, ch/) and
 * DIR/paper.md (the whole text for the Agent, the math as LaTeX). 0 on success; LOG gets the report. */
int paper_ingest(const char *dir, char *log, size_t logn);
/* LaTeX math → text: the Reader's style marks (super/subscripts, italic letters), DISPLAY: \\ breaks lines */
char *tex_to_text(const char *tex, int display);
char *tex_to_plain(const char *tex);          /* the same, plain: superscripts as ² or ^(…) */
char *tex_inline(const char *s, int marks);   /* text with $…$ math in it (a title, an abstract): one line */
char *tex_md_rich(const char *s);             /* … for rich.c: super/subscripts as style marks, a display equation a paragraph of its own */
char *tex_md_plain(const char *s);            /* Markdown (a model's answer): its math as plain text; NULL = none */

/* ---- layout and drawing (once per chapter per settings) ----------------------- */
typedef struct {
	double pt;        /* body size, design points */
	double x, w;      /* text column (or full spread rect when cols==2), design units */
	double top, bottom;
	int justify;      /* 1: Knuth-Plass optimal justification + micro-tracking + optical margins */
	int serif;        /* 0: SANS, 1: SERIF, 2: BOOK_R..BOOK_BI swappable reading font family */
	double spacing;   /* line height as a multiple of the font's (0 = 1.24) */
	const char *dir;  /* the book's cache dir, for its pictures (img/); NULL: pictures are boxes with their text */
	int hyphen;       /* 1: TeX/Liang English hyphenation + explicit dash/slash breaks */
	int cols;         /* 1: single column; 2: open-book 2-column landscape spread */
	int para_gap;     /* 0: classic print first-line indent (1.35em); 1: modern block spacing (0.45em gap) */
	int theme;        /* 0: Paper white, 1: Warm Sepia (color panels), 2: Night dark */
} LayoutOpts;

typedef struct Layout Layout;
Layout *layout_chapter(const Chapter *c, const LayoutOpts *o);
int layout_pages(const Layout *l);
int layout_words(const Layout *l);
void layout_draw(const Layout *l, int page);   /* draws into the fb, no refresh */
/* positions by paragraph (the chapter's block index), so they survive a relayout */
int layout_page_first_block(const Layout *l, int page);   /* -1 if the page has no text */
int layout_page_last_block(const Layout *l, int page);
int layout_page_of_block(const Layout *l, int block);     /* the page showing that block's start */
void layout_free(Layout *l);
/* the positioned words one by one, in reading order (a word too wide for the column is several), for listening: what
 * to say and where to underline it. gap: a space (or a line break in the text) before it; sup: a super/subscript (a
 * note's mark); caption: an image's stand-in text. x, y: where text() draws it (y the top of its line box) */
typedef struct { int page, blk, font, gap, sup, caption; double x, y, pt; const char *s; int kind; } LayoutWord;   /* kind: BK_* */
int layout_nwords(const Layout *l);
int layout_word(const Layout *l, int i, LayoutWord *out);   /* 0 past the end */

/* ---- host harness ------------------------------------------------------------ */
int reader_cmd_main(int argc, char **argv);       /* reader-ingest | reader-info */
int reader_render_main(int argc, char **argv);    /* reader-page (needs ui_init) */
/* SHA-256 of a file as 64 lowercase hex chars (the cache key). BearSSL. */
void reader_sha256_file(const char *path, char out[65]);

#endif
