/*
 * pod.h — Podcasts' shows and episodes (pod.c).
 */
#ifndef CYBERSLATE_POD_H
#define CYBERSLATE_POD_H

#include <stddef.h>

typedef struct {
	char id[17];
	long pub;
	double ms;
	long long size;
	char *url, *title;
	int played;
	double at;
	long when;
	long added;
	signed char have;
} PodEp;

typedef struct {
	char id[17];
	char *feed, *title, *author, *art;
	long since, checked, latest;
	PodEp *ep;
	int nep;
} PodShow;

typedef struct {
	PodShow *s;
	int n;
	double saved;
} Pods;

const char *pod_root(void);
void pod_path(char *o, size_t n, const char *name);
void pod_id(const char *s, char *out);
void pod_load(Pods *p);
void pod_free(Pods *p);
void pod_save(const Pods *p);
void pod_save_state(const Pods *p);
int pod_read_eps(PodShow *s);
void pod_write_eps(const PodShow *s);
int pod_add(Pods *p, const char *feed, const char *title, const char *author, const char *art);
void pod_remove(Pods *p, int i);
void pod_file(const PodShow *s, const PodEp *e, char *o, size_t n);
int pod_have(const PodShow *s, const PodEp *e);
void pod_have_reset(Pods *p);
long long pod_part(const PodShow *s, const PodEp *e);
void pod_drop_file(const PodShow *s, const PodEp *e);
void pod_art(const PodShow *s, char *o, size_t n);
void pod_art_big(const PodShow *s, char *o, size_t n);
char *pod_notes(const PodShow *s, const PodEp *e);
int pod_info(PodShow *s);
int pod_art_main(int argc, char **argv);
int pod_feed_main(int argc, char **argv);

#endif
