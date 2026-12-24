/*
 * ssh.c — SSH as the system reads it: where its script and files are, and whether it is to stay on.
 *
 * ssh_script, ssh_keys_file and ssh_name are set by shell.c, ssh_stay_file by cyberslate.c (config/ssh-stay-on).
 * ssh_dropbear is a Kindle's.
 * Stay on: the file is there. SSH never stops by itself, every wake starts it, and awake.c keeps the slate awake for a
 * login and takes the file away after a day without one.
 * Back on after sleep: the file is there. sleepscreen.c starts the script on every wake with KSSH_IDLE=600, so SSH
 * stops after 10 minutes with no login. ssh_wake_file NULL: no such switch.
 */
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "cyberslate.h"
#include "ssh.h"

const char *ssh_script, *ssh_keys_file, *ssh_dropbear, *ssh_name;
const char *ssh_stay_file, *ssh_wake_file;

static int flag_on(const char *path) { return path && access(path, F_OK) == 0; }
static void flag_set(const char *path, int on, const char *says) {   /* the file made, its folder too, or gone */
	if (!on) { unlink(path); return; }
	char dir[600];
	snprintf(dir, sizeof(dir), "%s", path);
	char *sl = strrchr(dir, '/');
	if (sl && sl > dir) { *sl = 0; mkdir(dir, 0755); }
	FILE *f = fopen(path, "w");
	if (f) fputs(says, f), fclose(f);
}
int ssh_stay_on(void) { return flag_on(ssh_stay_file); }
void ssh_stay_set(int on) {
	flag_set(ssh_stay_file, on, "SSH stays on (the SSH app's Stay on: development)\n");
	logm("ssh: stay on: %s%s", on ? "on" : "off", ssh_stay_on() == on ? "" : " (failed)");
}
int ssh_wake_on(void) { return flag_on(ssh_wake_file); }
void ssh_wake_set(int on) {
	flag_set(ssh_wake_file, on, "SSH starts at every wake (the SSH app)\n");
	logm("ssh: back on after sleep: %s%s", on ? "on" : "off", ssh_wake_on() == on ? "" : " (failed)");
}
