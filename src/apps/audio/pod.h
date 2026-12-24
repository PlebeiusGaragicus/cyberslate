/*
 * pod.h — Podcasts' shows and episodes (pod.c), for app_podcasts.c.
 *
 * In CYBERSLATE_HOME/podcasts/: shows.tsv (the subscriptions), SHOWID.eps (its episodes, newest first, from its feed:
 * `pod-feed`, a child), SHOWID.notes (each episode's notes as text), SHOWID.info (the feed's title, author and
 * artwork), SHOWID.jpg (the artwork, grey, 360 DU; SHOWID.big.jpg as wide as the screen, for podcast sleep), state.tsv
 * (what was played, where, what's in Episodes), saved.txt
 * (Smart Speed's total). The episodes' files: pod_root()/SHOWID/EPID.mp3|m4a (.part while downloading).
 */
#ifndef CYBERSLATE_POD_H
#define CYBERSLATE_POD_H

#include <stddef.h>

typedef struct {
	char id[17];        /* FNV-1a of its guid (else its file's URL), hex */
	long pub;           /* published (epoch s; 0 not known) */
	double ms;          /* its length (the feed's; the player's once it has played; 0 not known) */
	long long size;     /* its file's bytes, as the feed says (0 not known) */
	char *url, *title;
	int played;         /* played to the end, or marked played */
	double at;          /* where it was left (ms) */
	long when;          /* last played (epoch s) */
	long added;         /* in Episodes since (epoch s): downloaded, or waiting to be; 0 not */
	signed char have;   /* cached file presence: 0 unknown, 1 absent, 2 present (pod_have / pod_drop_file) */
} PodEp;
typedef struct {
	char id[17];        /* FNV-1a of the feed's URL */
	char *feed, *title, *author, *art;   /* art: the artwork's URL */
	long since, checked, latest;   /* subscribed; the feed last read; the newest episode's date seen then */
	PodEp *ep;          /* newest first */
	int nep;
} PodShow;
typedef struct {
	PodShow *s;
	int n;
	double saved;       /* Smart Speed's ms left out, in all */
} Pods;

const char *pod_root(void);                            /* the episodes' files: PODCASTS_DIR, else /mnt/us/podcasts */
void pod_path(char *o, size_t n, const char *name);    /* CYBERSLATE_HOME/podcasts/NAME */
void pod_id(const char *s, char *out);                 /* 16 hex digits + NUL */
void pod_load(Pods *p);
void pod_free(Pods *p);
void pod_save(const Pods *p);                          /* shows.tsv, state.tsv, saved.txt */
void pod_save_state(const Pods *p);                    /* state.tsv, saved.txt: the places (while something plays) */
int pod_read_eps(PodShow *s);                          /* SHOWID.eps again (after a refresh): played, places and Episodes
                                                        * kept; an episode in Episodes that left the feed stays. -1: none */
void pod_write_eps(const PodShow *s);
int pod_add(Pods *p, const char *feed, const char *title, const char *author, const char *art);   /* its index (or the
                                                        * one already there) */
void pod_remove(Pods *p, int i);                       /* unsubscribed: its files go */
void pod_file(const PodShow *s, const PodEp *e, char *o, size_t n);   /* the episode's file */
int pod_have(const PodShow *s, const PodEp *e);        /* downloaded (cached on e->have) */
void pod_have_reset(Pods *p);                          /* clear cached presence bits (e.g. on open) */
long long pod_part(const PodShow *s, const PodEp *e);  /* the bytes downloaded so far (-1: none) */
void pod_drop_file(const PodShow *s, const PodEp *e);  /* its file (and .part) deleted */
void pod_art(const PodShow *s, char *o, size_t n);     /* CYBERSLATE_HOME/podcasts/SHOWID.jpg */
void pod_art_big(const PodShow *s, char *o, size_t n); /* CYBERSLATE_HOME/podcasts/SHOWID.big.jpg (the screen's width: podcast sleep) */
char *pod_notes(const PodShow *s, const PodEp *e);     /* the notes' text (malloc'd; NULL: none) */
int pod_info(PodShow *s);                              /* SHOWID.info → an empty title, author, artwork filled: 1 changed */
int pod_art_main(int argc, char **argv);               /* `pod-art DL DST BIG SMALL_PX BIG_PX`: artwork → the two grey JPEGs */
int pod_feed_main(int argc, char **argv);              /* `pod-feed SHOWID FILE`: FILE (RSS) → SHOWID.eps, .notes, .info */

/* Podcasts itself (app_podcasts.c), as the shell and Audio use it */
extern void (*podcasts_wifi_on)(void);                 /* Wi-Fi on, if it's off (set by the shell); NULL: never from here */
extern void (*podcasts_wifi_user)(void);               /* … for what the owner asks for; NULL: podcasts_wifi_on */
const char *podcasts_resume(const char *id, int play); /* episode ID in the player at its place; NULL ok, else why not */

#endif
