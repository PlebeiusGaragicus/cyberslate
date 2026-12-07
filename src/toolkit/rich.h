/*
 * rich.h — lays out Markdown (or plain text) into pages for reading: headings,
 * paragraphs with bold and code, lists, quotes, code blocks, tables (as rows),
 * rules. Links show their text, images and web addresses a short stand-in,
 * Nostr mentions the person's name. Characters the fonts don't have (emoji) are
 * left out. The Nostr reader uses it, and so will anything else that shows
 * articles (the planned newsletter Inbox).
 */
#ifndef KAPPS_RICH_H
#define KAPPS_RICH_H

typedef struct Rich Rich;
typedef const char *(*rich_name_fn)(const char *pubkey_hex);   /* "" = unknown */

typedef struct {
	int markdown;            /* 0: plain text (blank lines = paragraphs, newlines kept) */
	double pt;               /* body size (design points) */
	double x, w;             /* text column */
	double first_top;        /* where page 1's text starts (a title block may sit above it) */
	double top, bottom;      /* the text area of the other pages */
	rich_name_fn name;       /* for nostr:npub… mentions; NULL = short npub */
	/* embeds (optional): a picture's cached file and size, NULL = not there (a stand-in is shown) */
	const char *(*image)(const char *url, int *w, int *h);
	/* a quoted note (nostr:note1… / nevent1…) by id: its author and text, 0 = found */
	int (*quote)(const char *id_hex, const char **who, const char **text);
	/* the type (2026-12-03, kit.ArticleScreen's Aa; 0 each: as before): serif fonts, lines LH × spacing apart (0: 1.18),
	 * lines that wrap justified */
	int serif, justify;
	double spacing;
} RichOpts;

Rich *rich_layout(const char *text, const RichOpts *o);
int rich_pages(const Rich *r);
int rich_words(const Rich *r);     /* for "N min read" */
void rich_draw(const Rich *r, int page);
/* scrolling text (lay it out with a bottom too far to reach: one page): drawn moved by DX, DY; only what
 * falls between YMIN and YMAX (after the move) is drawn */
void rich_draw_at(const Rich *r, int page, double dx, double dy, double ymin, double ymax);
/* the right edge of the widest line and the bottom of the last thing (page 0's coordinates) */
void rich_extent(const Rich *r, double *right, double *bottom);
/* a text taller than what shows it, in parts (a chat's long answer as rows): the tops of lines at least STEP apart
 * (page 0's coordinates; N at most, how many is returned), and the lines whose top is in [Y0, Y1) drawn moved by DX, DY:
 * parts cut at those tops neither overlap nor leave a line out */
int rich_breaks(const Rich *r, double step, double *ys, int n);
int rich_pieces(const Rich *r);  /* its laid-out pieces: rich_breaks gives no more tops than that */
/* where its [words](address) links are drawn (page 0's coordinates): a box per line of a link's words, N at most (how
 * many is returned; never more than rich_pieces); rich_link_url gives a box's address */
typedef struct { float x, y, w, h; int link; } RLinkRect;
int rich_link_rects(const Rich *r, RLinkRect *out, int n);
const char *rich_link_url(const Rich *r, int link);
/* its words whose lines start from Y0 to before Y1 (page 0's coordinates), as plain text: a line a line, a space
 * between words (what a page says aloud; what an AI is told the reader is looking at). Malloc'd */
char *rich_text_between(const Rich *r, double y0, double y1);
/* the words from Y0 to Y1 as boxes (page 0's), in reading order: up to N in OUT; returns how many. SEP: what comes
 * before it as rich_text_between joins them ("" glued, ' ' a space, '\n' a new line); OFF: its text in rich_word_text */
typedef struct { double x, y, w, h; char sep; int i; } RWordBox;
int rich_words_between(const Rich *r, double y0, double y1, RWordBox *out, int n);
const char *rich_word_text(const Rich *r, int i);
void rich_draw_slice(const Rich *r, double dx, double dy, double y0, double y1);
void rich_free(Rich *r);
/* one line of plain text for lists: Markdown and links stripped, URLs shortened, no emoji */
void rich_snippet(const char *text, char *out, int n, rich_name_fn name);

#endif
