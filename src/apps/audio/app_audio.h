/*
 * app_audio.h — what the rows of Audio (Podcasts and Audiobooks in one: app_audio.c) and of Pink Noise
 * (app_pinknoise.c) in the app table name (src/shell/app_apps.c).
 */
#ifndef APP_AUDIO_H
#define APP_AUDIO_H

void audio_setup(void);        /* its player, Podcasts' and Audiobooks' too (os.h: os_player) */
void podcasts_bg_tick(void);   /* each second, whatever is in front: the downloads that go on with the app closed */

void pinknoise_setup(void);    /* its player */
void pinknoise_tick(void);     /* each second, whatever is in front: the sleep timer */

#endif
