/*
 * booktools.h — a book (the Reader's ingest cache) as files an LLM can read:
 * toc.md and ch/NN-slug.md, one paragraph per line; and the tools BookChat gives
 * the model (docs/proposal-book-chat.md, after the user's PlebChat).
 */
#ifndef KAPPS_BOOKTOOLS_H
#define KAPPS_BOOKTOOLS_H

typedef struct {
	char path[96], title[200];
	char **line;   /* paragraphs, style marks removed */
	int nlines, words;
} BChap;
typedef struct {
	char dir[600], title[256], author[256];
	BChap *ch;
	int nch, words;
	int reading;   /* the chapter the Reader is on (0-based), -1 = not opened there */
	int reading_from, reading_to;   /* the lines (0-based) of that chapter on its screen, -1 = unknown */
	int reading_pct;                /* how far through the book the Reader is (%), -1 = unknown */
} Book;

Book *book_load(const char *dir, const char *home);   /* NULL if it isn't an ingested book */
void book_free(Book *b);
/* "- ch/NN-slug.md — Title (N words)" per chapter */
char *book_inventory(const Book *b);
/* the tools' definitions for the API ("tools": [...]) */
const char *book_tools_json(void);
/* run tool NAME (ls, read, grep, search) with ARGS (a JSON object); returns the result text (malloc'd) */
char *book_tool(Book *b, const char *name, const char *args);
/* a call, short, for beside its tool's icon (icon_tool): "ch/09", "“Gage” in ch/09", "chapters" */
void book_tool_chip(const char *name, const char *args, char *out, int n);
/* the book's text in tokens, about (bytes / 3.6; llm.c: whether the whole book fits) */
long llm_book_tokens(const Book *b);
#endif
