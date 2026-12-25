/*
 * bookdirs.h — where the slate's books and audiobooks are kept (bookdirs.c): one answer for the apps that show them and
 * for whatever files a new one (LocalSend, a Python app).
 */
#ifndef CYBERSLATE_BOOKDIRS_H
#define CYBERSLATE_BOOKDIRS_H
#include <stddef.h>

const char *books_dirs(void);                  /* the folders books are looked for in, space-separated (CYBERSLATE_BOOKS, else /mnt/us/books /mnt/us/documents) */
void books_write_dir(char *o, size_t n);       /* the first of them: where a new book is saved */
const char *audiobooks_dir(void);              /* AUDIOBOOKS_DIR, else /mnt/us/audiobooks: a folder a book */
int audiobook_ext_ok(const char *path);        /* a file Audiobooks plays, by its name */
void os_on_audiobook_added(void (*fn)(void));  /* a listener told when a book is filed into audiobooks_dir */
void bookdirs_audiobook_added(void);           /* (localsend.c, pyapp_books.c) a book came into audiobooks_dir */
typedef struct {
	void (*open_dir)(const char *dir, int from_chat);
	void (*open_find)(const char *path, const char *title, const char *quote, const char *chapter,
			  void (*failed)(const char *why));
	void (*open_file)(const char *path, const char *title, const char *author, const char *cover,
			  int listen, void (*failed)(const char *why));
} OsReader;
void os_reader_register(const OsReader *r);
void bookdirs_open_dir(const char *dir, int from_chat);
void bookdirs_open_find(const char *path, const char *title, const char *quote, const char *chapter,
			void (*failed)(const char *why));
void bookdirs_open_file(const char *path, const char *title, const char *author, const char *cover,
			int listen, void (*failed)(const char *why));
void os_recordings_register(void (*list_fn)(void (*add)(const char *key, const char *title, const char *sub, long when)),
			    int (*dir_fn)(const char *key, char *dir, size_t n));
void bookdirs_recordings(void (*add)(const char *key, const char *title, const char *sub, long when));
int bookdirs_transcript_dir(const char *key, char *dir, size_t n);
#endif
