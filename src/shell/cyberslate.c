/*
 * cyberslate.c — CyberSlate prog_* hooks for shell.c: CLI subcommands, deep links, app lifecycle,
 * audio/headset coordination, sleep screens, and system settings wiring.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <fcntl.h>
#include <signal.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>
#ifdef __linux__
#include <sys/prctl.h>
#endif

#include "abook.h"
#include "agenttools.h"
#include "cfg.h"
#include "dict.h"
#include "keyboard.h"
#include "player_ui.h"
#include "sshshare.h"
#include "pod.h"
#include "reader/reader.h"
#include "json.h"
#include "call.h"
#include "cyberslate.h"
#include "shell.h"
#include "editor.h"
#include "speak.h"
#include "vault.h"

const char *const prog_dir = "/mnt/us/cyberslate", *const prog_exe = "cyberslate";
static int last_state(char *t, size_t tn, char *s, size_t sn);   /* (the last played: below) */
static void last_toggle(void), last_open(void), headphones(int b);
/* (cyberslate.h) before a Voice mode call or voice memo recording/playback: every player of ours stops and ends its
 * helper process. A paused player keeps its audio stream open, an open stream keeps A2DP active, and a headset sends
 * nothing on SCO while A2DP is active */
static int last_playing(void);
static int quiet_was;   /* audio_quiet found the last played playing: audio_back plays it on */
void audio_quiet(const char *who) {
	quiet_was |= last_playing();   /* (kept from a quiet before this one: a call begun as a recording closes) */
	logm("%s: every player lets go of the audio", who);
	audiobooks_release();   /* (Audiobooks and Podcasts) */
	reader_release();       /* (Read Along's Listen) */
	speak_close();          /* (the Agent's read-aloud) */
	pinknoise_release();
	pyapp_sound_quiet();    /* (a Python app's: Journal playing a voice memo, Music) */
}
/* (apps.h) a media player starts or resumes playback: every other player (C and Python) lets go so two
 * players never mix over each other or fight for AVRCP headphone buttons, and quiet_was is cleared (an explicit
 * player switch must not make a later call/recording's audio_back resume an older player). */
void audio_claim(const char *who, unsigned keep) {
	quiet_was = 0;
	logm("%s: claiming the audio", who);
	if (!(keep & AUDIO_ABOOK)) audiobooks_release();
	if (!(keep & AUDIO_READER)) reader_release();
	if (!(keep & AUDIO_SPEAK)) speak_close();
	if (!(keep & AUDIO_PINKNOISE)) pinknoise_release();
	if (!(keep & AUDIO_PYAPP)) pyapp_sound_quiet();
}

/* the watcher's (watch.c watch_started): the headphones' Play while no app of ours is up, `launch.sh resume`
 * (the last played again); a child of the watcher, gone with it. Here, not in watch.c: Bitchit's watcher has none */
/* (headset.c, through the shell's own watcher) */
static void headset_told(const char *what, int value) { (void)what; headset_event(value); }
/* the headset's voice-assistant press (Hands-Free's AT+BVRA): starts a voice memo in Journal over whatever is in
 * front, or stops and saves it if already recording. During an active Voice mode call it ends the call instead */
static void voice_press(void) {
	if (dictate_state() == 1) { dictate_cancel("the headset's voice button"); return; }
	if (call_busy()) call_end();
	else journal_voice_press();
}
static void headphones_watch(const char *launch) {
	cover_apply("the watcher's start");   /* (cover.c: the magnet sensor as Settings › Cover says; the kernel's 1 at power-on) */
	radio_guard_start();   /* (radio.c: the modes' guard and Bluetooth's idle off, a child of the watcher too) */
	/* start the legacy Bluetooth stack (btstack.sh) unless cyberslate-btd is running, CyberSlate-only owns BT via
	 * cyberslate-btd (e.g. a temporary Settings › Kindle visit), or disabled in Settings */
	if (!btd_active()) {
		const char *kd = env_or("CYBERSLATE_DIR", "/mnt/us/cyberslate");
		char bp[700], btd_bin[700], btd_leg[700];
		snprintf(btd_bin, sizeof(btd_bin), "%s/bin/cyberslate-btd", kd);
		cfg_path(btd_leg, sizeof(btd_leg), "btd-legacy");
		if (startup_only_on() && access(btd_leg, F_OK) != 0 && access(btd_bin, X_OK) == 0) {
			logm("watch: skipping legacy btstack.sh (CyberSlate-only uses cyberslate-btd)");
		} else {
			cfg_path(bp, sizeof(bp), "btstack.conf");
			if (cfg_int(bp, "on", 1) && fork() == 0) {
				setsid();
				char s[700];
				snprintf(s, sizeof(s), "%s/btstack.sh", kd);
				execl("/bin/sh", "sh", s, "start", (char *)NULL);
				_exit(127);
			}
		}
	}
	if (fork() != 0) return;
#ifdef __linux__
	prctl(PR_SET_PDEATHSIG, SIGTERM);
#endif
	signal(SIGCHLD, SIG_DFL);
	if (btd_active()) {
		char buf[1024];
		for (;;) {
			int fd = btd_subscribe_fd();
			if (fd < 0) { sleep(2); continue; }
			size_t len = 0;
			for (;;) {
				ssize_t n = read(fd, buf + len, sizeof(buf) - 1 - len);
				if (n <= 0) break;
				len += (size_t)n;
				buf[len] = 0;
				char *nl;
				while ((nl = strchr(buf, '\n')) != NULL) {
					*nl = 0;
					int sid = 0;
					char op[24] = "";
					if (sscanf(buf, "event media %d %23s", &sid, op) == 2 && !strcmp(op, "play")) {
						pid_t p = fork();
						if (p == 0) {
							execl("/bin/sh", "sh", "-c",
							      "L=$1; st=$([ -S /var/run/cyberslate/powerd.sock ] && /mnt/us/cyberslate/bin/cyberslate-powerd --cmd state 2>/dev/null || echo active);"
							      " if [ \"$st\" = active ] && [ \"$(sh \"$L\" where)\" != ours ]; then"
							      "  echo \"$(date '+%Y-%m-%d %H:%M:%S') watch: the headphones' Play, none of ours up: the last played (launch.sh resume)\" >> \"$CYBERSLATE_LOG\";"
							      "  env -u CYBERSLATE_LOG setsid sh \"$L\" resume < /dev/null > /dev/null 2>&1 &"
							      " fi", "sh", launch, (char *)NULL);
							_exit(127);
						}
						if (p > 0) waitpid(p, NULL, 0);
					}
					size_t rem = len - (size_t)(nl - buf + 1);
					memmove(buf, nl + 1, rem);
					len = rem;
					buf[len] = 0;
				}
				if (len >= sizeof(buf) - 1) len = 0;
			}
			close(fd);
			sleep(2);
		}
	}
	execl("/bin/sh", "sh", "-c",
	      "L=$1; while :; do o=$(receive-broadcast com.lab126.btfd.media:BTavrcpCommand 600000 2>/dev/null); [ $? = 127 ] && exit 0;"
	      " b=$(echo \"$o\" | sed -n 2p);"
	      " st=$([ -S /var/run/cyberslate/powerd.sock ] && /mnt/us/cyberslate/bin/cyberslate-powerd --cmd state 2>/dev/null || lipc-get-prop -s com.lab126.powerd state 2>/dev/null);"
	      " if [ \"$b\" = 0 ] && [ \"$st\" = active ] && [ \"$(sh \"$L\" where)\" != ours ]; then"
	      "  echo \"$(date '+%Y-%m-%d %H:%M:%S') watch: the headphones' Play, none of ours up: the last played (launch.sh resume)\" >> \"$CYBERSLATE_LOG\";"
	      "  env -u CYBERSLATE_LOG setsid sh \"$L\" resume < /dev/null > /dev/null 2>&1 &"
	      " fi; [ -z \"$o\" ] && sleep 1; done",
	      "sh", launch, (char *)NULL);
	_exit(127);
}
/* (prog_sleeping, at `power 1` while we stay: Start up › Apps) Screensaver's None: grab the screen as it is before the
 * lock (lock_arm, next) is drawn into the fb; sleepscreen.c prefers this grab over its own. If the lock is still up
 * from a wake, the fb shows the lock rather than the underlying screen, so keep the last sleep's frame (.keep) */
static void sleeping_grab(void) {
	vault_on_sleep();   /* (lock Cashu vault and close any .secure screens before sleep or screensaver grab) */
	power_sleeping();   /* (powermenu.c: the button's presses are powerd's till the wake) */
	awake_sleeping();   /* (awake.c: the wake's reason is looked for from here) */
	if (strcmp(screensaver_mode(), "none")) return;
	if (lock_showing()) {
		close(open(SLEEP_UNDER ".keep", O_WRONLY | O_CREAT | O_TRUNC, 0600));
		logm("sleep: none: the lock is up: the last sleep's frame stays");
		return;
	}
	double t = now_ms();
	int r = sleep_grab(SLEEP_UNDER ".app");
	logm("sleep: none: the screen grabbed%s (%.0f ms)", r ? " … failed" : "", now_ms() - t);
}
/* the control center's second row: To-do, Today (over whatever is in front; a swipe up closes it), and Dream catcher.
 * Calendar is a Python app (pyapps/calendar): To-do is its first tab and Today is both its sleep face and a page of
 * its own; system shortcuts route to its screens via app_alias below */
#define CAL_APP "calendar"
static void cc_todo(void) { cyberslate_open("todo"); }
static void cc_today(void) {   /* (over whatever is in front: its swipe up comes back here) */
	logm("status: Today");
	if (top() == &status_screen) pop();
	pyapp_push_at(pyapp_screen(CAL_APP), "today");
}
static void icon_today(double cx, double cy, double s, int g) {   /* the Today page: a frame, the day's bar, a Sleep block, two columns */
	double w = s * 0.62, h = s * 0.8, x = cx - w / 2, y = cy - h / 2;
	round_frame(x, y, w, h, s * 0.04, s * 0.05, g);
	fill_rect(x + s * 0.07, y + s * 0.08, w - s * 0.14, s * 0.09, g);
	fill_rect(x + s * 0.07, y + h - s * 0.2, w * 0.45, s * 0.12, g);
	for (int k = 0; k < 3; k++) fill_rect(x + w * 0.58, y + s * 0.26 + k * s * 0.13, w * 0.32, s * 0.04, g);
	fill_rect(x + s * 0.07, y + s * 0.3, w * 0.45, s * 0.04, g);
}
static void woke(void) { cover_woke(shell_wake_src), power_woke(), awake_woke(); }   /* (prog_woke, `power 0`; what woke it:
	cover.c first, awake.c takes it) */
/* the control center's Boondocking (status_mode): its switch, its page */
static int boon_on(void) { return radio_mode() == RADIO_BOONDOCKING; }
static void boon_tap(void) { radio_mode_set(boon_on() ? RADIO_NORMAL : RADIO_BOONDOCKING, "the control center"); }
static void power_open(void) { push(&power_screen); }
static int face_syncs(const char *mode) { return (pyapp_sleep_caps(mode) & 2) != 0; }   /* (sleepscreen.c: it wakes for it) */
static char face_boot_id[32];
static double face_boot_at;
static void face_chosen(const char *id) {   /* chosen in Screensaver with no cached data yet: fetch right away */
	if (!id || !id[0] || getenv("CYBERSLATE_PREVIEW") || wifi_mode_held()) return;
	if (!(pyapp_sleep_caps(id) & 2) || pyapp_sleep_has_data(id)) return;
	if (wifi_online()) {
		logm("screensaver: %s has no data yet: fetching now", id);
		pyapp_sleep_sync_now(id);
	} else {
		logm("screensaver: %s has no data yet: turning Wi-Fi on to fetch", id);
		snprintf(face_boot_id, sizeof(face_boot_id), "%s", id);
		face_boot_at = now_ms();
		wifi_auto_on();
	}
}
static void face_boot_tick(void) {
	if (!face_boot_id[0]) return;
	if (now_ms() - face_boot_at > 45000 || wifi_mode_held()) { face_boot_id[0] = 0; return; }
	if (wifi_online()) {
		char id[32];
		snprintf(id, sizeof(id), "%s", face_boot_id);
		face_boot_id[0] = 0;
		if (!pyapp_sleep_has_data(id)) pyapp_sleep_sync_now(id);
	}
}
static int py_faces(const char **ids, const char **names, int max) {   /* (Screensaver's cards: the Python apps' faces) */
	int n;
	/* rescan app folders first: long-lived processes like sleepd never open Apps, so without a rescan they miss
	 * sleep faces added after startup and fall back to Today */
	pyapp_rescan();
	pyapp_sleep_faces(ids, &n, max);
	int k = 0;
	for (int i = 0; i < n; i++)
		if (strcmp(ids[i], CAL_APP)) ids[k] = ids[i], names[k++] = pyapp_name(ids[i]);   /* (Calendar's face is the mode "today") */
	return k;
}
static void headset_ui_changed(void) {
	player_vol_told();
	agent_headset_changed();
}
void prog_init(void) {   /* (the shared files' settings: the CyberSlate's are their defaults, but these name its own parts) */
	sleep_mode_syncs = face_syncs;   /* (a Python app's sleep face with a sleep sync wakes as Today does) */
	sleep_has_data = pyapp_sleep_has_data;   /* (empty cache bootstraps on sleep instead of showing "No data yet") */
	screensaver_faces = py_faces;   /* (… and Screensaver offers it) */
	screensaver_chosen = face_chosen;   /* (choosing a face with empty cache fetches immediately) */
	wifi_need_init();   /* (Wi-Fi on only when needed: wifi_need.c) */
	ssh_stay_file = env_or("CYBERSLATE_STAY_FILE", "/mnt/us/sshd/stay-on");   /* (SSH's "Stay on": development; every process, the
		watcher's sleep daemon too; the variable: tests) */
	wifi_off_keeps_bt = 1;   /* (Wi-Fi off in one tap; Bluetooth on again) */
	wifi_app_screen = &wifinets_screen;   /* (the control center's Wi-Fi ›: saved networks) */
	/* the control center layout: Bluetooth Wi-Fi Boondocking/SSH · Battery Sync Tickets · Today To-do Dream catcher
	 * (status.c's top) */
	status_batt_first = 1, status_bt_first = 1;
	status_wifi_own = piggyback_status, wifi_own_net = piggyback_up;   /* (the Wi-Fi tile and the header's arcs while Piggyback's network is up) */
	status_mode = (StatusMode){"Boondocking", boon_on, boon_tap, power_open, icon_tent};   /* (radio.c: over a half-height SSH) */
	status_beside_batt = (StatusBtn){"Tickets", NULL, tickets_from_panel, icon_tickets};
	status_row2[0] = (StatusBtn){"Today", NULL, cc_today, icon_today};
	status_row2[1] = (StatusBtn){"To-do", NULL, cc_todo, icon_todo};
	status_row2[2] = (StatusBtn){"Dream catcher", "A note to Journal", journal_quick_note, icon_dreamcatcher};   /* (Journal's
		screen `quick`, over whatever is in front) */
	status_row2_share[0] = status_row2_share[1] = 1, status_row2_share[2] = 2;   /* (Today, To-do small; Dream catcher wide) */
	ui_blur = blur_backdrop;   /* (popups with .blur: the screen behind them blurred; Bitchit: none, its PW4 ghosts) */
	ssh_share_open = ssh_share_push;   /* (SSH › Add a computer: a key for a laptop, sshshare.c; never on Bitchit) */
	status_play = (StatusPlay){last_state, last_toggle, last_open};   /* (the control center's play row) */
	status_head = headset_row;   /* (… and its headset row: headset.c) */
	status_bt_linked = headset_linked;   /* (… and "connected" when the headset is there for calls alone) */
	prog_watch_main = headset_watch_main, prog_told = headset_told;   /* (the headset's changes and its voice button) */
	headset_voice = voice_press, headset_changed = headset_ui_changed;
	prog_headphones = headphones;      /* (the headphones' Play: the last played) */
	watch_started = headphones_watch;  /* (… and while none of ours is up: the watcher's) */
	status_sync = &srow_status_sync;   /* (its Sync row: statusrow.c) */
	screensaver_cols = 3;   /* (its cards 3 across; Updates while asleep lives in Sync) */
	prog_sleeping = sleeping_grab;
	prog_woke = woke;   /* (the power button: held again, the wake's press no tap: powermenu.c; what woke it: awake.c) */
	logs_keep = 1;   /* (the logs kept for good, by month: sys.c) */
	awake_init();    /* (who keeps the Kindle awake, seen and logged: awake.c; battery.tsv's four columns) */
	radio_init();    /* (Boondocking, No emissions: radio.c answers every radio-on's question) */
	sleep_ssh_on_wake_file = 0;   /* (a wake starts SSH only if it was on at the sleep, or Stay on) */
	lock_pin = 1;   /* (Unlock › PIN) */
	kb_mode_key = 1;    /* (tap | swipe toggle key on the keyboard) */
	kb_mic = dictate_state, ed_mic_tap = dictate_tap;   /* (dictation: a microphone key while a headset's mic is there) */
	kb_caps_keys = 1;   /* (the keys always capital; shift shows the state) */
}
const char *const prog_usage =
	" | sleep-sync [--force] | paper-ingest DIR | reader-ingest BOOK [CACHE] | abook-index | battlog-line [SINCE]\n"
	"sleepscreen modes: today, photo, none, or a Python app with a sleep face (blockclock)\n"
	"deep links: storytime:new|pick|story:ID|read:ID, photos:album:ID[:N], apps:status|utilities|info:ID, day, tomorrow, "
	"journal, todo:item:N, wordmark";

int sleep_form;   /* (cyberslate.h: a C screen drawn as the sleep screen, not opened: shell.c's sleepscreen_render) */
/* ---- Journal entry points: quick note (with or without a screenshot) and headset voice memo ------------------- */
void journal_quick_note(void) {   /* (cyberslate.h) the control center's Dream catcher: a new entry over whatever is in front */
	if (top() == &status_screen) pop();
	logm("journal: a quick note");
	pyapp_push_at(pyapp_screen("journal"), "quick");
}
void journal_voice_press(void) {   /* (cyberslate.h) the headset's button: open Journal voice notebook, or toggle capture if already there */
	if (lock_showing()) { logm("journal: the headset's button, but the Kindle is locked"); return; }
	const char *mic = pyapp_mic_owner();
	if (mic && strcmp(mic, "journal") != 0) {
		logm("journal: the headset's button, but %s is recording: stopping it instead", mic);
		pyapp_record_stop_active();
		return;
	}
	if (pyapp_screen_is("journal", "journal_voice")) {
		logm("journal: the headset's button on voice notebook: toggling capture");
		pyapp_headset_press("journal");
		return;
	}
	if (top() == &status_screen) pop();
	logm("journal: the headset's button: a voice memo");
	/* start the recorder immediately before Journal finishes launching (pyapp.c), matching journal/main.py's
	 * NotebookScreen (`self.record(..., clean=True, wave=True, copy=..., stream=True, offrecord=True)`).
	 * Skip when this press arrived while an active or early recorder is already starting. */
	if (!(pyapp_sound_busy() & 1) && !pyapp_record_early_on()) pyapp_record_early("journal", 3600, 1, 1, 1, 1, 1);
	pyapp_push_at(pyapp_screen("journal"), "record");
}
int journal_image_path(char *p, size_t n) {   /* (cyberslate.h) a screenshot for Journal: a PNG in its inbox */
	char name[40];
	time_t t = time(NULL);
	strftime(name, sizeof(name), "J-%Y%m%d-%H%M%S.png", localtime(&t));
	return pyapp_inbox_path("journal", name, p, n);
}
void journal_quick_note_image(const char *path) {   /* (cyberslate.h) a quick note with that picture (Journal moves it in) */
	const char *b = strrchr(path, '/');
	char at[80];
	snprintf(at, sizeof(at), "quick:%s", b ? b + 1 : path);
	pyapp_push_at(pyapp_screen("journal"), at);
}
/* Last played (player_ui.h's lastplay, updated when Podcasts, Audiobooks, or Read Along Listen starts).
 * The control center's play row (status_play) and the headphones' Play button (prog_headphones, or the watcher's
 * `launch.sh resume` when no app of ours is up) resume it: if already loaded in its player it plays in place, otherwise
 * the front app closes and its app opens at the saved position. Never opens over the lock screen or while asleep. */
static PlayerLast last;
static const char *app_label(const char *a) {
	return !strcmp(a, "podcasts") ? "Podcasts" : !strcmp(a, "audiobooks") ? "Audiobooks" : !strcmp(a, "reader") ? "Read Along" : a;
}
static int last_audio(void) { return strcmp(last.app, "reader") != 0; }
static int last_live(void) {   /* 1: it's in its player now */
	if (last_audio()) {
		const AbBook *b = ab_now();
		return b && !strcmp(b->id, last.id);
	}
	const char *s = reader_open_sha();
	return s && !strcmp(s, last.id);
}
static int last_playing(void) {   /* the last played is in its player, playing */
	if (!player_last(&last) || !last_live()) return 0;
	return (last_audio() ? ab_state() : reader_listen_state()) == 1;
}
/* (cyberslate.h) after a call or recording ends: resume whatever audio_quiet stopped, in its player in place (no screen
 * changes); does nothing if nothing was playing when audio_quiet ran */
void audio_back(const char *who) {
	if (!quiet_was) return;
	/* (another mic consumer is still active — e.g. a recorder's `done` arrives after a call has already started;
	 * wait until that consumer ends to resume) */
	if (call_busy() || (pyapp_sound_busy() & 1) || dictate_state() == 1) return;
	quiet_was = 0;
	if (!player_last(&last) || !last_live()) { logm("%s: what was playing isn't in its player any more: not played on", who); return; }
	logm("%s: what was playing plays on (%s)", who, last.title);
	if (last_audio()) { if (ab_state() != 1) ab_toggle_play(); }
	else if (reader_listen_state() != 1) reader_listen_toggle();
}
static int last_state(char *t, size_t tn, char *s, size_t sn) {   /* (status_play.state) */
	if (!player_last(&last)) return 0;
	snprintf(t, tn, "%s", last.title[0] ? last.title : app_label(last.app));
	snprintf(s, sn, "%s%s%s", app_label(last.app), last.sub[0] ? " \xc2\xb7 " : "", last.sub);
	return last_live() && (last_audio() ? ab_state() : reader_listen_state()) == 1 ? 1 : 2;
}
static void resume_last(int play, const char *why) {
	if (lock_showing()) { logm("the last played (%s): the lock is up: nothing", why); return; }
	if (!player_last(&last)) { logm("the last played (%s): nothing played yet", why); return; }
	while (top() && top()->overlay) pop();   /* (the control center, a card) */
	logm("the last played (%s): %s %s (%s)%s", why, last.app, last.id, last.title, play ? ", playing" : "");
	if (last_live()) {   /* (in its player: on there) */
		if (last_audio()) {
			if (play && ab_state() != 1) ab_toggle_play();
			int at = stack_has(&audiobook_screen);   /* (if the player is already on the stack, pop down to it
				instead of pushing a duplicate) */
			if (at) while (depth() > at) pop();
			else push(&audiobook_screen);
		} else if (play && reader_listen_state() != 1) reader_listen_toggle();
		redraw(RD_FAST);
		return;
	}
	cyberslate_close_app();   /* (one app at a time: two of the player's hosts at once would share its one player) */
	const char *e = NULL;
	cyberslate_open(last_audio() ? last.app : "reader");
	if (!last_audio()) e = reader_resume_last(last.id, last.sub, last.cover, play) ? NULL : "the book isn't in Read Along any more";
	else e = !strcmp(last.app, "podcasts") ? podcasts_resume(last.id, play) : audiobooks_resume(last.id, play);
	if (e) logm("the last played: %s", e), pop();
}
static void last_toggle(void) {   /* (status_play.toggle: in its player, ⏯ there; else opened, playing) */
	if (player_last(&last) && last_live()) {
		if (last_audio()) ab_toggle_play();
		else reader_listen_toggle();
		return;
	}
	resume_last(1, "the control center's play");
}
static void last_open(void) { resume_last(0, "the control center"); }
static void headphones(int b) {   /* (prog_headphones: AVRCP 0 Play, 1 Pause, 2 Stop, 3 Next, 4 Prev) */
	if (b < 0 || b > 4) return;
	/* during dictation, a Voice mode call, or a voice memo, a short press may arrive as AVRCP Play or Pause
	 * (or AT+CHUP translated to Play); use it to stop/toggle capture instead of resuming or controlling media */
	if (b == 0 || b == 1) {
		if (dictate_state() == 1) { logm("the headphones' Play/Pause: dictating: done"); dictate_tap(); return; }
		if (call_busy() && agent_call_ptt_button()) return;   /* (push to talk: Play/Pause is Talk, then Send) */
		if (call_busy()) { logm("the headphones' Play/Pause: in a call: it ends"); call_end(); return; }
		if (pyapp_sound_busy() & 1) {
			const char *mic = pyapp_mic_owner();
			if (mic && !strcmp(mic, "journal")) { logm("the headphones' Play/Pause: a recording: it stops"); journal_voice_press(); }
			else { logm("the headphones' Play/Pause: %s recording: it stops", mic ? mic : "app"); pyapp_record_stop_active(); }
			return;
		}
	}
	/* Under cyberslate-btd, route AVRCP media buttons centrally to the active player (audio helpers do not subscribe
	 * to btd.sock). Under legacy Amazon Bluetooth, each helper runs receive-broadcast itself, so yield when running. */
	if (btd_active()) {
		if (ab_media_button(b) || reader_media_button(b) || pinknoise_media_button(b) || pyapp_play_media_button(b)) return;
	} else if (ab_ticking() || reader_hears_buttons() || pinknoise_hears_buttons() || pyapp_play_hears_buttons()) {
		return;
	}
	if ((b == 0 || b == 1) && pyapp_speak_button(b)) return;   /* (an app reading aloud, or paused by this button: Play/Pause toggles it) */
	if (b != 0) return;   /* (idle Pause/Stop/Next/Prev never launch or resume last played media) */
	if (!cyberslate_awake()) { logm("the headphones' Play: asleep: nothing"); return; }
	resume_last(1, "the headphones' Play");
}
/* the header: ✕ where Back leaves the app (a first screen, Calendar's To-do tab, and Journal), ‹
 * elsewhere; the Wi-Fi icon only on the apps' main screens */
static int from_apps;   /* `rossini apps`: Apps is at the bottom of the stack, the app chosen above it */
static int closes_app(void) {
	Screen *t = top_drawn();   /* (the screen drawn, including under a menu) */
	if (t == &settings_screen || t == &experiments_screen) return 0;   /* (a folder: ‹ back to Apps) */
	if (pyapp_depth(t) > 1) return 0;       /* (a Python app's nested screen: ‹, matching C apps) */
	return depth_drawn() == (from_apps ? 2 : 1) ||
	       (apps_depth && depth_drawn() == apps_depth + 1 && t != &app_info_screen)   /* (an app of Apps', not its Settings) */
	       || t == pyapp_screen("journal")
	       ;
}
/* Podcasts' Wi-Fi: never turn it on while asleep (Start up › Apps cuts Wi-Fi 100 s into sleep; a stalled download
 * retries every 30 s and would otherwise wake the radio — the wake restores Wi-Fi and the download resumes). Background
 * requests only trigger a sync if one is due (6 h); explicit user actions (download, search, Refresh) turn Wi-Fi on
 * even if held off. */
static void pod_wifi_on(void) {
	if (!cyberslate_awake()) return;
	srow_sync_if_stale();
}   /* (not between a power 1 and the wake's repaint) */
static void pod_wifi_user(void) { wifi_need_for("Podcasts", 120000, 1); }   /* (its fetching keeps it after) */
/* the apps whose data the sync brings (opening one 6 h after the last sync: a sync of everything) */
static int sync_app(const char *app) {
	static const char *const A[] = {"podcasts", "calendar", "day", "tomorrow", "todo", "today", "whitenoise", "messages", "blockclock", "mempool"};
	for (size_t i = 0; i < sizeof(A) / sizeof(A[0]); i++)
		if (!strncmp(app, A[i], strlen(A[i])) && (!app[strlen(A[i])] || app[strlen(A[i])] == ':')) return 1;
	return 0;
}
/* App launching and closing in this process. Opening an app with needs_net turns Wi-Fi on if it is off.
 * ✕ on an app returns to Apps rather than exiting to Amazon's UI (the Kindle tile on Apps exits). If opened from Apps,
 * pop back to it (apps_resume); if launched directly from the Library, replace the root with Apps (root_to_apps).
 * Closing an app stops any in-flight Agent turn while leaving session Wi-Fi intact. */
/* Eyeball's A2 drag frames leave ghosts: flash the screen it closes back to once (full black/white/screen deghosting
 * takes ~9 s on this panel) */
static int flash_back;
void cyberslate_app_closed(void) {
	agent_stop_turn();
	if (flash_back) flash_back = 0, redraw(RD_FLASH);
}
static int root_to_apps(void) {   /* (pop_root: the last screen's Back) */
	if (quit || top() == &apps_screen) return 0;
	logm("%s closed: Apps", top()->name);
	cyberslate_app_closed();
	from_apps = 1;
	replace_root(&apps_screen);
	return 1;
}
void cyberslate_close_app(void) {
	if (apps_depth && depth() > apps_depth) {   /* (opened from Apps: back to it) */
		while (depth() > apps_depth) pop();
		return;
	}
	while (depth() > 1) pop();
	if (top() != &apps_screen) root_to_apps();
}
/* Top-down swipe from the top edge outside the control-center slot (ui.c's ui_home): returns all the way to Apps from
 * any depth, like an app's ✕. Ignored on Apps itself and while the lock or unlock screen is up. */
static int home_swipe(void) {
	if (top() == &apps_screen || stack_has(&lock_screen) || stack_has(&unlock_screen)) return 0;
	/* never leave while a voice memo is recording, so an accidental swipe cannot interrupt or hide an active
	 * recording; only Stop, the headset button, or the power button ends it */
	if (pyapp_sound_busy() & 1) {
		logm("home: a swipe down from the top edge over %s: a recording is on, it goes on", top()->name);
		toast_note("Recording in progress", "Stop recording to return to the home screen");
		return 1;
	}
	logm("home: a swipe down from the top edge over %s", top()->name);
	cyberslate_close_app();
	return 1;
}
/* Charger state changed while awake: keep Wi-Fi on while plugged in (wifi_need.c, 1 min linger after unplug) and sync
 * everything, including uploading Journal recordings for transcription and agent briefs. Skipped when the user or a
 * radio mode (Boondocking, No emissions) holds Wi-Fi off. While asleep, sleepscreen.c handles plug wakes the same way. */
static void on_charger(int on) {
	if (!on) { wifi_need_off("the charger"); return; }
	if (wifi_mode_held() || wifi_held()) { logm("charger: plugged in; Wi-Fi is held off (%s): no sync", wifi_mode_held() ? wifi_mode_held() : "the user"); return; }
	logm("charger: plugged in: Wi-Fi on while it charges, a sync");
	wifi_need_on("the charger", 0, 60000);
	srow_sync_charger();
}
/* CLI/deep-link aliases and Calendar screen shortcuts (routed to pyapps/calendar's goto_NAME) */
static const char *app_alias(const char *app) {
	static char b[80];
	if (!strcmp(app, "agent")) return "chat";
	if (!strcmp(app, "wallet")) return "cashu";
	if (!strcmp(app, "tickets")) return "vibecode";
	if (!strcmp(app, "settings")) return "utilities";
	if (!strcmp(app, "todo")) return CAL_APP ":todo";
	if (!strcmp(app, "todo:settings")) return CAL_APP ":todosettings";
	if (!strncmp(app, "todo:", 5)) { snprintf(b, sizeof(b), CAL_APP ":%s", app + 5); return b; }   /* (todo:item:N) */
	if (!strcmp(app, "day") || !strcmp(app, "tomorrow") || !strcmp(app, "today")) { snprintf(b, sizeof(b), CAL_APP ":%s", app); return b; }
	return app;
}
void cyberslate_open(const char *app) {
	if (!strcmp(app, "resume")) { resume_last(1, "resume"); return; }   /* (the watcher's, at the headphones' Play) */
	app = app_alias(app);
	if (!strcmp(app, "messages")) {   /* the chosen protocol; none yet: the cards, with nothing started */
		if (!*messages_proto()) { logm("apps: open messages (choose a protocol)"); push(&messages_pick_screen); return; }
		app = messages_proto();
	}
	if (!strcmp(app, "bitchat") && !messages_bitchat_on()) {   /* (the deep link too: off until turned on) */
		logm("apps: bitchat is off: its settings instead");
		apps_info("messages");
		return;
	}
	cyberslate_front(app);
	const RApp *a = rapp(app);
	logm("apps: open %s", app);
	if (needs_net(app)) wifi_auto_on();   /* (wifi_need.c: a need while it's in front, 5 min after) */
	if (sync_app(app)) srow_sync_if_stale();   /* (if data is 6 h old, sync everything) */
	if (!strcmp(app, "eyeball")) flash_back = 1;   /* (its drag frames' ghosts: the screen it closes to flashes once) */
	if (!a || !a->screen) logm("apps: %s isn't here", app);
	else {
		const char *c = strchr(app, ':');
		if (c && pyapp_has(a->screen)) pyapp_open_at(a->screen, c + 1);   /* (APP:NAME…: a Python app's screen further in) */
		push(a->screen);
	}
}
static int pk_want_ab, pk_want_rd, pk_want_pn;   /* the power button wanted by the player, by Listen, by Pink Noise */
/* The power button is held while awake (powermenu.c: one tap opens its menu, two taps sleep); when a player
 * (Podcasts/Audiobooks, Read Along Listen, or Pink Noise) claims it, taps go to that player's sleep screen instead. */
static void powerkey_any(void) { power_hold_sync(); }
int power_player_wants(void) { return pk_want_ab || pk_want_rd || pk_want_pn; }
int player_dozing(void) { return ab_dozing() || reader_dozing() || pinknoise_dozing(); }   /* (apps.h) */
static void powerkey_ab(int on) { pk_want_ab = on, powerkey_any(); }
static void powerkey_rd(int on) { pk_want_rd = on, powerkey_any(); }
static void powerkey_pn(int on) { pk_want_pn = on, powerkey_any(); }
void prog_powerkey(void) { power_tap(); }
void power_player_tap(void) {   /* (whose: Listen's, Pink Noise's or the player's) */
	if (pk_want_rd) reader_power_key();
	else if (pk_want_pn) pinknoise_power_key();
	else ab_power_key();
}
/* `rossini sleep-sync [--force]`: periodic sync during a sleep-screen wake (sleepscreen.c: 00, 06, 12, 18 o'clock)
 * before redrawing the sleep screen. Turns Wi-Fi on if it was off, waits up to WAKE_WIFI_S for wifid to connect
 * (sleepscreen.c's abortSuspend wakes it), runs Python apps' syncs (pyapp_sync_wait) and the active sleep face's sync
 * while still asleep, then restores Wi-Fi if we turned it on. No window.
 * Exit 0 synced, 1 partial failure, 2 no Wi-Fi, 3 awake. */
#define WAKE_WIFI_S 100   /* (past powerd's countdown, ~70-85 s after the wake: see the wait's comment) */
static int sleep_sync(int argc, char **argv) {
	int force = argc > 2 && !strcmp(argv[2], "--force");
	defenv("CYBERSLATE_DIR", "/mnt/us/cyberslate");
	defenv("CYBERSLATE_HOME", getenv("CYBERSLATE_DIR"));
	char p[600];
	snprintf(p, sizeof(p), "%s/logs/sleep.txt", getenv("CYBERSLATE_HOME"));
	defenv("CYBERSLATE_LOG", p);
	cs_dir = getenv("CYBERSLATE_DIR"), cs_home = getenv("CYBERSLATE_HOME");
	setenv("TZ", "PST8PDT,M3.2.0,M11.1.0", 1);
	tzset();
	if (!force && !sleep_state_ok()) return 3;
	double t0 = now_ms();
	int use_netd = netd_active();
	int was = -1, up = 0;
	if (use_netd) netd_status(&was, NULL, 0, NULL, NULL, 0, NULL, 0);
	else was = lipc_get_int("com.lab126.cmd", "wirelessEnable", -1);
	if (was == 0 && wifi_mode_held()) { logm("sleep-sync: none: %s holds Wi-Fi off", wifi_mode_held()); return 0; }
	if (was == 0) {
		if (use_netd) netd_cmd("on", NULL, 0);
		else if (system("lipc-set-prop -i com.lab126.cmd wirelessEnable 1 2>/dev/null") != 0) {}
	}
	/* Under stock wifid, wifid stays suspended on RTC wake until abortSuspend triggers notReadyToSuspend (~60 s).
	 * Under cyberslate-netd, Wi-Fi connects directly in ~3 s without any wifid suspend quirk. */
	char cm[32] = "", seen[160] = "";
	for (int i = 0; i < WAKE_WIFI_S * 2 && !up; i++) {
		char was_cm[32];
		snprintf(was_cm, sizeof(was_cm), "%s", cm);
		if (use_netd) netd_status(NULL, cm, sizeof(cm), NULL, NULL, 0, NULL, 0);
		else lipc_get_str("com.lab126.wifid", "cmState", cm, sizeof(cm));
		if (strcmp(cm, was_cm) && strlen(seen) + strlen(cm) + 12 < sizeof(seen))
			snprintf(seen + strlen(seen), sizeof(seen) - strlen(seen), "%s%s@%d", *seen ? " " : "", cm, i / 2);
		if (!strcmp(cm, "CONNECTED")) up = 1;
		else {
			if (use_netd) {
				if (i == 0 || i == 20) netd_cmd("ensure", NULL, 0);
			} else if (i == 0 || i == 100) {
				if (system("lipc-set-prop -s com.lab126.cmd ensureConnection wifi 2>/dev/null") != 0) {}
			}
			usleep(500000);
		}
	}
	double tw = (now_ms() - t0) / 1000;
	int todo = -2, face = -2;
	const char *m = screensaver_mode();
	if (up) {
		if (force || sleep_state_ok()) {   /* (the Python apps' own syncs: Calendar's, its feeds and its To-do) */
			int cap = pyapp_count(), n = 0;
			const char **ids = cap > 0 ? malloc((size_t)cap * sizeof(*ids)) : NULL;
			if (ids) pyapp_sync_ids(ids, &n, cap);
			todo = -1;
			for (int i = 0; i < n; i++) {
				int r = pyapp_sync_wait(ids[i], batt_charging() ? 600000 : 60000);   /* (on the charger: time for Journal's briefs) */
				if (r == 0 && todo != 0) todo = 1;
				else if (r == 1) todo = 0;
			}
			free(ids);
		} else todo = -3;
		/* the chosen sleep face, if a Python app's with a sleep sync (Bitcoin's numbers): before it's drawn */
		if ((pyapp_sleep_caps(m) & 2) && (force || sleep_state_ok())) face = pyapp_sleep_sync(m, 60000) ? 0 : 1;
	}
	static const char *say[] = {"awake: not now", "not tried", "not set up", "failed", "synced"};
	logm("sleep: sync: Wi-Fi %s (%.0f s%s; %s %s), apps %s%s%s%s (%.0f s in all)",
	     up ? "connected" : "never connected", tw, was == 0 ? ", turned on" : "", use_netd ? "netd" : "wifid", seen, say[todo + 3],
	     face > -2 ? ", " : "", face > -2 ? m : "", face > -2 ? (face ? " synced" : " failed") : "", (now_ms() - t0) / 1000);
	if (was == 0) {
		if (use_netd) netd_cmd("off", NULL, 0);
		else if (system("lipc-set-prop -i com.lab126.cmd wirelessEnable 0 2>/dev/null") != 0) {}
	}
	return !up ? 2 : (todo == 0 || face == 0) ? 1 : 0;
}
/* What the command line names: an app (APPS), one of Apps' own (OPENS: Apps, then cyberslate_open's), or a deep link to a
 * screen further in (reachable over SSH and `rossini shot`):
 *   storytime:new, storytime:pick (New story; its book picker over that), storytime:story:ID (a story's page),
 *   storytime:read:ID (that story opened in the Reader); photos:album:ID[:N] (that album; its picture N);
 *   apps:status / apps:light (Apps with the quick-settings panel), apps:utilities / apps:settings (Settings folder),
 *   apps:experiments (Experiments folder), apps:info:ID (an app's Settings) */
int prog_start_parse(const char *app, Start *st) {
	static const char *OPENS[] = {"journal", "wordmark", "resume"};   /* (resume: the last played, playing) */
	memset(st, 0, sizeof(*st));
	static char al[80];
	snprintf(al, sizeof(al), "%s", app_alias(app)), app = al;   /* (todo, day, tomorrow, today: Calendar's screens) */
	st->st = !strcmp(app, "storytime:new") ? 1 : !strcmp(app, "storytime:pick") ? 2 : !strncmp(app, "storytime:story:", 16) ? 3 : !strncmp(app, "storytime:read:", 15) ? 4 : 0;
	if (st->st == 3) storytime_show(app + 16, 0);
	if (st->st == 4) storytime_show(app + 15, 1), st->st = 3;   /* (and Read on it) */
	if (st->st) app = "storytime";
	static char pyid[32];
	const char *c = strchr(app, ':');
	const RApp *pa = c && strncmp(app, "apps:", 5) ? rapp(app) : NULL;
	if (pa && pa->screen && pyapp_has(pa->screen)) {   /* APP:NAME…: a Python app opened at its screen NAME (its goto_NAME:
							    * photos:album:ID[:N], blockclock:settings) */
		pyapp_open_at(pa->screen, c + 1);
		snprintf(pyid, sizeof(pyid), "%.*s", (int)(c - app), app);
		app = pyid;
	}
	st->light = !strcmp(app, "apps:status") || !strcmp(app, "apps:light");
	st->util = !strcmp(app, "apps:utilities") || !strcmp(app, "apps:settings") ? 1 : !strcmp(app, "apps:experiments") ? 2 : 0;
	st->info = !strncmp(app, "apps:info:", 10) ? app + 10 : NULL;
	if (st->light || st->util || st->info) app = "apps";
	for (size_t i = 0; i < sizeof(OPENS) / sizeof(OPENS[0]); i++)
		if (!strcmp(app, OPENS[i])) st->open = app, app = "apps";
	const RApp *a = strchr(app, ':') ? NULL : rapp(app);
	st->first = a ? a->screen : NULL;
	st->app = app;
	return st->first != NULL;
}
void prog_start_push(const Start *st) {
	light_restore_stale();   /* (a dim an earlier run of the app left: the light back first) */
	push(st->first);
	if (st->open) cyberslate_open(st->open);
	/* restore state after a deploy (tools/deploy.sh passes CYBERSLATE_RESUME for the screen on top): reopen the
	 * player if it still has a loaded book or episode */
	const char *rs_ = getenv("CYBERSLATE_RESUME");
	if (rs_ && (!strcmp(rs_, "audiobook") || !strcmp(rs_, "podcast_sleep")) && ab_now()) push(&audiobook_screen);
	/* if audio was playing before the deploy closed us, resume it in its player */
	const char *rp = getenv("CYBERSLATE_RESUME_PLAY");
	if (rp && *rp == '1') {
		unsetenv("CYBERSLATE_RESUME_PLAY");   /* (not for our children) */
		resume_last(1, "a deploy");
	}
	if (st->light) status_open_soon();
	if (st->util) push(st->util == 2 ? &experiments_screen : &settings_screen);
	if (st->info && !apps_info(st->info)) fprintf(stderr, "cyberslate: no app %s\n", st->info);
	if (st->st == 3) push(&storytime_story_screen);
	else if (st->st) push(&storytime_new_screen);
	if (st->st == 2) push(&storytime_pick_screen);
}
/* a helper program we can run: a regular file with an x bit. Not access(X_OK): on the Oasis 3, Amazon's fsp FUSE
 * storage returns EACCES for every file even though exec succeeds */
static int runnable(const char *p) {
	struct stat s;
	return stat(p, &s) == 0 && S_ISREG(s.st_mode) && (s.st_mode & 0111);
}
/* the shared screens set for the CyberSlate (the shell's own settings follow) */
void prog_setup(const Start *st, int shot) {
	(void)shot;
	static char tts[600];
	snprintf(tts, sizeof(tts), "%s/bin/cyberslate-tts", getenv("CYBERSLATE_DIR"));
	if (runnable(tts)) reader_tts_cmd = tts;
	static char play[600];
	snprintf(play, sizeof(play), "%s/bin/cyberslate-play", getenv("CYBERSLATE_DIR"));
	if (runnable(play)) audiobooks_play_cmd = play;
	static char noise[600];
	snprintf(noise, sizeof(noise), "%s/bin/cyberslate-noise", getenv("CYBERSLATE_DIR"));
	if (runnable(noise)) pinknoise_cmd = noise;
	static char mic[600];
	snprintf(mic, sizeof(mic), "%s/bin/cyberslate-mic", getenv("CYBERSLATE_DIR"));
	if (runnable(mic)) voice_mic_cmd = mic;
	if (runnable(play)) voice_play_cmd = play;
	if (getenv("CYBERSLATE_MIC_CMD")) voice_mic_cmd = strdup(getenv("CYBERSLATE_MIC_CMD"));
	if (getenv("CYBERSLATE_PLAY_CMD")) voice_play_cmd = strdup(getenv("CYBERSLATE_PLAY_CMD"));
	static char tone[600];
	snprintf(tone, sizeof(tone), "%s/bin/cyberslate-tone", getenv("CYBERSLATE_DIR"));
	if (runnable(tone)) tone_cmd = tone;
	if (getenv("CYBERSLATE_TONE_CMD")) tone_cmd = strdup(getenv("CYBERSLATE_TONE_CMD"));
	if (getenv("CYBERSLATE_TTS_CMD")) reader_tts_cmd = strdup(getenv("CYBERSLATE_TTS_CMD"));
	static char callbin[600];
	snprintf(callbin, sizeof(callbin), "%s/bin/cyberslate-call", getenv("CYBERSLATE_DIR"));
	if (!runnable(callbin)) snprintf(callbin, sizeof(callbin), "%s/bin/cyberslate-butler", getenv("CYBERSLATE_DIR"));
	if (runnable(callbin)) call_cmd = callbin, agent_voice_resume = agent_call_resume, agent_voice_new = agent_call_new;
	const char *call_env = getenv("CYBERSLATE_CALL_CMD") ? getenv("CYBERSLATE_CALL_CMD") : getenv("CYBERSLATE_BUTLER_CMD");
	if (call_env) call_cmd = strdup(call_env), agent_voice_resume = agent_call_resume, agent_voice_new = agent_call_new;
	static char duplex[600];
	snprintf(duplex, sizeof(duplex), "%s/bin/cyberslate-duplex", getenv("CYBERSLATE_DIR"));
	if (runnable(duplex)) talk_cmd = duplex;
	if (getenv("CYBERSLATE_DUPLEX_CMD")) talk_cmd = strdup(getenv("CYBERSLATE_DUPLEX_CMD"));
	pinknoise_powerkey = powerkey_pn;
	static char bitchat[600];
	snprintf(bitchat, sizeof(bitchat), "%s/bin/cyberslate-bitchat", getenv("CYBERSLATE_DIR"));
	if (runnable(bitchat)) bitchat_cmd = bitchat;
	static char bt[600];
	snprintf(bt, sizeof(bt), "%s/bin/cyberslate-bt", getenv("CYBERSLATE_DIR"));
	bt_keyboards = runnable(bt);
	bitchat_allowed = messages_bitchat_on;
	bitchat_switch = messages_menu;
	audiobooks_wifi_on = wifi_auto_on, audiobooks_qr = qr_draw;
	audiobooks_powerkey = powerkey_ab, reader_powerkey = powerkey_rd;
	podcasts_wifi_on = pod_wifi_on, podcasts_wifi_user = pod_wifi_user;
	reader_bt_open = bt_listen_open, reader_bt_last = bt_last_name, reader_bt_connect = bt_connect_last;
	from_apps = st->first == &apps_screen;
}
static void open_youtube(void) {   /* (Audiobooks › + › Search YouTube) the Python app `youtube` over the library */
	Screen *s = pyapp_screen("youtube");
	if (s) pyapp_push_at(s, "");
	else toast("YouTube isn't on this Kindle");
}
/* a recording and the Agent (transcript.c): the players' AI popup opens either a new chat (chat_name == NULL) or an
 * existing thread about it (one app at a time: the player closes); a time tapped in its answers, or Listen ›, reopens the player there */
static void audio_ai(const char *dir, const char *title, const char *chat_name) {
	cyberslate_close_app();
	cyberslate_open("chat");
	if (chat_name) agent_open(dir, title, chat_name);
	else agent_listen_new(dir, title);
}
static void listen_at(const char *dir, double s) {
	char p[900], m[2400], key[200] = "";
	snprintf(p, sizeof(p), "%s/meta", dir);
	if (read_file(p, m, sizeof(m)) > 0 && strstr(m, "\nkey=")) snprintf(key, sizeof(key), "%.*s", (int)strcspn(strstr(m, "\nkey=") + 5, "\n"), strstr(m, "\nkey=") + 5);
	int pod = !strncmp(key, "podcast:", 8), ab = !strncmp(key, "abook:", 6);
	if (!pod && !ab) { toast("That recording isn't known here"); return; }
	const char *id = strchr(key, ':') + 1;
	logm("the Agent: %s from %.0f s", key, s);
	cyberslate_close_app();
	cyberslate_open(pod ? "podcasts" : "audiobooks");
	const char *e = s < 0 ? (pod ? podcasts_resume(id, 0) : audiobooks_resume(id, 0)) : pod ? podcasts_open_at(id, s * 1000) : audiobooks_open_at_s(id, s);
	if (e) toast(e);
}
void prog_setup_late(void) {
	audiobooks_ai = audio_ai, agent_listen_at = listen_at;
	audiobooks_localsend = localsend_audiobooks;   /* (Audiobooks › + › From the LocalSend app) */
	audiobooks_youtube = open_youtube;   /* (Audiobooks › +: YouTube, the Kindle's own network) */
	audiobooks_ownnet = ownnet_onoff, audiobooks_ownnet_state = ownnet_state;
	screensaver_photos = pyapp_screen("photos");   /* (Screensaver › Photo picks one in Photos; NULL: not installed) */
	calsync_setup();   /* (the sync arrows, left of the Wi-Fi icon, on a Python app's screen that asks for them) */
	prog_goto = pyapp_goto;   /* (`shot quizme+qdeck`: a Python app's own screens) */
	header_is_close = closes_app;   /* (wifi_icon_visible stays NULL so the Wi-Fi arcs appear on every screen) */
	pop_root = root_to_apps;
	ui_home = home_swipe;
	awake_charger_hook = on_charger;
	agent_online = wifi_online;
	ssh_wake_file = NULL;   /* (unused on CyberSlate; shell.c sets it for Bitchit) */
}
extern Screen book_screen, book_sheet_screen, agent_more_screen, agent_speed_screen;
Screen *prog_inner_screen(const char *n) {   /* `shot APP+NAME`: a screen further in, pushed over APP's */
	static const struct { const char *name; Screen *s; } LIST[] = {
		{"book", &book_screen}, {"book_sheet", &book_sheet_screen},
		{"bookchat", &agent_screen}, {"agent", &agent_screen}, {"bookchat_books", &agent_picker_screen}, {"agent_picker", &agent_picker_screen}, {"bookchat_more", &agent_more_screen}, {"papers_choose", &papers_choose_screen}, {"papers_topics", &papers_topics_screen}, {"bookchat_speed", &agent_speed_screen},
		{"reader", &reader_screen}, {"reader_toc", &reader_toc_screen},
		{"audiobook", &audiobook_screen}, {"audiobook_contents", &audiobook_contents_screen},
		{"audiobook_sleep", &ab_sleep_screen}, {"audiobook_light", &ab_light_screen}, {"audiobook_headphones", &ab_out_screen},
		{"localsend_receive", &localsend_screen}, {"localsend_ask", &localsend_ask},
		{"audiobook_actions", &ab_actions_screen}, {"audiobook_add", &ab_add_screen}, {"audiobook_source", &ab_src_screen}, {"audiobook_effects", &ab_fx_screen},
		{"podcast_show", &podcast_show_screen}, {"podcast_search", &podcast_search_screen},
		{"podcast_notes", &podcast_notes_screen}, {"podcast_actions", &podcast_actions_screen}, {"podcast_sleep", &ab_doze_screen}, {"player_mark", &player_mark_screen}, {"ssh_share", &ssh_share_screen}, {"ssh_forget", &ssh_forget_screen}, {"listen_sleep", &reader_doze_screen},
		{"bitchat_dm", &bitchat_dm_screen}, {"bitchat_name", &bitchat_name_screen},
		{"utilities", &settings_screen}, {"settings", &settings_screen}, {"experiments", &experiments_screen}, {"status", &status_screen},
		{"lock", &lock_screen}, {"power_menu", &power_menu_screen}, {"power_opts", &power_opts_screen}, {"screenshot", &screenshot_screen}, {"markup", &markup_screen}, {"button", &button_screen}, {"unlock_set", &unlock_set_screen}, {"unlock_check", &unlock_check_screen}, {"ticket", &ticket_screen}, {"ticket_more", &ticket_more_screen}, {"vibecode_new", &tickets_new_screen}, {"tickets_new", &tickets_new_screen}, {"vibecode_filed", &tickets_filed_screen}, {"tickets_filed", &tickets_filed_screen}, {"wifinet", &wifinet_screen},
		{"pn_mixes", &pn_mixes_screen}, {"pn_timer", &pn_timer_screen}, {"pn_doze", &pn_doze_screen}, {"pn_headphones", &pn_out_screen},
		{"confirm", &confirm_screen},
	};
	for (size_t i = 0; i < sizeof(LIST) / sizeof(LIST[0]); i++)
		if (!strcmp(LIST[i].name, n)) return LIST[i].s;
	return pyapp_screen(n);   /* (a Python app by its id: todo, journal…; NULL: no such screen) */
}
Screen *prog_sleep_screen(const char **mode_) {   /* today, photo, none or a Python app's id (Screensaver's choice by default) */
	const char *mode = *mode_;
	if (!mode) mode = screensaver_mode();
	Screen *s = !strcmp(mode, "photo") ? &sleepphoto_screen : !strcmp(mode, "none") ? &sleepblur_screen : NULL;
	/* Today is Calendar's sleep face; any other Python app's face is named by its id (drawn live or from its cached
	 * frame via pyapp.c, falling back to Today if unavailable) */
	if (!s && strcmp(mode, "today") && pyapp_name(mode) && !(s = pyapp_sleep_screen(mode)))
		logm("sleepscreen: %s has no face to draw: Today instead", mode), mode = "today";
	if (!s && !strcmp(mode, "today") && !(s = pyapp_sleep_screen(CAL_APP))) logm("sleepscreen: Today (%s) has no face to draw", CAL_APP);
	if (!s) return NULL;
	if (s == &sleepphoto_screen) {
		char pp[600];
		screensaver_photo_path(pp, sizeof(pp));
		if (!exists(pp)) { logm("sleepscreen: photo: none chosen (%s): not drawn", pp); return NULL; }
	}
	if (s == &sleepblur_screen && !exists(sleep_under_path())) { logm("sleepscreen: none: no grab of the screen: not drawn"); return NULL; }
	*mode_ = mode;
	return s;
}
int prog_is_apps(Screen *t) { return t == &apps_screen || t == &settings_screen || t == &experiments_screen; }
void prog_tick(void) {
	calsync_tick();      /* (the header's sync arrows, where an app asks for them) */
	face_boot_tick();    /* (selected sleep face with empty cache waiting for Wi-Fi) */
	nightshift_tick();   /* (dark mode at the night's start and end: app_nightshift.c) */
	srow_sync_tick();    /* (Apps' sync: on while an app is in front of it) */
	wifi_need_tick();    /* (Wi-Fi off when nothing needs it: wifi_need.c) */
	piggyback_tick();    /* (Piggyback, if it is up: its network, its phone, its requests: piggyback.c) */
	player_light_front();   /* (Playback Dimming given up under the control center or another screen: player_ui.h) */
	call_tick();         /* (a call's helper that won't end after `end`: stopped, call.c) */
	power_tick();        /* (the power button held, the idle sleep: powermenu.c) */
	awake_tick();        /* (after it: who keeps the Kindle awake, seen and logged; decides nothing: awake.c) */
}
void prog_closing(void) { agent_stop_turn(); vault_on_sleep(); }   /* (if Chat has an answer coming: Wi-Fi goes, its message back in the draft) */
void prog_closed(void) { podcasts_quit(); vault_shutdown(); }   /* (a background download stopped, its .part kept: it goes on at the next open) */
#define NO_CMD (-999)
static int command(const char *app, int argc, char **argv) {   /* (children with no window) */
	if (!strcmp(app, "web-config")) return web_config_main(argc, argv);   /* (Web Config's page, a child) */
	if (!strcmp(app, "piggyback-serve")) return piggyback_serve_main(argc, argv);   /* (Piggyback's page, a child) */
	if (!strcmp(app, "localsend-serve")) return localsend_serve_main(argc, argv);   /* (LocalSend receiver helper) */
	if (!strcmp(app, "cashu-receive-serve")) {
		cs_dir = env_or("CYBERSLATE_DIR", prog_dir);
		cs_home = env_or("CYBERSLATE_HOME", cs_dir);
		return cashu_receive_serve_main(argc, argv);
	}
	if (!strcmp(app, "seeds-serve")) {
		cs_dir = env_or("CYBERSLATE_DIR", prog_dir);
		cs_home = env_or("CYBERSLATE_HOME", cs_dir);
		return seeds_serve_main(argc, argv);
	}
	if (!strcmp(app, "agent-tool")) {   /* (no window: one of the Agent's tools for Voice mode, a child: agenttools.c) */
		cs_dir = env_or("CYBERSLATE_DIR", prog_dir);
		cs_home = env_or("CYBERSLATE_HOME", cs_dir);
		return agent_tool_main(argc, argv);
	}
	if (!strcmp(app, "book-tool") || !strcmp(app, "bookchat-tool")) {
		cs_dir = env_or("CYBERSLATE_DIR", prog_dir);
		cs_home = env_or("CYBERSLATE_HOME", cs_dir);
		return book_tool_main(argc, argv);
	}
	if (!strcmp(app, "reader-page")) {
		defenv("CYBERSLATE_DIR", prog_dir);
		defenv("CYBERSLATE_HOME", getenv("CYBERSLATE_DIR"));
		setenv("CYBERSLATE_NO_INPUT", "1", 1), setenv("CYBERSLATE_NOWINDOW", "1", 1);
		if (ui_init() < 0) return 1;
		int r = reader_render_main(argc, argv);
		ui_close();
		return r;
	}
	if (!strcmp(app, "sleep-sync")) return sleep_sync(argc, argv);
	if (!strcmp(app, "battlog-line")) {   /* (tests, tools/awake-test.py: the names and this minute's line as battlog.c's child
		in the watcher would write them, and with SINCE (an epoch) what battlog_load reads back; nothing is written) */
		cs_dir = env_or("CYBERSLATE_DIR", prog_dir);
		cs_home = env_or("CYBERSLATE_HOME", cs_dir);
		char l[300];
		battlog_head(l, sizeof(l)), fputs(l, stdout);
		battlog_line(l, sizeof(l), 0, 0), fputs(l, stdout);
		if (argc > 2) {
			BattRow *rows;
			int n = battlog_load(atol(argv[2]), &rows);
			printf("loaded %d rows", n);
			if (n) printf(" %ld..%ld", rows[0].t, rows[n - 1].t);
			printf("\n");
			free(rows);
		}
		return 0;
	}
	if (!strcmp(app, "reader-ingest") || !strcmp(app, "reader-info") || !strcmp(app, "paper-ingest")) {   /* (no window: a child of
		the Agent's book picker, and of Papers: a book or an arXiv paper made into the Reader's cache) */
		defenv("CYBERSLATE_HOME", env_or("CYBERSLATE_DIR", prog_dir));
		return reader_cmd_main(argc, argv);
	}
	if (!strcmp(app, "agent-turn") || !strcmp(app, "agent-models") ||
	    !strcmp(app, "bookchat-turn") || !strcmp(app, "bookchat-models")) {
		cs_dir = env_or("CYBERSLATE_DIR", prog_dir);
		cs_home = env_or("CYBERSLATE_HOME", cs_dir);
		setenv("TZ", "PST8PDT,M3.2.0,M11.1.0", 1);
		tzset();
		return strstr(app, "-turn") ? agent_turn_main(argc, argv) : agent_models_main(argc, argv);
	}
	if (!strcmp(app, "pyapp-exec")) return pyapp_exec_main(argc, argv); /* (no window: a Python app's process, pyapp.c) */
	if (!strcmp(app, "pyapp-jail")) return pyapp_jail_main(argc, argv);   /* (no window: a command as an app's process runs) */
	if (!strcmp(app, "pyapp-zygote")) return pyapp_zygote_main(argc, argv);   /* (no window: the warm Python, pyapp.c) */
	if (!strcmp(app, "app-check")) {   /* (no window: a vibe-coded app started once to see that it draws: pyapp.c) */
		defenv("CYBERSLATE_DIR", prog_dir);
		defenv("CYBERSLATE_HOME", getenv("CYBERSLATE_DIR"));
		setenv("CYBERSLATE_NO_INPUT", "1", 1), setenv("CYBERSLATE_NOWINDOW", "1", 1);
		if (ui_init() < 0) return 1;
		int r = pyapp_check_main(argc, argv);
		ui_close();
		return r;
	}
	if (!strcmp(app, "llm-stream")) {   /* (no window: an app's streamed request to a model, a child: llm_stream.c) */
		cs_dir = env_or("CYBERSLATE_DIR", prog_dir);
		cs_home = env_or("CYBERSLATE_HOME", cs_dir);
		return llm_stream_main(argc, argv);
	}
	if (!strcmp(app, "llm-once")) return llm_once_main(argc, argv);     /* (no window: a Python app's AI question, a child) */
	if (!strcmp(app, "https-once")) return https_once_main(argc, argv);
	if (!strcmp(app, "radio-look")) {   /* (no window: radio.c's guard, its look by hand and for tools/bt-idle-test.py) */
		cs_dir = env_or("CYBERSLATE_DIR", prog_dir);
		cs_home = env_or("CYBERSLATE_HOME", cs_dir);
		return radio_look_main(argc, argv);
	}
	if (!strcmp(app, "image-fit")) return image_fit_main(argc, argv);   /* (no window: a downloaded picture made ours, a child, as nobody) */
	if (!strcmp(app, "ws-relay")) return ws_relay_main(argc, argv);    /* (no window: a Python app's WebSocket, a child, as nobody) */
	if (!strcmp(app, "abook-serve")) return abook_serve_main(argc, argv);
	if (!strcmp(app, "abook-index")) {   /* (no window: Audiobooks' index of /mnt/us/audiobooks, in a child; abook.c) */
		cs_dir = env_or("CYBERSLATE_DIR", prog_dir);
		cs_home = env_or("CYBERSLATE_HOME", cs_dir);
		return abook_index_main(argc, argv);
	}
	if (!strcmp(app, "pod-art")) return pod_art_main(argc, argv);   /* (no window: a show's artwork made, in a child; pod.c) */
	if (!strcmp(app, "pod-feed")) {   /* (no window: a podcast's feed read, in a child; pod.c) */
		cs_dir = env_or("CYBERSLATE_DIR", prog_dir);
		cs_home = env_or("CYBERSLATE_HOME", cs_dir);
		return pod_feed_main(argc, argv);
	}
	return NO_CMD;
}
int prog_command(const char *cmd, int argc, char **argv, int *rc) {
	int r = command(cmd, argc, argv);
	if (r == NO_CMD) return 0;
	*rc = r;
	return 1;
}
