/*
 * app_audio.h — what the rows of Audio (Podcasts and Audiobooks in one: app_audio.c) and of Pink Noise
 * (app_pinknoise.c) in the app table name (src/shell/app_apps.c).
 */
#ifndef APP_AUDIO_H
#define APP_AUDIO_H

#include "ui.h"

extern Screen audio_screen, audiobooks_screen, audiobook_screen, audiobook_contents_screen;
extern Screen ab_sleep_screen, ab_out_screen, ab_actions_screen, ab_add_screen, ab_fx_screen, ab_src_screen;
extern Screen podcasts_screen, podcast_show_screen, podcast_search_screen, podcast_notes_screen, podcast_actions_screen;
void audio_open_tab(int tab);

void audio_setup(void);        /* its player, Podcasts' and Audiobooks' too (os.h: os_player) */
void podcasts_bg_tick(void);   /* each second, whatever is in front: the downloads that go on with the app closed */
double audio_settings(double y), audiobooks_settings(double y), podcasts_settings(double y);
int audio_settings_tap(const Ev *e), audiobooks_settings_tap(const Ev *e), podcasts_settings_tap(const Ev *e);

#endif
