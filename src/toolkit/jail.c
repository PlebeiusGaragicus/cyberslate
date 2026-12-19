/*
 * jail.c — a Python app's mount namespace, its uid, and paths an app names opened beneath its folder (jail.h).
 *
 * The namespace (Linux, root): unshare(CLONE_NEWNS), every mount private, a tmpfs at /var/run/cyberslate/jail as the new
 * root, the paths given bound into it at their own names (a bind, then remounted read-only or not, nosuid, nodev),
 * pivot_root, the old root detached. The Kindle's kernel (4.9.77) has no Landlock and no overlayfs; it has
 * namespaces. Nothing here names an app.
 */
#define _GNU_SOURCE
#include "jail.h"

#include <errno.h>
#include <fcntl.h>
#include <grp.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#ifdef __linux__
#include <linux/capability.h>
#include <sched.h>
#include <sys/mount.h>
#include <sys/prctl.h>
#include <sys/syscall.h>
#endif

/* ---- beneath ---------------------------------------------------------------------------------------------------- */
int beneath_dir(const char *root, const char *path, char *name, size_t n) {
	size_t rl = strlen(root);
	while (rl > 1 && root[rl - 1] == '/') rl--;
	if (strncmp(path, root, rl) || path[rl] != '/') { errno = EACCES; return -1; }
	char r[1024];
	if (rl >= sizeof(r)) { errno = ENAMETOOLONG; return -1; }
	memcpy(r, root, rl), r[rl] = 0;
	int fd = open(r, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
	if (fd < 0) return -1;
	const char *s = path + rl;
	for (;;) {
		while (*s == '/') s++;
		size_t l = strcspn(s, "/");
		if (!l || l >= n || (l == 1 && s[0] == '.') || (l == 2 && s[0] == '.' && s[1] == '.')) {
			close(fd);
			errno = EACCES;
			return -1;
		}
		memcpy(name, s, l), name[l] = 0;
		const char *e = s + l;
		while (*e == '/') e++;
		if (!*e) return fd;
		int d = openat(fd, name, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
		int er = errno;
		close(fd);
		if (d < 0) { errno = er; return -1; }
		fd = d, s = e;
	}
}
int open_beneath(const char *root, const char *path, int flags, mode_t mode) {
	char nm[256];
	int d = beneath_dir(root, path, nm, sizeof(nm));
	if (d < 0) return -1;
	int fd = openat(d, nm, flags | O_NOFOLLOW | O_CLOEXEC, mode), er = errno;
	close(d);
	errno = er;
	return fd;
}
long read_beneath(const char *root, const char *path, char *buf, size_t n) {
	if (!n) return -1;
	buf[0] = 0;
	int fd = open_beneath(root, path, O_RDONLY | O_NONBLOCK, 0);   /* (O_NONBLOCK: a FIFO planted there doesn't hold us) */
	if (fd < 0) return -1;
	struct stat st;
	if (fstat(fd, &st) || !S_ISREG(st.st_mode)) { close(fd); errno = EACCES; return -1; }
	size_t k = 0;
	ssize_t r;
	while (k < n - 1 && (r = read(fd, buf + k, n - 1 - k)) > 0) k += (size_t)r;
	close(fd);
	buf[k] = 0;
	return (long)k;
}
int write_beneath(const char *root, const char *path, const void *data, size_t n) {
	char nm[256], tmp[300];
	int d = beneath_dir(root, path, nm, sizeof(nm));
	if (d < 0) return -1;
	snprintf(tmp, sizeof(tmp), ".%.200s.%d.tmp", nm, (int)getpid());
	unlinkat(d, tmp, 0);
	int fd = openat(d, tmp, O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0644), ok = fd >= 0;
	const char *b = data;
	for (size_t k = 0; ok && k < n;) {
		ssize_t w = write(fd, b + k, n - k);
		if (w <= 0) ok = 0;
		else k += (size_t)w;
	}
	if (fd >= 0 && close(fd)) ok = 0;
	if (ok && renameat(d, tmp, d, nm)) ok = 0;
	if (!ok) unlinkat(d, tmp, 0);
	close(d);
	return ok ? 0 : -1;
}

/* ---- the uid ---------------------------------------------------------------------------------------------------- */
uid_t jail_uid(const char *id) {
	unsigned h = 2166136261u;
	for (; *id; id++) h = (h ^ (unsigned char)*id) * 16777619u;
	return (uid_t)(100000 + h % 800000);
}
static int priv_drop_impl(uid_t uid, gid_t gid, int allow_inet) {
	if (getuid() != 0 && geteuid() != 0) return 0;
	if (uid == 0 || gid == 0) return -1;
#ifdef __linux__
	gid_t inet = 3003;   /* Android AID_INET: required for AF_INET sockets on CONFIG_ANDROID_PARANOID_NETWORK kernels */
	if (allow_inet) {
		if (setgroups(1, &inet) && setgroups(0, NULL)) return -1;
	} else if (setgroups(0, NULL)) return -1;
#else
	(void)allow_inet;
	if (setgroups(0, NULL)) return -1;
#endif
	if (setgid(gid) || setuid(uid)) return -1;
	if (setuid(0) == 0 || geteuid() == 0) return -1;   /* (no way back) */
#ifdef __linux__
	prctl(PR_SET_NO_NEW_PRIVS, 1, 0, 0, 0);
	prctl(PR_SET_DUMPABLE, 0, 0, 0, 0);
#endif
	return 0;
}
int priv_drop_to(uid_t uid, gid_t gid) { return priv_drop_impl(uid, gid, 0); }
int priv_drop_net_to(uid_t uid, gid_t gid) { return priv_drop_impl(uid, gid, 1); }

/* ---- the namespace ---------------------------------------------------------------------------------------------- */
#ifdef __linux__
#define JROOT "/var/run/cyberslate/jail"
static int mkpath(const char *p, int dir) {   /* P's folders made (and P itself: a folder, or an empty file) */
	char b[1200];
	struct stat st;
	if (strlen(p) >= sizeof(b)) return -1;
	strcpy(b, p);
	for (char *s = b + 1; *s; s++)
		if (*s == '/') {
			*s = 0;
			if (stat(b, &st) && mkdir(b, 0755) && errno != EEXIST) return -1;
			*s = '/';
		}
	if (!stat(b, &st)) return 0;
	if (dir) return mkdir(b, 0755) && errno != EEXIST ? -1 : 0;
	int fd = open(b, O_WRONLY | O_CREAT, 0644);
	if (fd < 0) return -1;
	close(fd);
	return 0;
}
static int bind_at(const char *src, const char *at, int rw, int dev) {   /* SRC at JROOT/AT; not there: nothing, 0 */
	char dst[1200];
	struct stat st;
	if (stat(src, &st)) return 0;
	if (snprintf(dst, sizeof(dst), JROOT "%s", at) >= (int)sizeof(dst)) return -1;
	if (mkpath(dst, S_ISDIR(st.st_mode))) return -1;
	if (mount(src, dst, NULL, MS_BIND, NULL)) return -1;
	return mount(NULL, dst, NULL, MS_BIND | MS_REMOUNT | MS_NOSUID | (dev ? 0 : MS_NODEV) | (rw ? 0 : MS_RDONLY), NULL);
}
int jail_enter_with(const JailPath *p, int n, int flags) {
	if (geteuid() != 0) return 0;
	mkdir("/var/run/cyberslate", 0755);
	mkdir(JROOT, 0700);
	if (unshare(CLONE_NEWNS)) return -1;
	if (mount(NULL, "/", NULL, MS_REC | MS_PRIVATE, NULL)) return -1;
	if (mount("jail", JROOT, "tmpfs", MS_NOSUID | MS_NODEV, "mode=755,size=256k")) return -1;
	if (mkdir(JROOT "/tmp", 01777) || mount("tmp", JROOT "/tmp", "tmpfs", MS_NOSUID | MS_NODEV | MS_NOEXEC, "mode=1777,size=16m"))
		return -1;
	if (bind_at("/lib", "/lib", 0, 0)) return -1;
	static const char *const DEV[] = {"/dev/null", "/dev/zero", "/dev/urandom", "/dev/random"};
	for (size_t i = 0; i < sizeof(DEV) / sizeof(DEV[0]); i++)
		if (bind_at(DEV[i], DEV[i], 1, 1)) return -1;
	if (flags & JAIL_DNS) {
		char real[1024];
		if (realpath("/etc/resolv.conf", real) && bind_at(real, "/etc/resolv.conf", 0, 0)) return -1;
		if (bind_at("/etc/hosts", "/etc/hosts", 0, 0)) return -1;
	}
	for (int i = 0; i < n; i++)
		if (p[i].path && p[i].path[0] == '/' && bind_at(p[i].path, p[i].path, p[i].rw, 0)) return -1;
	if (mkdir(JROOT "/.old", 0700)) return -1;
	if (mount(NULL, JROOT, NULL, MS_REMOUNT | MS_RDONLY | MS_NOSUID | MS_NODEV, "mode=755,size=256k")) return -1;
	if (chdir(JROOT) || syscall(SYS_pivot_root, ".", ".old") || chroot(".") || chdir("/")) return -1;
	if (umount2("/.old", MNT_DETACH)) return -1;
	return 0;
}
int jail_has_setns(void) {
	static int cached = -1;
	if (cached < 0) {
		int fd = open("/proc/self/ns/mnt", O_RDONLY | O_CLOEXEC);
		if (fd < 0) cached = 0;
		else {
			cached = !(syscall(SYS_setns, fd, CLONE_NEWNS) < 0 && errno == ENOSYS);
			close(fd);
		}
	}
	return cached;
}
int jail_fd(const JailPath *p, int n) {
	if (geteuid() != 0) return -1;
	if (!jail_has_setns()) { errno = ENOSYS; return -1; }
	int a[2], b[2];
	if (pipe(a)) return -1;
	if (pipe(b)) { close(a[0]), close(a[1]); return -1; }
	pid_t c = fork();
	if (c < 0) { close(a[0]), close(a[1]), close(b[0]), close(b[1]); return -1; }
	if (c == 0) {   /* (the namespace lives while this child does, then while its fd is open) */
		char ch = jail_enter(p, n) ? 'n' : 'y';
		close(a[0]), close(b[1]);
		if (write(a[1], &ch, 1) == 1 && read(b[0], &ch, 1) < 0) {}
		_exit(0);
	}
	close(a[1]), close(b[0]);
	char ok = 0, q[64];
	int fd = -1;
	while (read(a[0], &ok, 1) < 0 && errno == EINTR) {}
	if (ok == 'y') snprintf(q, sizeof(q), "/proc/%d/ns/mnt", (int)c), fd = open(q, O_RDONLY | O_CLOEXEC);
	close(b[1]), close(a[0]);
	while (waitpid(c, NULL, 0) < 0 && errno == EINTR) {}
	return fd;
}
int caps_keep(unsigned long long mask) {
	if (geteuid() != 0) return 0;
	for (int c = 0; c < 64; c++)
		if (!(mask >> c & 1) && prctl(PR_CAPBSET_DROP, c, 0, 0, 0) && errno != EINVAL) return -1;   /* (EINVAL: past the last) */
	struct __user_cap_header_struct h = {_LINUX_CAPABILITY_VERSION_3, 0};
	struct __user_cap_data_struct d[2] = {{(unsigned)mask, (unsigned)mask, 0}, {(unsigned)(mask >> 32), (unsigned)(mask >> 32), 0}};
	return (int)syscall(SYS_capset, &h, d);
}
#else
int jail_enter_with(const JailPath *p, int n, int flags) { (void)p, (void)n, (void)flags; return 0; }
int jail_has_setns(void) { return 1; }
int jail_fd(const JailPath *p, int n) { (void)p, (void)n; return -1; }
int caps_keep(unsigned long long mask) { (void)mask; return 0; }
#endif
