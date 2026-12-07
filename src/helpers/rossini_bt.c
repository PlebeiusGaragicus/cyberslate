/*
 * rossini_bt.c — `rossini-bt hid-connect|hid-disconnect ADDRESS` (2026-11-08): a Bluetooth keyboard's Connect and
 * Disconnect for the Bluetooth app (app_bluetooth.c). btfd's Connect/Disconnect are A2DP only (on a keyboard:
 * "Unsupported/Unimplemented Profile"), and nothing of Amazon's calls btmanagerd's HID host, so this asks it
 * directly through Amazon's client library: libace_bt.so (glibc, dlopen'ed: a dynamic glibc program, like
 * rossini-tts) — aceBT_openSession(1 = dual mode, no callbacks), aceBT_HIDHost_connectProfile / disconnectProfile
 * (the address as 6 bytes, as printed), aceBT_closeSession. Exit 0 when btmanagerd took the request; a connect
 * then pages the keyboard for ~15 s, and a keyboard that's asleep doesn't answer (a keypress on it connects it).
 * Tried on the Basic 2026-11-08: disconnect drops /dev/input/eventN at once; connect to a sleeping one: status 6.
 */
#include <dlfcn.h>
#include <stdio.h>
#include <string.h>

typedef struct { unsigned char a[6]; } BdAddr;

int main(int argc, char **argv) {
	BdAddr a;
	unsigned v[6];
	int conn = argc == 3 && !strcmp(argv[1], "hid-connect");
	if (argc != 3 || (!conn && strcmp(argv[1], "hid-disconnect")) ||
	    sscanf(argv[2], "%2x:%2x:%2x:%2x:%2x:%2x", &v[0], &v[1], &v[2], &v[3], &v[4], &v[5]) != 6) {
		fprintf(stderr, "usage: rossini-bt hid-connect|hid-disconnect AA:BB:CC:DD:EE:FF\n");
		return 2;
	}
	for (int i = 0; i < 6; i++) a.a[i] = (unsigned char)v[i];
	void *h = dlopen("libace_bt.so", RTLD_NOW);
	if (!h) { fprintf(stderr, "rossini-bt: %s\n", dlerror()); return 1; }
	int (*open_s)(int, void *, void **) = (int (*)(int, void *, void **))dlsym(h, "aceBT_openSession");
	int (*close_s)(void *) = (int (*)(void *))dlsym(h, "aceBT_closeSession");
	int (*op)(BdAddr *) = (int (*)(BdAddr *))dlsym(h, conn ? "aceBT_HIDHost_connectProfile" : "aceBT_HIDHost_disconnectProfile");
	if (!open_s || !close_s || !op) { fprintf(stderr, "rossini-bt: libace_bt.so lacks the HID host calls\n"); return 1; }
	void *s = NULL;
	int r = open_s(1, NULL, &s);
	if (r) { fprintf(stderr, "rossini-bt: aceBT_openSession: %d\n", r); return 1; }
	r = op(&a);
	fprintf(stderr, "rossini-bt: %s %s: %d\n", argv[1], argv[2], r);
	close_s(s);
	return r ? 1 : 0;
}
