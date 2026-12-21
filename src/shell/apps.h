#ifndef CYBERSLATE_APPS_H
#define CYBERSLATE_APPS_H
#include "agent.h"
#include "chatdoor.h"
#include "ical.h"
#include "ui.h"

/* Screens shared between the shell and app modules */
extern Screen ssh_screen, books_screen, book_sheet_screen, book_info_screen, reader_screen, reader_toc_screen, app_info_screen;
extern char self_exe[];   /* path to this binary for spawning subcommands */

/* SSH paths and hooks (app_ssh.c, awake.c) */
extern const char *ssh_script, *ssh_keys_file, *ssh_dropbear;
extern const char *ssh_stay_file;   /* "Stay on" flag file (NULL disables switch) */
extern int ssh_switching;           /* sshd.sh start/stop in flight */
int ssh_stay_on(void);
int ssh_is_running(void);           /* 1 if sshd PID file holds a live pid > 0 */
const char *ssh_ctl_script(void);   /* ssh_script, or default /mnt/us/sshd/sshd.sh */
extern const char *ssh_wake_file;   /* "Back on after sleep" flag file */
extern const char *ssh_name;        /* mDNS hostname shown in SSH command */

/* Reader & Library (app_reader.c, app_books.c) */
const char *reader_books_dirs(void);           /* space-separated book folders to scan (/mnt/us/books /mnt/us/documents) */
void reader_books_write_dir(char *o, size_t n);   /* first book folder (/mnt/us/books): where CyberSlate saves new books */
void reader_find_cmd(char *cmd, size_t n);
int studio_voice_at(int i, const char **id, const char **name, int *mine);   /* the Studio's voice I (yours: MINE); 0: none */
void studio_voices_fetch(void);              /* its list asked for again (once a minute at most) */
int reader_cached(const char *path, char sha[65]);
void reader_remember(const char *path, const char *sha);
void reader_open(const char *path, const char *title, void (*failed)(const char *why));
void reader_open_find(const char *path, const char *title, const char *quote, const char *chapter_title,
		      void (*failed)(const char *why));
const char *reader_preparing(void);
void reader_prepare(const char *path, const char *title, void (*ready)(const char *dir, const char *title),
		    void (*failed)(const char *why));
void reader_open_dir(const char *dir);
int reader_open_at(const char *sha, int ch, int blk, int wi);
extern int reader_from_chat;   /* set before reader_open_dir by Agent's Read › */
int reader_progress(const char *sha, long *when);
extern const char *reader_tts_cmd;
extern void (*reader_powerkey)(int on);
void reader_power_key(void);
extern Screen reader_doze_screen;
extern void (*reader_bt_open)(void);
extern const char *(*reader_bt_last)(void);
extern void (*reader_bt_connect)(void);
extern int reader_listen_next;   /* 1: audiobook-style player; 2: page read-aloud */
extern char reader_cover[600], reader_author[256];
int reader_listen_state(void);   /* 0 idle, 1 speaking, 2 paused */
int reader_hears_buttons(void);
int reader_media_button(int b);   /* route centralized AVRCP button 0..4 when active; 1 if handled */
int reader_bookmark_now(int dry);
const char *reader_open_sha(void);
void reader_listen_toggle(void);
int reader_resume_last(const char *sha, const char *author, const char *cover, int play);
int reader_dozing(void);
void reader_sleep_prep(void);

/* Radio modes and sleep/awake hooks (wifi.c, radio.c, awake.c) */
#define RADIO_WIFI 1
#define RADIO_BT 2
extern const char *(*radio_hold_hook)(int which);   /* mode name holding radio off, or NULL */
const char *wifi_mode_held(void);
const char *bt_mode_held(void);
const char *wifi_off_say(const char *otherwise);
extern int sleep_ssh_on_wake_file;
int awake_listen_doze(void);
void awake_set_listen_doze(int on);
int player_dozing(void);
void awake_sleep(const char *who, const char *why);

/* Audiobooks, Podcasts & unified Audio (app_audio.c, app_audiobooks.c, app_podcasts.c) */
extern Screen audio_screen, audiobooks_screen, audiobook_screen, audiobook_contents_screen;
void audio_open_tab(int tab);
void papers_open_tab(int tab);
extern Screen ab_sleep_screen, ab_out_screen, ab_actions_screen, ab_add_screen, ab_fx_screen;
extern Screen ab_doze_screen, ab_src_screen;
extern const char *audiobooks_play_cmd;
extern void (*audiobooks_powerkey)(int on);
extern void (*audiobooks_wifi_on)(void);
extern void (*audiobooks_qr)(const char *text, double cx, double y, double box);
int audiobooks_bookmark_now(int dry);
const char *audiobooks_open_at(const char *id, int file, double ms);
const char *audiobooks_resume(const char *id, int play);

extern Screen podcasts_screen, podcast_show_screen, podcast_search_screen, podcast_notes_screen, podcast_actions_screen;
extern void (*podcasts_wifi_on)(void);
extern void (*podcasts_wifi_user)(void);
int podcasts_net_busy(void);
int podcasts_sync(void);
void podcasts_bg_tick(void);
int podcasts_bg_busy(void);
void podcasts_quit(void);
const char *podcasts_open_at(const char *id, double ms);
const char *podcasts_resume(const char *id, int play);

/* Exclusive audio playback claim (cyberslate.c): stops every other C and Python player before starting/resuming */
enum {
	AUDIO_ABOOK     = 1u << 0,   /* Audiobooks / Podcasts (app_audiobooks.c) */
	AUDIO_READER    = 1u << 1,   /* Books Listen (app_reader.c) */
	AUDIO_SPEAK     = 1u << 2,   /* Agent / shared read-aloud (speak.c) */
	AUDIO_PINKNOISE = 1u << 3,   /* Pink Noise (app_pinknoise.c) */
	AUDIO_PYAPP     = 1u << 4,   /* Python apps (pyapp_media.c) */
};
void audio_claim(const char *who, unsigned keep);

/* Bitchat (app_bitchat.c) */
extern Screen bitchat_screen, bitchat_dm_screen, bitchat_name_screen;
extern const char *bitchat_cmd;
extern int (*bitchat_allowed)(void);
extern void (*bitchat_switch)(void);

/* Amazon catalog filter (/var/local/cc.db): sideloaded docs (PDOC) or Calibre EBOK (UUID key) */
#define LIBRARY_WHERE                                                                                       \
	"p_type = 'Entry:Item' AND (p_cdeType = 'PDOC' OR (p_cdeType = 'EBOK' AND p_cdeKey LIKE "             \
	"'________-____-____-____-____________')) AND p_location LIKE '/mnt/us/%' AND p_isVisibleInHome = 1 " \
	"AND p_location NOT LIKE '%/My Clippings.txt' AND p_mimeType IN ('application/x-mobipocket-ebook', "     \
	"'application/x-mobi8-ebook', 'application/x-topaz-ebook', 'application/x-kfx-ebook', 'application/pdf', " \
	"'text/plain')"

#endif
