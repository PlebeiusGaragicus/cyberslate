/*
 * tickets.h — the tickets kept on the slate (tickets.c): what should change, and what crashed, for the agent that builds
 * the CyberSlate (tools/vibecode.sh copies them over SSH). The screens they are read and written on are
 * src/shell/app_tickets.c.
 */
#ifndef CYBERSLATE_TICKETS_H
#define CYBERSLATE_TICKETS_H
#include <stddef.h>

typedef struct { char id[32], first[120], status[16]; int shot, num, seen; } Ticket;   /* FIRST: its text's first line; STATUS "open" | "done" | "ignored" */
int tickets_load(Ticket *t, int max);          /* every ticket, the newest first: how many */
void ticket_path(const char *id, const char *ext, char *p, size_t n);   /* ID's file: "txt", "png", "orig.png" (as taken, once marked up), "marks" */
void ticket_new_id(char *o, size_t n);         /* the id of one begun at this moment (its folder made) */
/* a note filed: SHOT the id its picture was taken under ("": none), FROM the app in front ("": none). Its number */
int ticket_file(const char *shot, const char *from, const char *text);
int ticket_set_status(const char *id, const char *st);   /* 0 written */
void ticket_marked(const char *id);            /* ID's marks were drawn or taken out: its header says which */
void ticket_drop_shot(const char *id);         /* its picture and marks deleted */
void ticket_delete(const char *id);            /* all of it */
/* an app's crash, filed as a ticket by itself (the screen with it if SHOT): its number; 0 when the same crash's ticket
 * is still open, -1 when it couldn't be written */
int tickets_crash(const char *app, const char *err, const char *where, const char *ev, const char *tb, int shot);
/* plain-text ticket created by a granted app (never edits/overwrites existing tickets): number, or -1 on error */
int tickets_create_text(const char *from, const char *text, char *id_out, size_t id_n);
/* read-only JSON array of tickets appended to *O; status_filter: ""/"all"/"open"/"done"/"ignored", limit <= 0 for all */
void tickets_json(char **o, size_t *ol, size_t *oc, const char *status_filter, int limit);
#endif
