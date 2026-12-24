/*
 * btstate.h — Bluetooth as the shell knows it (btstate.c): the radio, the devices, and the asking.
 */
#ifndef CYBERSLATE_BTSTATE_H
#define CYBERSLATE_BTSTATE_H
#include "cyberslate.h"

int bt_state(void);           /* -1 not known yet, 0 off, 1 on, 2 connected, 3 turning on, 4 turning off */
int bt_connected_count(void); /* number of connected audio headsets (0, 1, or 2) */
const char *bt_name(void);    /* the connected device's name ("" if none) */
int bt_look(void);            /* everything shown, as one number: a change means redraw */
const char *bt_last_name(void);   /* the headphones last connected, else the first paired ("" none) */
void bt_set(int on);          /* Bluetooth on or off */
void bt_connect_last(void);   /* Bluetooth on if off, then Connect those (in the background) */

void bt_tick(int every_ms);     /* the daemon asked again if it has been EVERY_MS (sooner while something is under way) */
void bt_ask(void);              /* … now */
void bt_changed(int state);     /* the daemon said the radio's state (-1: something else changed) */
extern int bt_events;           /* the shell hears the daemon's events (watchers.c): they come to bt_changed */

/* what Settings › Bluetooth draws and asks */
#define BT_MAXDEV 8
typedef struct { char addr[20], name[64]; int connected, cod, hid, slot, pin_slot, batt, chg; } BtDev;
typedef struct {
	int st;                  /* as the daemon said it: -1 not known yet, 0 off, 1 on, 2 connected */
	char name[64];           /* the connected headset's, or both */
	BtDev dev[BT_MAXDEV];    /* the paired devices */
	int ndev;                /* (-1: not read yet) */
	BtDev found[BT_MAXDEV];  /* what the search found, but for the paired */
	int nfound;
	BtdSlot slot[2];         /* the headsets #1 and #2 */
	int route, nconn;        /* which plays (1, 2, 3 both); how many are connected */
	int adding;              /* a device is being added: a search, or a pairing asked for */
	double scan_at;          /* the search's start (0: none) */
	char pairing[20], pairing_name[64];   /* the device being paired ("" none) */
	int pin;                 /* the code to type on a keyboard being paired (-1 none) */
	char acting[20];         /* the device being connected or disconnected ("" none) */
	int acting_conn;         /* … 1: connected */
	double answered_at;      /* the daemon's last answer (now_ms) */
} BtView;
const BtView *bt_view(void);
/* I: an index in dev[], bt_pair's in found[] */
void bt_connect(int i, int conn), bt_forget(int i), bt_pin(int i);
void bt_route(int to), bt_swap(void);
void bt_scan(void), bt_pair(int i);
int bt_scanning(void);
void bt_scan_end(void);         /* no device added after all: the search stopped */
void bt_add_end(void);          /* … and a pairing under way not waited for */
int bt_idle_on(void);           /* Bluetooth off when unused (config/radio.conf bt_idle_min) */
void bt_idle_set(int on);
#endif
