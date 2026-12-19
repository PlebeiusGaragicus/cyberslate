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
	char book[600];                 /* the book's folder, if one is among them (its tools run on it) */
} BookCtx;
#define BOOKCTX_MAX 4                   /* things a chat is about: one book at most, papers, articles, transcripts */
/* DIR's instructions. VOICE: for a spoken conversation (short answers, a text cut to what a call can carry).
 * CONTEXT: the model's window in tokens (a text longer than it can take is cut, and says so). 0 = OUT filled;
 * -1 = DIR is not an ingested item. */
int bookctx_load(const char *dir, const char *home, int voice, long context, BookCtx *out);
/* … several (DIRS: up to BOOKCTX_MAX; the first book among them is the one, the rest are documents after it). WHOLE:
 * a book sent whole when it fits CONTEXT (not spoken), with no tools; KIND and TITLE: the book's, else the first's */
int bookctx_load_many(const char *const *dirs, int n, const char *home, int voice, int whole, long context, BookCtx *out);
int bookctx_fits(const char *dir, const char *home, long context, long *tokens);   /* the book whole fits CONTEXT; TOKENS: its size */
/* the book's tools as [{"name", "description", "input_schema"}, …] (malloc'd) */
char *bookctx_tools(void);
#endif
