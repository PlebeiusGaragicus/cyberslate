/*
 * nightshift.h — Night Shift: when the night is, and what is set for it (nightshift.c; config/nightshift.conf).
 */
#ifndef CYBERSLATE_NIGHTSHIFT_H
#define CYBERSLATE_NIGHTSHIFT_H
#include <time.h>

void nightshift_tick(void);       /* (prog_tick) once a minute: the daemon told, dark mode at a boundary */
void nightshift_tick_now(void);   /* … now, whatever it was told before (a setting changed, the daemon is back) */

enum { NS_OFF, NS_SUN, NS_TIME };
int ns_mode(void);
int ns_from(void), ns_to(void);   /* NS_TIME's hours, minutes after midnight */
int ns_loc(double *lat, double *lon);   /* NS_SUN's place; 1: one is set */
int ns_sun(time_t now, double lat, double lon, time_t *rise, time_t *set);   /* that day's sun there; 0: no sunset */
int ns_warmth(void);              /* the night's warmth 0..10, or -1: the day's */
int ns_dark(void);                /* dark mode switched with the hours */
/* set and in force at once */
void ns_mode_set(int mode), ns_from_set(int m), ns_to_set(int m), ns_loc_set(double lat, double lon);
void ns_warmth_set(int w), ns_dark_set(int on);
#endif
