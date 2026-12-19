/*
 * jail.h — filesystem and privilege isolation for Python apps, plus safe path opening by root.
 * /mnt/us is a FUSE filesystem that ignores file ownership, so a merely unprivileged process can still read and write
 * all of it (including other apps' data and binaries run by root). Each app process therefore gets a mount namespace
 * of its own whose root is an empty tmpfs holding only what it is given:
 *
 *   JailPath p[] = {{"/mnt/us/cyberslate/py", 0}, {"/mnt/us/cyberslate/pyapps/tally", 0}, {"/mnt/us/cyberslate/tally", 1}};
 *   jail_enter(p, 3);            this process, from here on (root, Linux; elsewhere nothing happens, 0)
 *   priv_drop_to(uid, gid);      permanently drops root (jail_uid(ID): a distinct uid per app, so no app signals or
 *                                traces another)
 *   int fd = jail_fd(p, 3);      the same namespace made in a child that ends: its fd, for setns (the warm Python's
 *                                forks join it and then drop)
 *
 * In the jail: /lib (glibc, read-only), /dev/null zero urandom random, an empty /tmp (2 MB), and the paths given, at
 * their own names (0 read-only, 1 writable; a parent before what is in it). No /proc, /etc, /bin, /var, /sys; nothing
 * else of /mnt/us or /mnt/base-us; nothing setuid counts. JAIL_DNS adds /etc/resolv.conf and /etc/hosts (a helper
 * that connects by name).
 *
 * Root, and helpers outside a jail, never follow a path an app wrote: open_beneath walks it from the app's data
 * folder a component at a time, no symlink and no "..", so what opens is in that folder whatever the app planted.
 */
#ifndef CYBERSLATE_JAIL_H
#define CYBERSLATE_JAIL_H
#include <stddef.h>
#include <sys/types.h>

typedef struct { const char *path; int rw; } JailPath;
#define JAIL_DNS 1
int jail_enter_with(const JailPath *p, int n, int flags);   /* 0: in it (or not root, or not Linux); -1: failed, errno */
static inline int jail_enter(const JailPath *p, int n) { return jail_enter_with(p, n, 0); }
int jail_has_setns(void);                       /* 1: kernel implements setns() (CONFIG_NAMESPACES); 0: ENOSYS */
int jail_fd(const JailPath *p, int n);          /* an fd of such a namespace (/proc/PID/ns/mnt's); -1: none */
int priv_drop_to(uid_t uid, gid_t gid);         /* 0: done, no way back (or never root); -1: still root, don't go on */
int priv_drop_net_to(uid_t uid, gid_t gid);     /* like priv_drop_to, keeping AID_INET (3003) on Linux for paranoid-net kernels */
uid_t jail_uid(const char *id);                 /* app ID's uid (and gid): 100000–899999, the same every time */
int caps_keep(unsigned long long mask);         /* (root, Linux) only these capabilities from here on, exec too; 0 ok */
#define JAIL_CAPS_ZYGOTE ((1ULL << 21) | (1ULL << 18) | (1ULL << 7) | (1ULL << 6) | (1ULL << 5))   /* SYS_ADMIN and
	SYS_CHROOT (setns), SETUID, SETGID (the drop), KILL (its apps, at its end) */

/* PATH must be ROOT/… : the fd of its last folder (walked with no symlink followed, no "." or ".."), its last name in
 * NAME; -1 (errno EACCES: not beneath ROOT) */
int beneath_dir(const char *root, const char *path, char *name, size_t n);
int open_beneath(const char *root, const char *path, int flags, mode_t mode);   /* open(2) that way (O_NOFOLLOW added) */
long read_beneath(const char *root, const char *path, char *buf, size_t n);     /* a regular file's text, NUL-terminated:
										    its length; -1 */
int write_beneath(const char *root, const char *path, const void *data, size_t n);   /* whole (a .tmp renamed); 0 ok */
#endif
