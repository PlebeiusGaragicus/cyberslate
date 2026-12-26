/*
 * pyapp_internal.h — private types and cross-module helpers shared among pyapp*.c.
 */
#ifndef CYBERSLATE_PYAPP_INTERNAL_H
#define CYBERSLATE_PYAPP_INTERNAL_H
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <poll.h>
#include <signal.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/resource.h>
#include <sys/time.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include "apps.h"
#include "bookctx.h"
#include "call.h"
#include "chatdoor.h"
#include "vglyph.h"
#include "cfg.h"
#include "editor.h"
#include "llm_core.h"
#include "player_ui.h"
#include "helper.h"
#include "httpd.h"
#include "icons.h"
#include "jail.h"
#include "json.h"
#include "keyboard.h"
#include "net.h"
#include "rich.h"
#include "cyberslate.h"
#include "plat.h"
#include "shell.h"
#include "speak.h"



#define PA_SYNC_MS 400        /* after an event: how long its frame is waited for before the loop goes on */
#define PA_FIRST_MS 8000      /* a start: how long the first frame is waited for (cold Python on the slate: ~0.5 s) */
#define PA_BACK_MS 3000       /* a Back unanswered this long: the app is stopped and closed */
#define PA_PROVEN_MS 20000    /* running this long after its first frame: the version is good */
#define PA_IDLE_MS 3000       /* closed, not working: stopped if it hasn't gone by itself */
#define PA_BG_MAX_MS (30 * 60 * 1000.0)   /* closed but working (an AI answer): at most this long */
#define PA_LINE_MAX (1024 * 1024)   /* an op line may be this long (a polygon of thousands of points: slate.LINE_MAX's exception) */
#define PA_MEM_MB 384         /* its address space (Python reserves more than it uses; 20 MB is typical) */

enum { PA_OFF, PA_RUNNING, PA_FAILED };
enum { PA_APP, PA_SLEEP, PA_SLEEP_SYNC, PA_BG_SYNC };   /* (what the hello asks for: slate's App._mode) */
#define PA_BG_SYNC_MS 120000  /* a background sync (no screen): at most this long */
#define PA_BG_SYNC_PLUGGED_MS 900000   /* … on the charger (Journal's briefs by the agent: a minute or so each) */
enum { HOT_RETRY = 1 };

#define PA_NSW 4           /* (an app's switches on its page in Apps, at most) */
typedef struct {
	char id[32];              /* its folder's name */
	Screen screen_obj;        /* its Screen instance (.ctx points back to this PyApp) */
	Screen *screen;           /* points to &screen_obj */
	int ns_fd;                /* cached user/mount namespace fd for warm zygote forks */
	char *ns_key;             /* path/inode fingerprint for ns_fd */
	int gone;                 /* its folder isn't there any more (a slot is never given to another app) */
	/* its manifest (app.json): */
	char name[48], what[96];  /* Apps' tile and its page ("name", "what") */
	char settings[72];        /* "ID:NAME": its Settings screen, a row on its page in Apps ("settings": NAME) */
	char after[32];           /* its tile goes after this app's ("after"; "": at the end of the apps) */
	char icon[32];            /* one of the system's glyphs by name ("icon": "book"), or … */
	char *icon_ops;           /* … its own, as shapes ("icon": [[…], …]; app_apps.c's rapp_icon draws them) */
	int net;                  /* opening it turns Wi-Fi on ("net": 1) */
	int notile;               /* no tile in Apps ("tile": 0): opened by name only */
	int util;                 /* tile folder: 1 = Settings (core apps only, e.g. Demo), 2 = Beta */
	int vibe;                 /* a vibe-coded app: its folder is CYBERSLATE_DIR/vibe/ID (one the slate's agent may change), not pyapps/ID (core) */
	int first, last;          /* "first": 1 leads Home page 1 (core only); "last": 1 leads the vibe-coded apps' page */
	char icon_svg[700];       /* its own glyph as a picture ("icon": "icon.svg", a file in its folder): its path; "" none */
	double making;            /* being written by the Vibe code app (its folder's .building: how far, 0–1); < 0: not */
	int unmade;               /* … and it has no main.py yet: a tile that only waits (a tap opens the Vibe code app on it) */
	int online;               /* its sync runs when Wi-Fi comes up ("online": 1; Journal's: memos' words) */
	int core;                 /* its sync is part of the core sync, the one the owner never asks for ("core": 1) */
	int sleep_face;           /* manifest declares a sleep face ("sleep": 1) so Screensaver sees it before first launch */
	int sleep_sync;           /* manifest declares sleep_sync ("sleep_sync": 1) so wake sync works before first launch */
	int color_ref;            /* disable frontlight warmth while in foreground for accurate color */
	int flash_back;           /* flash screen on close ("flash_back": 1) */
	int roles;                /* PA_ROLE_… bitmask (core apps only) */
	char sleep_id[32];        /* fixed sleep mode id ("sleep_id": "today"; core apps only) */
	char parent[32];          /* parent tile id for header ✦ settings ("parent": "chat"; core apps only) */
	char routes[8][40];       /* deep-link aliases ("routes": ["todo", "todo:settings=todosettings", …]; core apps only) */
	int nroutes;
	char set_sc[4][32];       /* settings screen names where header ✦ hides ("settings_screens": […]; core apps only) */
	int nset_sc;
	/* Declared switches drawn directly on the app's long-press page in Apps (matching C apps, with no nested
	 * submenu). app.json "switches": [{"key", "name", "sub", "on": default}]; stored in ID/settings.conf as KEY=0|1
	 * (written by cyberslate, read by slate's app.setting(KEY)). */
	struct { char key[24], name[48], sub[120]; int def; } sw[PA_NSW];
	int nsw;
	/* system keys it may have cyberslate use: a grant, the system's to give (SECRETS/grants/ID: "keys=FILE:NAME …" and
	 * "host=…", root's; pa_grant reads it), never the app's own to take. The first key set goes as Bearer on
	 * app.https(auth="keys"), only to the grant's hosts ("host=a.example b.example"); a "*_URL" in those files is the app's to read
	 * (secret_env), never the keys */
	char keys[300], key_host[128];
	Helper h;
	int state, visible, busy, exiting, crashed;
	char **frame, **build, **sb_frame;
	int nframe, nbuild, capbuild, building, nsb_frame, sb_on, sb_back_s, sb_fwd_s;
	long sb_look;
	int depth;                /* the app's own screens (its header: ✕ at 1, ‹ deeper) */
	unsigned frames;          /* frames since its start */
	int in_poll;              /* its lines being read (pa_poll): a read of them from inside one waits for the outer */
	double started, first_at, hidden_at, back_at;
	double worked_at;         /* closed: when cyberslate last had something running for it (a job, a recording) */
	int proven, fallback;     /* its version copied as the good one; running the good copy */
	unsigned long long ver;   /* the folder's fingerprint (0: none) */
	char dir[600];            /* the folder running */
	char err[400], where[400];
	int ed_on;                /* an editor is open (the frame's) */
	int ed_single;            /* …a one-line one: a newline typed comes to the app as an `enter` event (with the text) */
	int ed_texted;            /* …it held words when last drawn: empty/text d.when ops shown (a change: drawn again); -1 none */
	int moves;                /* the frame's screen wants the finger's down, moves and up (a drag) */
	int fingers;              /* …each finger's down, moves and up, apart (slate's Screen.fingers: two at once) */
	int stylus;               /* …active stylus input (slate's Screen.stylus; pen never drives finger UI) */
	int stylus_ui;            /* …allow real stylus tip contact outside paper to tap UI buttons (Scratch exception) */
	int paper_on;             /* native C fast-ink paper rect configured by {"c":"paper", ...} */
	double paper_x, paper_y, paper_w, paper_h;
	double pen_ui_rects[16][4];
	int pen_nui_rects;        /* floating UI chrome exclusion boxes over paper (tappable by finger & stylus!) */
	char pen_tool[20], pen_btn1[20], pen_btn2[20], pen_curve[16];
	double pen_size, pen_min_p, pen_gamma;
	int pen_r, pen_g, pen_b;
	int pen_active, pen_eff_btns, pen_eff_r, pen_eff_g, pen_eff_b;
	char pen_eff_tool[20];
	double pen_eff_size;
	double *pen_pts;          /* triples: x, y, width (design units) */
	int pen_npts, pen_cap, pen_sent_erase;
	double pen_last_x, pen_last_y, pen_last_w, pen_p_smooth;
	double pen_mid_x, pen_mid_y, pen_mid_w;   /* previous midpoint for quadratic Bezier smoothing */
	int pen_has_mid;
	double pen_minx, pen_miny, pen_maxx, pen_maxy;
	Rect pen_dirty, pen_wet_union;
	double pen_last_flush, pen_last_erase_ms;
	int capturing;            /* active voice capture (PTT held or Continuous): the LED blinks, a touch isn't waited on */
	char screen_name[48];     /* the app's current top screen's name (from {"f":"end","screen":…}) */
	char seen_screen[48];     /* explicit screen name reported to seen() when set (from {"f":"end","seen_screen":…}) */
	int screen_voice;         /* … and it is a voice session ("voice": 1; pyapp_voice_session) */
	int ext_play_state;       /* 0 idle, 1 playing, 2 paused for apps driving cyberslate-tts / external players */
	char ed_id[64];
	char goto_first[200];     /* (shots: the screens further in, sent with the hello) */
	int over;                 /* pushed over another app (a quick note): its close pops just it, back to what was there */
	unsigned char *backdrop;  /* blurred snapshot of the underlying screen (or its own via {"c":"backdrop"}), drawn by
				   * the "backdrop" op behind modal sheets */
	char pick[11];            /* a date being picked ({"c":"datepick"}): sent back at the resume */
	int picking;
	int tpick, tpicking;      /* a time being picked ({"c":"timepick"}): minutes, -1 until Done; sent back at the resume */
	char tpick_id[24];
	int sync_slot;            /* the frame's screen wants the sync arrows in its header (slate's Screen.sync_arrows) */
	/* its scroll view (["scroll", …] and ["R", y, h, op] rows): cyberslate scrolls it under the finger, in pops */
	int sc_on, sc_id;
	double sc_y, sc_h, sc_content, sc_max, sc_off, *sc_stops;
	int sc_nstops, sc_rule;
	int warm;                 /* forked by the warm Python (not our child: its end is its pipe's EOF, its stop a signal) */
	int mode;                 /* PA_APP; PA_SLEEP: its sleep face, one frame (kept after it ends); PA_SLEEP_SYNC: no screen */
	int sync_ok;              /* (PA_SLEEP_SYNC, PA_BG_SYNC: its exit said ok) */
	int sync_busy, sync_res;  /* its own sync (slate's App(sync=)), as it says ({"c":"sync_state"}): running; 1 worked, 0
				   * failed, -1 something waits, 2 not set up or not known yet (sync_res + 2 kept: 0 = unknown) */
	double sync_started;      /* (PA_BG_SYNC: when it was started) */
	unsigned jobs_gen;        /* (a job's answer for an earlier run is dropped) */
} PyApp;



typedef struct { PyApp *a; long id; unsigned gen; pid_t pid; char auth[64]; } PaJob;
typedef struct { char rel[360]; long long size; int root_i; } DevBook;
#define PA_JOBS 8
#define JP_MAX 16
#define PA_ROOT(vibe) ((vibe) ? "vibe" : "pyapps")   /* the two folders of apps: vibe-coded (changeable) and core */

/* Core helpers & lifecycle (pyapp.c) */
extern int pa_checking, pa_check_closed;
void pa_cur_dir(const PyApp *a, char *p, size_t n);
void pa_bad_file(const PyApp *a, char *p, size_t n);
unsigned long long pa_bad_ver(const PyApp *a);
void pa_fp_walk(const char *dir, const char *rel, unsigned long long *h, int depth);
unsigned long long pa_fingerprint(const char *dir);
void pa_poll(PyApp *a);
int pa_reserved(const char *id);
int pa_uid_taken(const char *id);
int pa_builder(const char *id);
int pa_sandboxed(void);
void pa_data(const char *id, char *p, size_t n);
void pa_own(const char *id, const char *p);
int pa_data_ok(const char *id);
const char *pa_py_find(void);
int pa_jail_paths(const char *id, const char *dir, JailPath *jp);
void pa_log(const PyApp *a, const char *fmt, ...) __attribute__((format(printf, 2, 3)));
void pa_lines_free(char **v, int n);
void pa_frame_clear(PyApp *a);
int pa_alive(PyApp *a);
void pa_send_json(PyApp *a, const char *s);
char *pa_slurp_beneath(const char *root, const char *path, long max);
void pa_crash_record(PyApp *a, const char *err, const char *where, const char *tb, const char *ev);
void pa_wait(PyApp *a, unsigned frames0, double ms);
void pa_wait_end(PyApp *a, double ms);
void pa_send_show(PyApp *a, const char *goto_names);
int pa_start(PyApp *a, const char *goto_names);
void pa_stop(PyApp *a, const char *why);

/* App catalog, manifests, sleep faces, sync, settings, inbox & LocalSend (pyapp_catalog.c) */
const char *pa_root(void);
int pa_npa(void);
PyApp *pa_at(int i);
PyApp *pa_by_id(const char *id);
PyApp *pa_by_screen(const Screen *s);
int pa_id_ok(const char *s);
int pa_mf_flag(const char *b, const jtok *t, const char *key, int def);
int pa_grant(PyApp *a);
int pa_in_data(const PyApp *a, const char *p);
void pa_caps_save(PyApp *a, int face, int sync, int bg);
void pa_settings_keep(PyApp *a, const char *l, const jtok *t);
void pa_localsend(PyApp *a, const char *l, const jtok *t);

/* Rendering, Markdown/image cache, layers, native scroller & Screen callbacks (pyapp_render.c) */
extern PyApp *pa_sc_app;
extern int pa_kb_quiet;
Rich *pa_rich(const char *md, double w, double pt, int style);
int pa_open_app_file(const PyApp *a, const char *path, struct stat *st);
Gray *pa_pic_get(const PyApp *a, const char *path, int w, int h);
Gray *pa_pic_get_turned(const PyApp *a, const char *path, int w, int h, int turn);
void pa_preload_add(const char *app_id, const char *path, int w, int h);
void pa_preload_tick(void);
int pa_is_layer(const char *l);
int pa_is_row(const char *l);
void pa_draw_op(PyApp *a, const char *l);
void pa_frame_editor(PyApp *a);
void pa_layer_update(PyApp *a, long cs, int nowait);
void pa_paper_cmd(PyApp *a, const char *l, const jtok *t);
void pa_pen_reset(PyApp *a);
void pa_pen_flush(PyApp *a, int force);
void pa_sc_take(PyApp *a, const char *l);
void pa_draw(PyApp *a);
void pa_event(PyApp *a, const Ev *e);
void pa_screen_init(PyApp *a);

/* JSON RPC command & query dispatch (pyapp_rpc.c) */
void pa_on_line(PyApp *a, char *l);

/* Warm Python zygote & process stopping (pyapp_zygote.c) */
extern double pa_zjail_ms;
void pa_zygote_tick(void);
int pa_zygote_fork(PyApp *a);
void pa_halt(PyApp *a);
void pa_late_kills(void);

/* Cashu vault, cashu_rx AP, and seeds_watch bridges (pyapp_vault_bridge.c) */
void pa_vault_cmd(PyApp *a, const char *l, const jtok *t);
void pa_secure_cmd(PyApp *a, const char *l, const jtok *t);
void pa_cashu_rx_start(PyApp *a, const char *l, const jtok *t);
void pa_cashu_rx_stop(PyApp *a);
void pa_seeds_watch_start(PyApp *a, const char *l, const jtok *t);
void pa_seeds_watch_stop(PyApp *a);
void pa_vault_bridge_tick(void);

/* Device books, audiobook export, and Books opening (pyapp_books.c) */
int pa_add_audiobook(PyApp *a, const char *file, const char *name, char *dst, size_t dn);
int pa_book_scan_roots(char roots[][700], int max);
void pa_book_write_dir(char *out, size_t n);
int pa_dev_book_cmp(const void *a, const void *b);
void pa_scan_books_dir(const char *root, int root_i, const char *sub, DevBook *out, int *n, int cap, int depth);
int pa_import_device_book(PyApp *a, const char *rel, char *out_rel, size_t on);
void pa_open_book(PyApp *a, const char *l, const jtok *t);
void pa_start_book_prepare(PyApp *a, const char *l, const jtok *t);
void pa_start_paper_ingest(PyApp *a, const char *l, const jtok *t);
void pa_paper_open(PyApp *a, const char *l, const jtok *t);
void pa_about_catalog(PyApp *a, char **o, size_t *ol, size_t *oc);
void pa_about_choose(PyApp *a, const char *l, const jtok *t);

/* Media, audio, tone instrument, and call bridges (pyapp_media.c) */
extern Helper pa_snd_mic;
extern PyApp *pa_tone_app, *pa_vg_app, *pa_spk_owner;
extern VGlyph pa_vg;
extern int pa_vg_on, pa_spk_btn;
void pa_early_clear(const char *why, int stop);
void pa_media_tick(void);
int pa_mic_is(const PyApp *a);
int pa_ply_holds(const PyApp *a);
void pa_media_leave(PyApp *a);
void pa_snd_record_stop(PyApp *a, int sent);
void pa_snd_record_abort(PyApp *a);
void pa_snd_record_pause(PyApp *a);
void pa_snd_record_resume(PyApp *a);
void pa_snd_record_onrecord(PyApp *a);
void pa_snd_record_play(PyApp *a, const char *l, const jtok *t);
void pa_snd_record_play_stop(PyApp *a);
void pa_snd_play_stop(PyApp *a);
void pa_snd_speak_stop(PyApp *a);
void pa_voice_pick(PyApp *a);
void pa_ply_stop(void);
void pa_tone_stop(void);
void pa_snd_record(PyApp *a, const char *l, const jtok *t);
void pa_snd_play(PyApp *a, const char *l, const jtok *t);
void pa_snd_play_ctl(PyApp *a, const char *l, const jtok *t);
void pa_snd_tone_cmd(PyApp *a, const char *l, const jtok *t);
void pa_snd_noise_cmd(PyApp *a, const char *l, const jtok *t);
void pa_helper_cmd(PyApp *a, const char *l, const jtok *t);
void pa_wnkit_cmd(PyApp *a, const char *l, const jtok *t);
void pa_chat_about(PyApp *a, const char *l, const jtok *t);
void pa_about_json(PyApp *a, const char *l, const jtok *t, int arr, int voice, int whole, char **o, size_t *ol, size_t *oc);
void pa_about_tool(PyApp *a, const char *l, const jtok *t);
void pa_about_open(PyApp *a, const char *l, const jtok *t);
int pa_books_ok(const PyApp *a);   /* the root grant books=1 (Blank Slate) */
void pa_chat_seed(PyApp *a, const char *l, const jtok *t);
void pa_chat_resume(PyApp *a, const char *l, const jtok *t);
void pa_hand(PyApp *a, const char *l, const jtok *t);
void pa_py_call(PyApp *a, const char *l, const jtok *t);
void pa_py_call_ctl(PyApp *a, const char *l, const jtok *t, const char *c);
void pa_snd_transcribe(PyApp *a, const char *l, const jtok *t);
void pa_vp_chosen(void);
void pa_snd_speak(PyApp *a, const char *l, const jtok *t);
void pa_snd_gone(PyApp *a);

/* Network, LLM jobs/streams, WebSockets, secrets & grants (pyapp_net.c) */
extern PaJob *pa_jobs[PA_JOBS];
void pa_llm_done(int status, const char *out, void *ctx);
void pa_start_check(PyApp *a, const char *l, const jtok *t);
void pa_start_shrink(PyApp *a, const char *l, const jtok *t);
void pa_start_image_fit(PyApp *a, const char *l, const jtok *t);
void pa_cancel_llm(PyApp *a, long id);
void pa_start_https(PyApp *a, const char *l, const jtok *t);
void pa_ws_open(PyApp *a, const char *l, const jtok *t);
void pa_ws_cmd(PyApp *a, const char *l, const jtok *t, int close);
void pa_ws_close_all(PyApp *a);
void pa_turn_start(PyApp *a, const char *l, const jtok *t);
void pa_turn_stop(PyApp *a, long id);
void pa_turn_close_all(PyApp *a);
int pa_turns_of(const PyApp *a);
int pa_turns_running(void);
void pa_models_say(PyApp *a, const char *l, const jtok *t);
int pa_secret_name_ok(const char *s);
void pa_secret_file(const char *id, const char *name, const char *ext, char *p, size_t n);
int pa_env_value(const char *file, const char *name, char *o, size_t n);
int pa_keys_lists(const char *keys, const char *file);
void pa_secret_set(PyApp *a, const char *l, const jtok *t);
void pa_secret_info(PyApp *a, const char *name, char **o, size_t *ol, size_t *oc);
void pa_secret_url_set(PyApp *a, const char *l, const jtok *t);

/* Reader engine bridge, shared player overlays & direct TTS helper (pyapp_reader.c) */
void pa_reader_draw_page(int page, int ul_a, int ul_b, int bold);
int pa_reader_cached(const char *path, char sha[65]);
void pa_reader_remember(const char *path, const char *sha);
int pa_reader_progress(const char *sha, long *when);
void pa_q_books_scan(PyApp *a, char **o, size_t *ol, size_t *oc);
void pa_q_book_open(PyApp *a, const char *dir, char **o, size_t *ol, size_t *oc);
void pa_q_book_fonts(PyApp *a, char **o, size_t *ol, size_t *oc);
void pa_q_book_layout(PyApp *a, const char *l, const jtok *t, int ai, char **o, size_t *ol, size_t *oc);
void pa_q_book_words(PyApp *a, int from, int count, char **o, size_t *ol, size_t *oc);
void pa_q_book_find(PyApp *a, const char *dir, const char *quote, const char *ch_title, char **o, size_t *ol, size_t *oc);
void pa_q_book_voices(PyApp *a, const char *nar_id, const char *chr_id, char **o, size_t *ol, size_t *oc);
void pa_start_book_ingest(PyApp *a, const char *l, const jtok *t);
void pa_book_delete(PyApp *a, const char *l, const jtok *t);
void pa_book_chat(PyApp *a, const char *l, const jtok *t);
void pa_q_book_store_get(PyApp *a, const char *name, char **o, size_t *ol, size_t *oc);
void pa_book_store_set(PyApp *a, const char *l, const jtok *t);
void pa_open_light_card(PyApp *a, double y);
void pa_voice_pick_ex(PyApp *a, const char *l, const jtok *t);
void pa_open_player_mark(PyApp *a, const char *l, const jtok *t);
void pa_open_out_card(PyApp *a, const char *l, const jtok *t);
void pa_close_out_card(void);
void pa_tts_start(PyApp *a, const char *l, const jtok *t);
void pa_tts_send(PyApp *a, const char *l, const jtok *t);
void pa_tts_stop_any(void);
int pa_tts_active_for(const PyApp *a);
void pa_ext_play_set(PyApp *a, int st);

/* Audio player, Audiobooks & Podcasts SDK bridge (pyapp_audio.c) */
void pa_ab_play_start(PyApp *a, const char *l, const jtok *t);
const StandbyFace *pyapp_standby_face(void);
void pa_ab_play_send(PyApp *a, const char *l, const jtok *t);
void pa_ab_play_stop_any(int send_pause);
void pa_ab_play_leave(const PyApp *a);
void pa_ab_set_cur(const char *app, const char *id);
int pa_ab_play_active_for(const PyApp *a);
void pa_ab_play_clip(PyApp *a, const char *l, const jtok *t);
void pa_q_abooks_load(PyApp *a, char **o, size_t *ol, size_t *oc);
void pa_q_music_scan(PyApp *a, char **o, size_t *ol, size_t *oc);
void pa_abook_save_place_cmd(PyApp *a, const char *l, const jtok *t);
void pa_abook_index_cmd(PyApp *a, const char *l, const jtok *t);
void pa_q_pods_load(PyApp *a, char **o, size_t *ol, size_t *oc);
void pa_q_pod_notes(PyApp *a, const char *sid, const char *eid, char **o, size_t *ol, size_t *oc);
void pa_pod_mutate(PyApp *a, const char *l, const jtok *t);
void pa_pod_sub_cmd(PyApp *a, const char *l, const jtok *t);
void pa_q_audio_store_list(PyApp *a, const char *dir, const char *suffix, char **o, size_t *ol, size_t *oc);
void pa_q_audio_store_get(PyApp *a, const char *dir, const char *name, char **o, size_t *ol, size_t *oc);
void pa_audio_store_set(PyApp *a, const char *l, const jtok *t);
void pa_audio_clip_drop(PyApp *a, const char *l, const jtok *t);
void pa_ownnet_cmd(PyApp *a, const char *l, const jtok *t);
void pa_q_ownnet_get(PyApp *a, char **o, size_t *ol, size_t *oc);
void pa_ab_serve_cmd(PyApp *a, const char *l, const jtok *t);
void pa_ab_serve_stop_any(void);
void pa_q_transcript_info(PyApp *a, const char *key, char **o, size_t *ol, size_t *oc);
void pa_transcript_cmd(PyApp *a, const char *l, const jtok *t);
#endif
