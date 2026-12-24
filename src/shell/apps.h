#ifndef CYBERSLATE_APPS_H
#define CYBERSLATE_APPS_H
#include "chatdoor.h"
#include "ical.h"
#include "models.h"
#include "ui.h"

/* Screens shared between the shell and app modules */
extern Screen ssh_screen, book_sheet_screen, book_info_screen, reader_screen, reader_toc_screen, app_info_screen;
extern char self_exe[];   /* path to this binary for spawning subcommands */

/* Reader & Library, as the shell uses them (src/apps/books/app_books.h is theirs) */
void reader_open_find(const char *path, const char *title, const char *quote, const char *chapter_title,
		      void (*failed)(const char *why));
void reader_open_dir(const char *dir);
int reader_open_at(const char *sha, int ch, int blk, int wi);
extern int reader_from_chat;   /* set before reader_open_dir by Agent's Read › */
extern const char *reader_tts_cmd;

/* Radio modes and sleep/awake hooks (wifi.c, radio.c, awake.c) */
#define RADIO_WIFI 1
#define RADIO_BT 2
extern const char *(*radio_hold_hook)(int which);   /* mode name holding radio off, or NULL */
const char *wifi_mode_held(void);
const char *bt_mode_held(void);
const char *wifi_off_say(const char *otherwise);
extern int sleep_ssh_on_wake_file;

/* Audiobooks, Podcasts & unified Audio (app_audio.c, app_audiobooks.c, app_podcasts.c) */
extern Screen audio_screen, audiobooks_screen, audiobook_screen, audiobook_contents_screen;
void audio_open_tab(int tab);
void papers_open_tab(int tab);
extern Screen ab_sleep_screen, ab_out_screen, ab_actions_screen, ab_add_screen, ab_fx_screen;
extern Screen ab_src_screen;
void audiobooks_added(void);   /* a book came into audiobooks_dir: the library looks again */

extern Screen podcasts_screen, podcast_show_screen, podcast_search_screen, podcast_notes_screen, podcast_actions_screen;

/* Bitchat (app_bitchat.c) */
extern Screen bitchat_dm_screen, bitchat_name_screen;
extern const char *bitchat_cmd;

#endif
