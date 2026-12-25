/*
 * ab_int.h — private shared state and declarations across ab_engine.c, ab_ai.c, ab_cards.c, and app_audiobooks.c.
 */
#ifndef CYBERSLATE_AB_INT_H
#define CYBERSLATE_AB_INT_H
#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include "cfg.h"
#include "abook.h"
#include "app_audio.h"
#include "os.h"
#include "helper.h"
#include "icons.h"
#include "pod.h"

typedef struct { int rate, vol, smart, boost, back, fwd; } AbSettings;

#define P_COVER 360.0
#define P_COVER_Y (HEADER_H + 22)
#define P_INFO_Y (P_COVER_Y + P_COVER + 16)
#define P_PROG_Y (P_INFO_Y + 168)
#define P_CTRL_Y (P_PROG_Y + 140)
#define P_ROW_Y (P_CTRL_Y + 128)
#define P_SIDE_X (MARGIN + 34)
#define RET_KEEP_MS 300000.0
#define CPOP_MS 5000.0
enum { HOT_MINI = AB_HOT_MINI, HOT_MINI_PLAY = AB_HOT_MINI_PLAY };

extern Screen audio_screen, audiobooks_screen, audiobook_screen, audiobook_contents_screen, ab_transcript_screen;
extern Screen ab_sleep_screen, ab_out_screen, ab_actions_screen, ab_add_screen, ab_fx_screen, ab_src_screen;
extern Screen ab_ai_screen;
extern Screen podcast_search_screen;   /* (app_podcasts.c) */
extern Screen pinknoise_screen;   /* (app_pinknoise.c) */
int pinknoise_playing(void);
extern const OsPlayer ab_player;       /* (app_audio.c) the row of Audio, Podcasts and Audiobooks */
extern const StandbyFace ab_standby_face;   /* (app_audiobooks.c) */

/* Engine state (ab_engine.c) */
extern const AbHost *ab_host;
extern AbSettings ab_as;
extern AbBook *ab_bk;
extern int ab_nbk, ab_indexing, ab_index_again;
extern AbBook ab_pb;
extern int ab_pb_open;
extern int ab_playing;
extern int ab_out_state, ab_out_want, ab_out_lost;
extern double ab_out_asked;
extern char ab_note[160];
extern double ab_note_until;
extern PlayerTimer ab_timer;
extern int ab_sleep_eoc;
extern double ab_saved_book;
extern int ab_ret_file, ab_ret_kept;
extern double ab_ret_ms, ab_ret_landed;
extern double ab_cpop_until;
extern char ab_act_id[17];
extern long ab_prog_shown;

/* Engine functions (ab_engine.c) */
void ab_copy_book(AbBook *d, const AbBook *s);
void ab_load_conf(void);
void ab_save_conf(void);
void player_skips(const char *conf, int *back, int *fwd);
void player_set_skip(const char *conf, int fwd, int secs);
float ab_vol_gain(void);
int ab_ch_at(double ms);
int ab_ch_now(void);
void ab_back_path(char *p, size_t n, const char *id);
void ab_back_clear(void);
void ab_back_load(void);
void ab_free_pb(void);
void ab_reload(void);
void ab_cue_last(void);
void ab_index_start(void);
int ab_want_try(void);
void ab_fmt_long(double ms, char *o, size_t n);
void ab_place_at(const AbBook *b, double ms, int *file, double *at);
void ab_pl_send(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
void ab_pl_kill(void);
void ab_pl_poll(void);
void ab_sleep_tick(void);
void ab_save_place(int now);
void ab_play_book(const AbBook *b);
void ab_pause(int on);
void ab_toggle(void);
void ab_go(int file, double ms);
void ab_skip(double d);
void ab_toggle_tap(void);
void ab_skip_tap(double d);
void ab_chapter(int d);
void ab_stop(void);
void ab_redraw(int full);
void ab_tick(void);
AbBook *ab_act_bk(void);

void audiobooks_release(void);
int audiobooks_bookmark_now(int dry);

/* Podcasts, for the row (app_podcasts.c) */
int podcasts_net_busy(void);
int podcasts_sync(void);
void podcasts_quit(void);
const char *podcasts_open_at(const char *id, double ms);

/* AI card and transcript viewer (ab_ai.c) */
void ab_ai_tap(void);
int ab_ai_dir(char *dir, size_t n, int prepare);

/* Cards, Contents/Bookmarks, and Add audiobooks (ab_cards.c) */
void ab_out_card(int lost);
int ab_marks_load(void);

/* Player UI, library grid, and standby's face (app_audiobooks.c) */
void ab_icon_moon(double cx, double cy, double s, int g);
void ab_cassette(const AbBook *b, double x, double y, double w, double h);
void ab_book_line(const AbBook *b, char *o, size_t n);
void ab_prog_repaint(void);
void ab_ret_tick(void);
void ab_marks_path(char *p, size_t n);
void ab_clip_drop(const char *dir, const char *clip);
int ab_is_playing_book(const AbBook *b);
void ab_say(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
int ab_lib_added_flag(int set);

/* Unified Audio app & Podcasts host bridges (app_podcasts.c, app_audio.c) */
const AbHost *podcasts_host(void);
Pods *podcasts_state(void);
void podcasts_lib_enter(int cue);
void podcasts_lib_leave(void);
void podcasts_lib_tick(void);
void podcasts_status_line(char *out, size_t n, int *is_note);
void podcasts_refresh_tap(void);
int podcasts_ep_count(void);
PodShow *podcasts_ep_at(int i, PodEp **ep_out);
int podcasts_shows_build(int **order_out);
void podcasts_art_draw(const PodShow *s, double x, double y, double size);
int podcasts_ep_new(const PodShow *s, const PodEp *e);
double podcasts_ep_heard(const PodEp *e);
int podcasts_ep_is_dl(const PodShow *s, const PodEp *e);
int podcasts_ep_wants_dl(const PodShow *s, const PodEp *e);
const char *podcasts_ep_failed(const char *eid);
void podcasts_ep_cue(PodShow *s, PodEp *e);
void podcasts_ep_dl_tap(PodShow *s, PodEp *e, int stay_here);
void podcasts_ep_row_tap(PodShow *s, PodEp *e, int stay_here);
void podcasts_actions_open(const PodShow *s, const PodEp *e);
int podcasts_bm_reload(void);
int podcasts_bm_info(int i, const char **label, const char **note, double *ms, long *when, int *way);
void podcasts_bm_tap(int i, int stay_here);
void podcasts_bm_ask_delete(int i, double tap_y);
void audio_open_show(const char *sid);
void audio_prog_repaint(void);

#endif
