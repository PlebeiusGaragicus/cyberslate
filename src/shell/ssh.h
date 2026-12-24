/*
 * ssh.h — SSH as the system reads it (ssh.c; whether it runs, and its script: awake.c).
 */
#ifndef CYBERSLATE_SSH_H
#define CYBERSLATE_SSH_H

extern const char *ssh_script, *ssh_keys_file, *ssh_dropbear;
extern const char *ssh_name;        /* the slate's .local name, for a computer's ssh command */
extern const char *ssh_stay_file;   /* Stay on's file (NULL: no such switch) */
extern const char *ssh_wake_file;   /* Back on after sleep's file (NULL: no such switch) */
int ssh_stay_on(void), ssh_wake_on(void);
void ssh_stay_set(int on), ssh_wake_set(int on);
int ssh_is_running(void);           /* 1: its pid file holds a live pid */
const char *ssh_ctl_script(void);   /* ssh_script, or /opt/cyberslate/kobo-ssh.sh */
#endif
