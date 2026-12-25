/*
 * pyapp.h — public interface to the Python app runtime (pyapp_*.c).
 */
#ifndef CYBERSLATE_PYAPP_H
#define CYBERSLATE_PYAPP_H
#include <stddef.h>
#include "ui.h"

typedef struct {
	const char *id, *name, *what;
	const char *settings;   /* "ID:NAME" settings screen, or NULL */
	const char *after;      /* tile placement after this app id; "" = end */
	const char *icon;       /* built-in glyph name, or "" */
	const char *icon_ops;   /* JSON draw ops for custom glyph, or NULL */
	int net, tile;          /* turns Wi-Fi on when opened; shows a tile */
	Screen *screen;
	int vibe, first, last;  /* vibe-coded app (page 2+); leading tile ("first": 1); Vibe code builder ("last": 1) */
	const char *icon_svg;   /* path to icon.svg, or NULL */
	double making;          /* build progress 0..1; < 0 if not building */
	int unmade;             /* pending tile with no code yet */
	int util;               /* Settings folder tile ("util": 1), the Beta folder ("util": 2); core apps only */
	int flash_back;         /* flash screen on close ("flash_back": 1, e.g. A2 drag games) */
	int sync_open;          /* opening triggers stale-sync check ("core": 1 or "sleep_sync": 1) */
} PyRow;

/* Core-app system roles declared in app.json (non-vibe apps only) */
enum {
	PA_ROLE_VOICE_MEMO   = 1,   /* "voice_memo": 1 (voice recording, quick note & text inbox) */
	PA_ROLE_QUICK_NOTE   = 2,   /* "quick_note": 1 (standby/awake pen quick note) */
	PA_ROLE_IMAGE_INBOX  = 4,   /* "image_inbox": 1 (LocalSend image inbox, sleep-photo chooser) */
	PA_ROLE_HEADSET_CALL = 8,   /* "headset_call": 1 (takes headset press during active call) */
};

#define PYSET_MAX 64
typedef struct {
	char kind;              /* 'c' choice, 'm' model, 'v' voice, 's' switch, 'd' date, 'n' number, 't' text */
	char key[32], label[96], heading[64], note[200];
	char value[200];        /* 'd', 'n', 't' stored value */
	double lo, hi, step;    /* 'n' bounds and step */
	int n, cur;             /* choice count and selected index (or switch state); -1 none */
	char names[PYSET_MAX][96];
} PySetting;

/* Discovery, registry, and screen bridge */
int pyapp_count(void);
int pyapp_rows(PyRow *out, int max);
int pyapp_rescan(void);
Screen *pyapp_screen(const char *id);
int pyapp_scans(void);
const char *pyapp_name(const char *id);
int pyapp_has(const Screen *s);
int pyapp_depth(const Screen *s);
int pyapp_goto(const char *name);
void pyapp_open_at(Screen *s, const char *names);
void pyapp_push_at(Screen *s, const char *names);
void pyapp_tick(void);

/* Declared settings & switches */
int pyapp_switch(const char *id, int i, const char **name, const char **sub, int *on);
void pyapp_switch_flip(const char *id, int i);
int pyapp_setting(const char *id, int i, PySetting *o);
void pyapp_setting_pick(const char *id, int i, int k);
void pyapp_setting_set(const char *id, int i, const char *text);
void pyapp_settings_want(const char *id);

/* Sleep faces, sync, inbox, and media/network status */
int pyapp_sleep_caps(const char *id);   /* bit 0: sleep face, bit 1: sleep sync */
void pyapp_sleep_faces(const char **ids, int *n, int max);
Screen *pyapp_sleep_screen(const char *id);
int pyapp_sleep_sync(const char *id, double ms);
void pyapp_sleep_sync_now(const char *id);
int pyapp_sleep_has_data(const char *id);
const char *pyapp_sync_slot(const Screen *s);
void pyapp_sync_ids(const char **ids, int *n, int max, const char *core_or);
void pyapp_sync_now(const char *id);
void pyapp_online(void);
void pyapp_piggyback(void);
int pyapp_sync_state(const char *id, int *busy);
void pyapp_inbox(const char *id, const char *json);
int pyapp_inbox_path(const char *id, const char *name, char *p, size_t n);
int pyapp_net_busy(void);
int pyapp_speak_button(int b);
int pyapp_sound_busy(void);
int pyapp_noise_playing(void);
void pyapp_mic_vol_pip(int vol127);
const char *pyapp_mic_owner(void);    /* app id owning the active/early mic recording, or NULL */
void pyapp_record_stop_active(void);  /* cleanly stop whichever Python app currently owns the mic */
int pyapp_play_hears_buttons(void);   /* an app's player (app.play) runs: the headphones' buttons are its */
int pyapp_play_media_button(int b);   /* route centralized AVRCP button 0..4 when active; 1 if handled */
int pyapp_record_early(const char *app, long max_s, int clean, int wave, int copy, int stream, int offrecord);
int pyapp_record_early_on(void);
int pyapp_mic_recording(void);        /* cyberslate-mic is running and unpaused */
void pyapp_sound_quiet(void);
int pyapp_capture_active(void);       /* front Python screen is actively capturing voice (PTT held or Continuous) */
int pyapp_screen_is(const char *app_id, const char *screen_name);
int pyapp_voice_session(void);        /* the Python screen in front is a voice session: 1; its app is still starting: -1 */
int pyapp_headset_press(const char *app_id);   /* deliver {"ev":"headset_press"} when app_id is front */
const char *pyapp_role(int role);              /* id of the core app declaring PA_ROLE_…; NULL: none */
int pyapp_headset_call_press(void);            /* deliver headset press to whichever PA_ROLE_HEADSET_CALL app is front */
const char *pyapp_by_sleep_id(const char *mode);   /* id of the core app declaring "sleep_id": MODE; NULL: none */
void pyapp_standby_setup(void);
void pyapp_reader_setup(void);
void pyapp_audio_setup(void);                    /* register the Python apps' StandbyFace provider */
int pyapp_has_sleep_id(const char *id);        /* 1: app ID declares a fixed "sleep_id" (already listed as a built-in mode) */
const char *pyapp_route(const char *app, char *buf, size_t n);   /* resolve manifest "routes" alias into BUF; else APP */
const char *pyapp_settings_owner(const char *front);             /* parent/route owner id for front app; else FRONT */
int pyapp_on_settings_screen(void);            /* 1: foreground Python app is already on a settings screen */

/* Subcommand entry points */
int pyapp_exec_main(int argc, char **argv);
int pyapp_zygote_main(int argc, char **argv);
int pyapp_check_main(int argc, char **argv);
int pyapp_jail_main(int argc, char **argv);
int ws_relay_main(int argc, char **argv);
int https_once_main(int argc, char **argv);
int image_fit_main(int argc, char **argv);
int llm_stream_main(int argc, char **argv);
#endif
