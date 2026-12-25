/*
 * helper.h — line-oriented child helper process with non-blocking stdin/stdout pipes
 * (used by cyberslate-tts, cyberslate-play, cyberslate-bitchat, Python apps, upload servers, etc.).
 *
 *   static Helper h = HELPER_INIT;                            (a zero-initialised Helper in a static struct also works)
 *   if (!helper_running(&h)) helper_start(&h, argv, env);     env: "NAME", "VALUE", …, NULL (set in the child) or NULL
 *   helper_sendf(&h, "seek %d", ms);                          a line; never blocks (what its pipe can't take waits here)
 *   if (helper_poll(&h, on_line) < 0) …it ended…;             ON_LINE(l) per whole line; -1 once, when the program has
 *                                                             ended (it is closed here)
 *   helper_watch(&h, my_poll);                                the loop calls MY_POLL (which calls helper_poll) as soon
 *                                                             as its pipe is readable, so lines don't wait for a tick
 *                                                             or stall while another screen is in front. Once per Helper;
 *                                                             a tick may poll too
 *   helper_stop(&h);                                          SIGTERM, ≤ HELPER_STOP_MS, SIGKILL
 *
 * ON_LINE may stop or restart the helper. A line longer than the buffer is dropped whole (not its tail read as a new
 * line). helper_running asks the kernel (waitpid), never kill(pid, 0): a pid that ended may be another process's.
 */
#ifndef CYBERSLATE_HELPER_H
#define CYBERSLATE_HELPER_H
#include <stddef.h>
#include <sys/types.h>

typedef struct Helper {
	pid_t pid;
	int wfd, rfd;        /* our ends of its stdin and stdout; -1: none */
	char *out;           /* lines its pipe hasn't taken yet */
	size_t nout;
	size_t have;
	int skip;            /* inside a line too long for buf: dropped to its end */
	unsigned gen;        /* counts starts and stops: poll sees a change made by ON_LINE */
	size_t line_max;     /* a line may be this long (0: buf's 16 KB): past buf, read into BIG, grown as needed */
	char *big;
	size_t bigcap;
	char buf[16384];
} Helper;
#define HELPER_INIT {.pid = 0, .wfd = -1, .rfd = -1}

int helper_running(Helper *h);   /* started and not ended */
int helper_start(Helper *h, char *const argv[], const char *const env[]);   /* 1 = started (stopped first if it ran) */
void helper_send(Helper *h, const char *s, size_t n);   /* N bytes of whole lines ('\n' ended) */
int helper_flush(Helper *h, int timeout_ms);   /* what its pipe hasn't taken yet, waited for ≤ TIMEOUT_MS: 1 = all gone */
void helper_sendf(Helper *h, const char *fmt, ...) __attribute__((format(printf, 2, 3)));   /* one line ≤ 8 KB; '\n' added */
int helper_poll(Helper *h, void (*on_line)(char *l));
void helper_stop(Helper *h);      /* the pipes closed, then stop_child */
void helper_release(Helper *h);   /* the pipes closed, the program left to end by itself (jobs_reap takes it) */
void helper_watch(Helper *h, void (*poll)(void));   /* (see above; ≤ HELPERS_WATCHED Helpers; cleared on stop/EOF) */
#define HELPERS_WATCHED 64   /* (the voice, the player, …, the Python apps, their WebSockets) */
int helpers_fds(int *fds, int max);   /* (the loop) the watched helpers' open pipes */
int helpers_ready(int fd);            /* (the loop) FD has something: its owner's poll; 0 if FD isn't a helper's */
#endif
