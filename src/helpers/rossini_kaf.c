/*
 * rossini_kaf.c → rossini-kaf (glibc): a stand-in for the one answer of Amazon's Java framework that powerd needs, for
 * the CyberSlate with Amazon's UI not running (docs/plan-our-side-only.md, 2026-11-28).
 *
 * powerd asks the framework's LIPC publisher com.lab126.kaf for its int property frameworkStarted at every press of
 * the power button (kdb KAF_NAME, KAF_FRAMEWORK_STARTED); with no framework the question fails and powerd says
 * "Splash screen is on. Ignoring power button" (NOTES 2026-11-11). This program owns that name while the framework
 * doesn't run and answers frameworkStarted 1, delayFrameworkStart 0 (as FrameworkPropertyHandler.java exports them),
 * so powerd's own button, screensaver, suspend and wake can go on as they do with Amazon's UI. It sends no events
 * (nothing else is told the framework started) and answers nothing else.
 *
 * It must never hold the name when Amazon's framework starts: it leaves as soon as `initctl status lab126_gui` or
 * `… framework` is anything but stop/waiting (checked every second), and on TERM/INT. It refuses to start if the name
 * is taken (the framework runs) or either job isn't stopped.
 *
 *   rossini-kaf        runs until then; lines on stderr ("kaf: …")
 * liblipc is Amazon's (dlopen, as audio_shared.h does): no headers of theirs. No stdio data symbols (dprintf).
 */
#include <dlfcn.h>
#include <signal.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

typedef void LIPC;
typedef int LIPCcode;   /* 0: LIPC_OK */
typedef LIPCcode (*PropCb)(LIPC *lipc, const char *property, void *value, void *data);

static LIPCcode get_started(LIPC *l, const char *p, void *value, void *data) {
	(void)l, (void)p, (void)data;
	*(int *)value = 1;
	return 0;
}
static LIPCcode get_delay(LIPC *l, const char *p, void *value, void *data) {
	(void)l, (void)p, (void)data;
	*(int *)value = 0;
	return 0;
}

static volatile sig_atomic_t stop;
static void on_sig(int s) { (void)s; stop = 1; }

/* lab126_gui and framework both stop/waiting: Amazon's UI isn't running or starting */
static int amazon_down(void) {
	static const char *const JOBS[] = {"lab126_gui", "framework"};
	for (int i = 0; i < 2; i++) {
		char cmd[64], out[128] = "";
		snprintf(cmd, sizeof(cmd), "initctl status %s 2>/dev/null", JOBS[i]);
		FILE *f = popen(cmd, "r");
		if (!f) return 0;
		size_t n = fread(out, 1, sizeof(out) - 1, f);
		out[n] = 0;
		pclose(f);
		if (!strstr(out, "stop/waiting")) return 0;
	}
	return 1;
}

int main(void) {
	void *h = dlopen("liblipc.so.1", RTLD_LAZY);
	if (!h) h = dlopen("/usr/lib/liblipc.so", RTLD_LAZY);
	if (!h) { dprintf(2, "kaf: no liblipc\n"); return 1; }
	LIPC *(*l_open)(const char *);
	void (*l_close)(LIPC *);
	LIPCcode (*l_reg_int)(LIPC *, const char *, PropCb, PropCb, void *);
	*(void **)&l_open = dlsym(h, "LipcOpen");
	*(void **)&l_close = dlsym(h, "LipcClose");
	*(void **)&l_reg_int = dlsym(h, "LipcRegisterIntProperty");
	if (!l_open || !l_close || !l_reg_int) { dprintf(2, "kaf: liblipc lacks LipcOpen/LipcRegisterIntProperty\n"); return 1; }
	if (!amazon_down()) { dprintf(2, "kaf: Amazon's UI runs (lab126_gui or framework not stopped): not started\n"); return 1; }
	LIPC *l = l_open("com.lab126.kaf");
	if (!l) { dprintf(2, "kaf: com.lab126.kaf is taken (the framework?): not started\n"); return 1; }
	if (l_reg_int(l, "frameworkStarted", get_started, NULL, NULL) || l_reg_int(l, "delayFrameworkStart", get_delay, NULL, NULL)) {
		dprintf(2, "kaf: couldn't register the properties\n");
		l_close(l);
		return 1;
	}
	signal(SIGTERM, on_sig);
	signal(SIGINT, on_sig);
	dprintf(2, "kaf: com.lab126.kaf frameworkStarted=1 (pid %d)\n", (int)getpid());
	while (!stop) {
		sleep(1);
		if (!amazon_down()) { dprintf(2, "kaf: Amazon's UI is starting: the name let go\n"); break; }
	}
	l_close(l);
	dprintf(2, "kaf: ended\n");
	return 0;
}
