/*
 * bookctx.h — what a model is told about one thing the user has (a book, a paper, an article, a recording's
 * transcript: a folder of the Reader's cache, cache/books/NAME), and whether it gets the book's tools (booktools.h).
 */
#ifndef CYBERSLATE_BOOKCTX_H
#define CYBERSLATE_BOOKCTX_H
typedef struct {
	char kind[16];                  /* "book" | "paper" | "article" | "recording" */
	char title[256], author[256];
	char *system;                   /* the instructions, the text in them unless it is a book (malloc'd) */
	int tools;                      /* 1: a book: the model looks it up with ls, read, grep, search (book_tool) */
} BookCtx;
/* DIR's instructions. VOICE: for a spoken conversation (short answers, a text cut to what a call can carry).
 * CONTEXT: the model's window in tokens (a text longer than it can take is cut, and says so). 0 = OUT filled;
 * -1 = DIR is not an ingested item. */
int bookctx_load(const char *dir, const char *home, int voice, long context, BookCtx *out);
/* the book's tools as [{"name", "description", "input_schema"}, …] (malloc'd) */
char *bookctx_tools(void);
#endif
