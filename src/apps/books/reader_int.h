/*
 * reader_int.h — private shared state and declarations across app_reader.c,
 * reader_store.c, reader_tts.c, reader_player.c, and studio_voices.c.
 */
#ifndef CYBERSLATE_READER_INT_H
#define CYBERSLATE_READER_INT_H
#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include "cfg.h"
#include "apps.h"
#include "helper.h"
#include "icons.h"
#include "player_ui.h"
#include "speak.h"
#include "json.h"
#include "reader/bookcache.h"
#include "reader/reader.h"

typedef struct { int level, chapter, off; double cf; char title[220]; } TocE;
typedef struct { int on, ch, page, blk, pct, keep; } RdBack;
typedef struct { int on, ch, blk, wi; } RdOpenMark;
typedef struct { double pt; int serif, spacing, margin, justify, bold, rate, expr, dark, voice, chr, ndeep, cdeep, vol; } RdConf;
typedef struct { int on; char nar[64], chr[64]; } RdStv;
typedef struct { const char *id, *name; } StVoice;
typedef struct { char id[64], name[48]; int group, rank; } PVoice;
typedef struct { int down, up, slower, faster, voice; double rx; int play; } RowHots;
typedef struct {
	int on, want;
	char *done;
	int ch;
	Layout *lay;
	int word, nw, pieces;
	int fed, base;
	int count, left;
	char note[64];
	long kb;
	int synced;
	int own;
	int kill_due;
} RdOfl;

#define NPT 10
#define NBOLD 5
#define TOC_ROW 58.0
#define LIST_Y (HEADER_H + 16)
#define PAGER_Y (DH - 76)
#define TOC_PER ((int)((PAGER_Y - LIST_Y) / TOC_ROW))
#define TEXT_TOP 40.0
#define FOOT_Y (DH - 44)
#define FOOT_TALL 92.0
#define FOOT_REPAINT 80.0
#define BAR_H HEADER_H
#define SHEET_ROW (DH < 900 ? 70.0 : 80.0)
#define SHEET_H (7 * SHEET_ROW + 34.0)

extern const double RD_PT_STEPS[NPT];
extern const double RD_SPACINGS[3];
extern const double RD_MARGINS[3];
extern const char *const RD_VOICE_NAME[2];

/* Shared reader state (app_reader.c) */
extern char rd_rdir[1200], rd_rsha[65], rd_rtitle[256], rd_rmsg[160];
extern int rd_nchapters, rd_rchapter, rd_rpage, rd_rblock;
extern int rd_lp_view, rd_lp_ch, rd_lp_blk, rd_lp_wi;
extern RdBack rd_back;
extern RdOpenMark rd_open_mark;
extern Chapter *rd_rchap;
extern Layout *rd_rlay;
extern long *rd_csize, rd_ctotal;
extern TocE *rd_toc;
extern int rd_ntoc, rd_lay_gen;
extern RdConf rd_rs;
extern int rd_foot_tall, rd_menu, rd_toc_resume, rd_scrubbing;
extern int rd_listening, rd_play_drawn;
extern int rd_out_state, rd_out_want, rd_out_lost, rd_out_card_due;
extern double rd_out_asked;
extern int rd_st_known, rd_pick_who, rd_pk_auto;
extern int rd_player_dirty, rd_pl_from_books_next;

/* Screens */
extern Screen reader_screen, reader_toc_screen;
extern Screen rd_player_screen, rd_marks_screen, rd_voice_screen, rd_pick_screen, rd_light_screen, rd_audio_screen;
extern Screen reader_doze_screen;

/* Core reader page & UI helpers (app_reader.c) */
float rd_vol_gain(void);
int rd_foot_room(void);
int rd_play_stale(void);
void rd_free_reading(void);
void rd_set_page(int p);
void rd_open_chapter(int ch, int at_end, int block);
void rd_relayout(void);
void rd_set_foot(int tall);
void rd_turn(int d);
void rd_vol_set(int v);
void rd_bottom_row(double ry, const RowHots *h);
int rd_volume_tap(const Ev *e, double ry, const RowHots *h);
void rd_icon_wave(double cx, double cy, double s, int g);
void rd_jump_mark(void);
void rd_open_at(int ch, int blk);
int rd_block_word(int blk);
void rd_go_section(int i);
int rd_has_sections(void);
void rd_footer_refresh(void);
void rd_scrub_rest(void);
void rd_toc_draw(void);
void rd_toc_event(const Ev *e);

/* Storage, settings, TOC, and ingest cache (reader_store.c) */
void rd_layout_opts(LayoutOpts *o);
void rd_books_dir(void);
void rd_save_settings(void);
void rd_save_stv(void);
void rd_load_stv(void);
void rd_load_settings(void);
void rd_save_state(void);
int rd_load_state(void);
void rd_load_meta(void);
void rd_load_toc(void);
int rd_toc_cmp(int a, int ch, int blk);
int rd_sec_at(int ch, int blk);
const char *rd_sec_title_at(int ch, int blk);
double rd_book_frac(void);
double rd_frac_at(int ch, double g);
int rd_chapter_at(double f, double *g);
int rd_npages(void);
int rd_page_at(double g);
int rd_page_last_block(int page);
int rd_block_page(int blk);
int rd_sec_here(void);
int rd_sec_next(void);
int rd_sec_prev(void);
void rd_open_cached(const char *sha);

/* TTS Listen & offline Studio saver (reader_tts.c) */
extern Helper rd_tts_h;
extern int rd_tts_ready;
extern char rd_tts_err[160];
extern int rd_cur_a, rd_cur_b;
extern char rd_st_url[300], rd_st_key[200];
extern int rd_st_up;
extern RdOfl rd_ofl;

void rd_tts_send(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
int rd_lw(int i, LayoutWord *w);
int rd_said(const LayoutWord *w);
int rd_ends_sentence(const char *s, const char *next);
int rd_dialog_voice2(void);
int rd_studio_here(void);
int rd_studio_on(void);
void rd_tts_kill(void);
int rd_salli_here(void);
const char *rd_voice_name(void);
int rd_narrator(void);
int rd_chr_base(void);
int rd_tts_spawn(void);
int rd_page_first_word(int page);
void rd_lp_set(int word);
int rd_lp_word(void);
void rd_listen_restart(int word);
void rd_listen_from_page(void);
void rd_listen_start(void);
void rd_listen_stop(void);
void rd_listen_pause(int on);
void rd_listen_rate(int d);
void rd_voice_changed(void);
void rd_stv_changed(void);
void rd_ofl_load(void);
int rd_ofl_all(void);
double rd_ofl_frac(void);
void rd_ofl_listen(void);
void rd_ofl_start(void);
void rd_ofl_stop(int forget);
void rd_ofl_delete(void);
void rd_ofl_close(void);
void rd_ofl_tick(void);
void rd_draw_underline(void);
void rd_tts_poll(void);
void rd_out_card_check(void);
int rd_listen_tick_ms(void);

/* Listen player, doze screen, bookmarks, Light, Voice panel & No headphones (reader_player.c) */
extern PlayerSession rd_rz_sess;
void rd_pl_light_sync(void);
void rd_listen_bg_tick(void);
void rd_listen_button(int code);
void rd_voice_icon_button(int id, double x, double y, double s);
void rd_out_card(int lost);

/* Studio voice catalog & picker (studio_voices.c) */
extern RdStv rd_stv;
int rd_st_id_ok(const char *v);
int rd_st_kokoro(const char *v);
const char *rd_st_name(const char *id);
void rd_pv_load(void);
void rd_pk_ready(void);
void rd_pk_nosay(void);

#endif
