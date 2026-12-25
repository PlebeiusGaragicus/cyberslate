/*
 * app_books.h — what Books' rows in the app table name (src/shell/app_apps.c), and the Reader as another app uses it
 * (Storytime's stories, Papers, the Assistant's picker): a book found, made ready and opened.
 */
#ifndef APP_BOOKS_H
#define APP_BOOKS_H
#include <stddef.h>

#include "ui.h"

extern Screen books_screen, book_sheet_screen, book_info_screen, reader_screen, reader_toc_screen;
double reader_settings(double y);
int reader_settings_tap(const Ev *e);
void reader_setup(void);   /* Listen's player and Reader hooks, to the system (os.h) */

/* ---- The books on the slate (reader_store.c) ---- */
void reader_find_cmd(char *cmd, size_t n);
int reader_cached(const char *path, char sha[65]);
void reader_remember(const char *path, const char *sha);
int reader_progress(const char *sha, long *when);
/* Amazon catalog filter (/var/local/cc.db): sideloaded docs (PDOC) or Calibre EBOK (UUID key) */
#define LIBRARY_WHERE                                                                                       \
	"p_type = 'Entry:Item' AND (p_cdeType = 'PDOC' OR (p_cdeType = 'EBOK' AND p_cdeKey LIKE "             \
	"'________-____-____-____-____________')) AND p_location LIKE '/mnt/us/%' AND p_isVisibleInHome = 1 " \
	"AND p_location NOT LIKE '%/My Clippings.txt' AND p_mimeType IN ('application/x-mobipocket-ebook', "     \
	"'application/x-mobi8-ebook', 'application/x-topaz-ebook', 'application/x-kfx-ebook', 'application/pdf', " \
	"'text/plain')"

/* ---- One of them opened (reader_store.c) ---- */
void reader_open(const char *path, const char *title, void (*failed)(const char *why));
const char *reader_preparing(void);
void reader_prepare(const char *path, const char *title, void (*ready)(const char *dir, const char *title),
		    void (*failed)(const char *why));
void reader_open_find(const char *path, const char *title, const char *quote, const char *chapter_title,
		      void (*failed)(const char *why));
void reader_open_dir(const char *dir);
extern char reader_cover[600], reader_author[256];
extern int reader_listen_next;   /* 1: audiobook-style player; 2: page read-aloud */
extern int reader_from_chat;     /* set before reader_open_dir by Agent's Read › */

#endif
