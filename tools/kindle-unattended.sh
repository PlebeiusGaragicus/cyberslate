#!/bin/sh
# kindle-unattended.sh — a device check that must SLEEP the Kindle Basic (which cuts SSH) and get it back with
# nobody there (2026-11-20, docs/plan-power.md step 3: "a detached script turns it on, logs what the radios did, and
# turns it off and SSH on again"). NOT YET RUN ON THE KINDLE (2026-11-21): written and tried only against a simulated
# device on the Mac; its first real run is to be watched. What it rests on: recon/power-probe-basic-2026-11-20.txt.
#
#   tools/kindle-unattended.sh [HOST] [--sleep-in S] [--wake N] [--observe S] [--start 'CMD'] [--end 'CMD']
#                              [--alarm-stay S] [--every S] [--deadline S] [--wait] [--force-audio]
#   tools/kindle-unattended.sh [HOST] --status | --log | --stop
#
# HOST: cyberslate.local (the default; only the Kindle Basic 2024 is accepted). Run on the Mac. It writes one ash script
# to the Kindle's /tmp (tmpfs) and starts it DETACHED (setsid: it outlives the SSH session and SSH itself). That script:
#   - logs to /mnt/us/rossini/logs/unattended.txt (every line: time, the run's name);
#   - runs --start's command at once (a mode on) and --end's at the end (the mode off), each ≤ 120 s (then killed),
#     output logged;
#   - --sleep-in S: S seconds after the start it asks the Kindle to sleep with the command our app's every Sleep ends
#     in (lockscreen.c player_sleep_kindle: SSH stopped with KSSH_SLEEP=1, powerd's preventScreenSaver 0, powerButton
#     1). Never while sound plays (the players' CPU ticks; --force-audio: even then). Without --sleep-in it waits for
#     the Kindle to be put to sleep by something else (the test's own subject, a hand). A line in logs/apps.txt
#     ("unattended: …") says the sleep, and later the wake, were this tool's;
#   - --wake N (default 90, at least 60): writes powerd's rtcWakeup N on EVERY readyToSuspend tick (powerd keeps only a
#     write of the last ~5 s: CLAUDE.md), so the RTC wakes the Kindle N seconds after it suspends. An alarm's wake
#     leaves powerd in screenSaver (no outOfScreenSaver, wifid stays suspended, powerd suspends again ~60–85 s later:
#     sleepscreen.c), so the script then wakes it for real, --alarm-stay seconds after the alarm (default 2; longer to
#     watch what an alarm's wake does by itself, a sleep screen's sync: ≤ 50): `lipc-set-prop com.lab126.powerd
#     wakeUp 1` (the device tests of 2026-11-08 and 11-12 woke it so: notes/). That wake is a wake like the button's:
#     power 0 in our app, the radios back as the sleep found them, SSH started by the watcher (kssh.resume or Stay on:
#     sleepscreen.c ssh_on_wake). With the Today sleep screen and Updates while asleep on, sleepscreen.c writes its
#     own rtcWakeup (the next slot) on the same ticks: ours is then written again 0.3 s after each tick, to be the
#     last (NOT proven which of two writers powerd keeps: the run's "wakeupFromSuspend N" must be about --wake);
#   - the lock: a wake left alone sleeps the Kindle again after 10 s (lockscreen.c LOCK_IDLE_MS). A wake this script
#     made is unlocked by a slide written into the app's input FIFO (/tmp/rossini-input.PID, as tools/kdrive.py; done
#     so on 2026-11-12). Only the slide lock: with Unlock set to Pattern or PIN this tool refuses to start (it could
#     not bring the Kindle back). A wake by the button is the user's: nothing is slid;
#   - samples every --every seconds (default 5) while awake and logs each change: powerd's state and hold, Wi-Fi
#     (wirelessEnable/cmState, wlan0's operstate, the address), Bluetooth (btfd BTstate 0 off · 1 on · 2 connected),
#     SSH; powerd's events as they come; and at the end the new lines of logs/apps.txt, logs/sleep.txt, sshd/ssh.txt;
#   - --observe S (default 20): how long it watches after the wake before it ends;
#   - AT THE END, ALWAYS (the end of the run, --stop, a signal, --deadline's seconds on the wall clock, default
#     sleep-in + wake + observe + 210, and a watchdog 60 s later if the loop itself hangs): no more alarms, --end's
#     command (whenever one was given), the Kindle awake (wakeUp 1 + the slide if it isn't), Wi-Fi and Bluetooth on again if they were on at the
#     start, SSH running again if it was (waiting for the wake's own start first; else `sshd.sh start`, with
#     KSSH_IDLE=600 unless Stay on), checked again 12 s later and done once more if the Kindle fell asleep meanwhile.
# Safe to leave: everything of it is in /tmp and RAM (gone at a restart, nothing at boot), one run at a time, it ends
# by itself. What a restart in the middle leaves: whatever --start's command set (that mode's own persistence).
# NOT covered: the time suspended doesn't run the script, so if the RTC never fires the deadline is only seen at the
# next wake (the button); the lock's pattern/PIN; the Oasis and the PW4 (refused).
#
# --wait: stay on the Mac until the run says done and SSH answers again (≤ deadline + 120 s), then print the run's
# log lines; exit 0 done, 1 not back. --status: is one running, the log's tail. --log: the last run's lines.
# --stop: end the running one now (its end as above).
# Exit: 0 started (or done, with --wait), 1 refused or failed, 2 usage.

ROOT=$(cd "$(dirname "$0")/.." && pwd)
HOST=cyberslate.local
WAKE=90 SLEEP_IN= OBSERVE=20 EVERY=5 DEADLINE= START= END= WAIT= FORCE_AUDIO=0 STAY=2 ACT=run
usage() { sed -n '5,7p' "$0" | sed 's/^# \{0,3\}//' >&2; exit 2; }
num() { case "$1" in ''|*[!0-9]*) echo "kindle-unattended: $2 wants a number of seconds" >&2; exit 2 ;; esac; }
while [ $# -gt 0 ]; do
	case "$1" in
	--wake) num "$2" --wake; WAKE=$2; shift ;;
	--sleep-in) num "$2" --sleep-in; SLEEP_IN=$2; shift ;;
	--observe) num "$2" --observe; OBSERVE=$2; shift ;;
	--alarm-stay) num "$2" --alarm-stay; STAY=$2; shift ;;
	--every) num "$2" --every; EVERY=$2; shift ;;
	--deadline) num "$2" --deadline; DEADLINE=$2; shift ;;
	--start) START=$2; shift ;;
	--end) END=$2; shift ;;
	--wait) WAIT=1 ;;
	--force-audio) FORCE_AUDIO=1 ;;
	--status|--log|--stop) ACT=${1#--} ;;
	-*) usage ;;
	*) HOST=$1 ;;
	esac
	shift
done
[ "$WAKE" -ge 60 ] || { echo "kindle-unattended: --wake is at least 60 (sleepscreen.c's own floor for rtcWakeup)" >&2; exit 2; }
[ "$EVERY" -ge 1 ] || EVERY=1
[ "$STAY" -ge 2 ] || STAY=2
[ "$STAY" -le 50 ] || { echo "kindle-unattended: --alarm-stay is at most 50 (powerd suspends again ~60 s after an alarm's wake)" >&2; exit 2; }
[ -n "$DEADLINE" ] || DEADLINE=$((${SLEEP_IN:-120} + WAKE + STAY + OBSERVE + 210))
K() { "$ROOT/tools/kssh" "$HOST" "$@"; }
RLOG=/mnt/us/rossini/logs/unattended.txt

case "$ACT" in
status)
	K "p=\$(cat /tmp/kindle-unattended.pid 2>/dev/null); if [ -n \"\$p\" ] && kill -0 \"\$p\" 2>/dev/null; then echo \"running (pid \$p)\"; else echo 'not running'; fi; tail -n 25 $RLOG 2>/dev/null"
	exit $? ;;
log)
	K "r=\$(grep -o '^[0-9-]* [0-9:]* [0-9]*-[0-9]* === start' $RLOG 2>/dev/null | tail -n 1 | cut -d' ' -f3); [ -n \"\$r\" ] && grep \" \$r \" $RLOG"
	exit $? ;;
stop)
	K "p=\$(cat /tmp/kindle-unattended.pid 2>/dev/null); if [ -n \"\$p\" ] && kill -TERM \"\$p\" 2>/dev/null; then echo \"asked pid \$p to end (it puts things back: see --status)\"; else echo 'not running'; fi"
	exit $? ;;
esac

# what the Kindle is, and whether a run may start (one SSH call)
PRE=$(K 'echo "usid $(cut -c1-4 /proc/usid 2>/dev/null) $(grep -c MT8110 /proc/cpuinfo)"
p=$(cat /tmp/kindle-unattended.pid 2>/dev/null); [ -n "$p" ] && kill -0 "$p" 2>/dev/null && echo "running $p"
echo "lock $(sed -n "s/^lock=//p" /mnt/us/rossini/config/startup.conf 2>/dev/null | head -n 1)"
t() { s=0; for q in $(pidof rossini-play rossini-tts rossini-noise 2>/dev/null); do set -- $(sed "s/.*) //" /proc/$q/stat 2>/dev/null); s=$((s + ${12:-0} + ${13:-0})); done; echo $s; }
a=$(t); sleep 2; b=$(t); echo "audio $((b - a))"
echo "powerd $(lipc-get-prop com.lab126.powerd state 2>/dev/null)"') ||
	{ echo "kindle-unattended: $HOST doesn't answer over SSH" >&2; exit 1; }
echo "$PRE" | grep -q '^usid G6G3 [1-9]' || { echo "kindle-unattended: $HOST isn't the Kindle Basic 2024: refused" >&2; exit 1; }
if echo "$PRE" | grep -q '^running '; then echo "kindle-unattended: a run is going on the Kindle ($(echo "$PRE" | sed -n 's/^running /pid /p')): --status, --stop" >&2; exit 1; fi
case "$(echo "$PRE" | sed -n 's/^lock //p')" in
pattern|pin) echo "kindle-unattended: Unlock is a pattern or a PIN: a wake nobody unlocks sleeps again after 10 s, and this can only slide. Refused." >&2; exit 1 ;;
esac
[ "$(echo "$PRE" | sed -n 's/^powerd //p')" = active ] || { echo "kindle-unattended: powerd isn't active: refused" >&2; exit 1; }
AUDIO=$(echo "$PRE" | sed -n 's/^audio //p')
if [ "${AUDIO:-0}" -gt 5 ] && [ "$FORCE_AUDIO" != 1 ]; then
	echo "kindle-unattended: sound is playing on the Kindle (the players used $AUDIO CPU ticks in 2 s): not started (--force-audio)" >&2; exit 1
fi

RUN=$(date +%m%d-%H%M%S)
b64() { printf '%s' "$1" | base64 | tr -d '\n'; }
{
	echo '#!/bin/sh'
	echo "RUN=$RUN WAKE_S=$WAKE SLEEP_IN=$SLEEP_IN OBSERVE_S=$OBSERVE EVERY_S=$EVERY DEADLINE_S=$DEADLINE FORCE_AUDIO=$FORCE_AUDIO STAY_S=$STAY"
	echo "START_B64=$(b64 "$START")"
	echo "END_B64=$(b64 "$END")"
	sed -n '/^#==DEVICE==$/,$p' "$0"
} | K 'cat > /tmp/kindle-unattended.sh && sh -n /tmp/kindle-unattended.sh && { setsid sh /tmp/kindle-unattended.sh < /dev/null > /tmp/kindle-unattended.err 2>&1 & i=0; p=; while [ $i -lt 5 ]; do sleep 1; i=$((i + 1)); p=$(cat /tmp/kindle-unattended.pid 2>/dev/null); [ -n "$p" ] && kill -0 "$p" 2>/dev/null && break; p=; done; [ -n "$p" ]; }' > /dev/null ||
	{ echo "kindle-unattended: not started (see /tmp/kindle-unattended.err on the Kindle)" >&2; exit 1; }
echo "kindle-unattended: run $RUN started on $HOST: wake $WAKE s after it sleeps${SLEEP_IN:+, asked to sleep in $SLEEP_IN s}, ends by itself within $DEADLINE s; log: $RLOG"
[ -n "$WAIT" ] || exit 0

# --wait: until the run's last line is there and SSH answers
T0=$(date +%s); LIMIT=$((DEADLINE + 120)); gone=
while :; do
	sleep 10
	el=$(($(date +%s) - T0))
	if out=$(K "grep -c ' $RUN === done' $RLOG; true" 2>/dev/null); then
		[ -n "$gone" ] && { echo "kindle-unattended: SSH answers again after $el s"; gone=; }
		[ "${out:-0}" -ge 1 ] && break
	else
		[ -z "$gone" ] && { echo "kindle-unattended: SSH is gone at $el s (asleep)"; gone=1; }
	fi
	if [ "$el" -ge "$LIMIT" ]; then
		echo "kindle-unattended: NOT BACK after $el s: the Kindle doesn't answer or the run never said done. It needs the power button." >&2
		exit 1
	fi
done
K "grep ' $RUN ' $RLOG"
exit 0

#==DEVICE==
# (from here on: the script that runs on the Kindle, BusyBox ash; the Mac part above prepends its settings)
LOG=/mnt/us/rossini/logs/unattended.txt
D=/tmp/kindle-unattended.d
PIDF=/tmp/kindle-unattended.pid
P=com.lab126.powerd
SSHD=/mnt/us/sshd/sshd.sh
APPS=/mnt/us/rossini/logs/apps.txt
SLEEPL=/mnt/us/rossini/logs/sleep.txt
SSHL=/mnt/us/sshd/ssh.txt
export PATH=/usr/local/bin:/usr/bin:/bin:/usr/sbin:/sbin

note() { echo "$(date '+%F %T') $RUN $*" >> "$LOG"; }
mark() { echo "$(date '+%F %T') unattended: $* (tools/kindle-unattended.sh, run $RUN)" >> "$APPS"; }   # (the app's log: whose sleep, whose wake)
get() { lipc-get-prop "$1" "$2" 2>/dev/null; }
state() { get $P state; }
ssh_up() { p=$(cat /var/run/kssh.pid 2>/dev/null); [ -n "$p" ] && kill -0 "$p" 2>/dev/null; }
sz() { s=$(wc -c < "$1" 2>/dev/null); echo "${s:-0}"; }
ticks() {   # the players' CPU ticks so far (as tools/deploy-rossini.sh)
	t=0
	for q in $(pidof rossini-play rossini-tts rossini-noise 2>/dev/null); do
		set -- $(sed 's/.*) //' /proc/$q/stat 2>/dev/null)
		t=$((t + ${12:-0} + ${13:-0}))
	done
	echo $t
}
playing() { a=$(ticks); sleep 2; b=$(ticks); [ $((b - a)) -gt 5 ]; }
snap() {
	ip=$(ifconfig wlan0 2>/dev/null | sed -n 's/.*inet addr:\([0-9.]*\).*/\1/p')
	s=0; ssh_up && s=1
	echo "powerd=$(state) hold=$(get $P preventScreenSaver) wifi=$(get com.lab126.cmd wirelessEnable)/$(get com.lab126.wifid cmState) wlan0=$(cat /sys/class/net/wlan0/operstate 2>/dev/null) ip=${ip:--} bt=$(get com.lab126.btfd BTstate) ssh=$s"
}
sample() {   # a line when anything changed
	now_s=$(snap)
	[ "$now_s" = "$last_s" ] || note "state: $now_s"
	last_s=$now_s
}
run_cmd() {   # run_cmd B64 NAME — the caller's command, ≤ 120 s, its output in the log
	echo "$1" | base64 -d > $D/cmd-$2.sh 2>/dev/null
	note "$2 command: $(head -c 300 $D/cmd-$2.sh | tr '\n' ';')"
	sh $D/cmd-$2.sh > $D/cmd-$2.out 2>&1 < /dev/null &
	cp=$!; ci=0
	while kill -0 $cp 2>/dev/null && [ $ci -lt 120 ]; do sleep 1; ci=$((ci + 1)); done
	if kill -0 $cp 2>/dev/null; then kill $cp 2>/dev/null; sleep 1; kill -9 $cp 2>/dev/null; rc="none: killed after 120 s"
	else wait $cp; rc=$?; fi
	sed "s/^/$(date '+%F %T') $RUN   $2| /" $D/cmd-$2.out | head -n 40 >> "$LOG"
	note "$2 command: exit $rc"
}
ask_sleep() {   # the command our app's Sleep runs (lockscreen.c player_sleep_kindle)
	if [ "$FORCE_AUDIO" != 1 ] && playing; then note "sound is playing: the Kindle is NOT asked to sleep"; return 1; fi
	note "asking for sleep as the app's Sleep does (SSH off with KSSH_SLEEP=1, preventScreenSaver 0, powerButton 1)"
	mark "asking the Kindle to sleep"
	if [ "$(get $P preventScreenSaver)" = 1 ]; then
		[ -f /var/run/kssh.pid ] && [ -f $SSHD ] && KSSH_SLEEP=1 sh $SSHD stop > /dev/null 2>&1
		lipc-set-prop $P preventScreenSaver 0 2>> "$LOG"
	fi
	[ "$(state)" = active ] && lipc-set-prop $P powerButton 1 2>> "$LOG"
	return 0
}
slide_if_locked() {   # our own wake: the lock would sleep the Kindle again after 10 s. The slide lock only.
	i=0; lp=
	while [ $i -lt 6 ]; do
		lp=$(cat /tmp/rossini-lock-shown 2>/dev/null)
		[ -n "$lp" ] && kill -0 "$lp" 2>/dev/null && [ -p /tmp/rossini-input.$lp ] && break
		lp=; sleep 1; i=$((i + 1))
	done
	if [ -z "$lp" ]; then note "no lock is showing (none set, or our app isn't up): nothing to slide"; return; fi
	f=/tmp/rossini-input.$lp
	w=$(cut -d, -f1 /sys/class/graphics/fb0/virtual_size 2>/dev/null); w=${w:-1072}
	# (design units, 758 wide: the knob's middle 114,872 → 700,872; lockscreen.c TRACK_*, tools/lock-test.py)
	y=$((872 * w / 758)); x0=$((114 * w / 758)); x1=$((700 * w / 758))
	cs=$(cut -d' ' -f1 /proc/uptime | tr -d .)
	a0=$(sz $APPS)
	echo "$cs down $x0 $y 0 0" > $f; usleep 50000
	k=1
	while [ $k -le 8 ]; do
		echo "$((cs + k)) move $((x0 + (x1 - x0) * k / 8)) $y 0 0" > $f; usleep 30000
		k=$((k + 1))
	done
	echo "$((cs + 9)) up $x1 $y 0 0" > $f
	SLID=1
	sleep 1
	if tail -c +$((a0 + 1)) $APPS 2>/dev/null | grep -q 'lock: unlocked'; then note "the lock: slid open (the app's input FIFO, pid $lp)"
	else note "the lock: a slide was written to pid $lp's FIFO, but apps.txt has no 'lock: unlocked' yet"; fi
}
ensure_awake() {
	st=$(state)
	if [ "$st" != active ]; then
		note "powerd is ${st:-?}: waking the Kindle (wakeUp 1)"
		mark "waking the Kindle (wakeUp 1)"
		WOKE_BY_US=1; SLID=
		lipc-set-prop $P wakeUp 1 2>> "$LOG"
		i=0
		while [ $i -lt 10 ] && [ "$(state)" != active ]; do sleep 1; i=$((i + 1)); done
		note "powerd is $(state) $i s later"
		sleep 2
	fi
	[ -n "$WOKE_BY_US" ] && [ -z "$SLID" ] && slide_if_locked
}
radios_back() {   # on again if they were on at the start (never off)
	sleep 6   # (the app's own putting back at a wake takes up to 8 s: shell.c power 0)
	if [ "$W0" = 1 ] && [ "$(get com.lab126.cmd wirelessEnable)" = 0 ]; then
		note "Wi-Fi was on at the start and is off: on again (wirelessEnable 1)"
		lipc-set-prop com.lab126.cmd wirelessEnable 1 2>> "$LOG"; sleep 3
	fi
	case "$B0" in 1|2)
		if [ "$(get com.lab126.btfd BTstate)" = 0 ]; then
			note "Bluetooth was on at the start and is off: on again (BTenable 1:6)"
			lipc-set-prop com.lab126.btfd BTenable 1:6 2>> "$LOG"
		fi ;;
	esac
}
ensure_ssh() {
	if [ "$SSH0" != 1 ]; then note "SSH wasn't running at the start: left off"; return; fi
	i=0   # (the wake's own start, sleepscreen.c ssh_on_wake → sshd.sh start, takes up to ~25 s: not a second one over it)
	while [ $i -lt 40 ] && ! ssh_up && ps -o args 2>/dev/null | grep -q '[s]shd.sh start'; do sleep 1; i=$((i + 1)); done
	if ssh_up; then note "SSH is running (the wake started it)"; return; fi
	note "SSH isn't running: starting it (sshd.sh start$([ -f /mnt/us/sshd/stay-on ] || echo ', KSSH_IDLE=600'))"
	if [ -f /mnt/us/sshd/stay-on ]; then sh $SSHD start > /dev/null 2>&1
	else KSSH_IDLE=600 sh $SSHD start > /dev/null 2>&1; fi
	if ssh_up; then note "SSH is running"; else note "SSH did NOT start (see $SSHL)"; fi
}
tails() {   # the new lines of the logs that changed
	for pair in "apps:$APPS:$A0" "sleep:$SLEEPL:$S0" "ssh:$SSHL:$H0"; do
		n=${pair%%:*}; r=${pair#*:}; f=${r%%:*}; o=${r#*:}
		[ "$(sz "$f")" -gt "$o" ] || continue
		tail -c +$((o + 1)) "$f" 2>/dev/null | tail -n 120 | cut -c1-220 | sed "s/^/$(date '+%F %T') $RUN   $n| /" >> "$LOG"
	done
}
finish() {   # finish WHY — always: no more alarms, the end command, awake, the radios and SSH back
	[ -n "$FIN" ] && return
	FIN=1
	trap '' TERM INT HUP
	note "ending: $1"
	: > $D/rtc-done
	[ -n "$LW" ] && kill $LW 2>/dev/null
	[ -n "$RD" ] && kill $RD 2>/dev/null
	[ -n "$END_B64" ] && run_cmd "$END_B64" end
	n=0
	while :; do
		ensure_awake
		radios_back
		ensure_ssh
		sleep 12
		st=$(state)
		if [ "$st" = active ] && { [ "$SSH0" != 1 ] || ssh_up; }; then note "12 s later: awake${SSH0:+, SSH $(ssh_up && echo running || echo off)}"; ok=1; break; fi
		n=$((n + 1))
		if [ $n -ge 2 ]; then note "12 s later: powerd is ${st:-?}, SSH $(ssh_up && echo running || echo off): NOT put back. The power button, then SSH from Apps."; ok=; break; fi
		note "12 s later: powerd is ${st:-?}, SSH $(ssh_up && echo running || echo off): once more"
	done
	note "state at the end: $(snap)"
	tails
	note "=== done: $1${ok:+; the Kindle is awake}"
	[ -n "$WD" ] && kill $WD 2>/dev/null
	rm -f $PIDF
	rm -rf $D
	exit 0
}
reader() {   # powerd's events (its own process): the alarm on every tick of the suspend's countdown
	first=
	while read -r ev a rest; do
		case "$ev" in
		goingToScreenSaver) note "powerd: goingToScreenSaver $a"; date +%s > $D/slept ;;
		readyToSuspend)
			if [ -f $D/rtc-done ]; then [ -z "$first" ] && { first=1; note "powerd: readyToSuspend $a (no alarm: the run is ending)"; }
			else
				lipc-set-prop -i $P rtcWakeup "$WAKE_S" 2>> "$LOG"; r=$?
				if [ -n "$OWN_ALARM" ]; then usleep 300000; lipc-set-prop -i $P rtcWakeup "$WAKE_S" 2>> "$LOG"; r=$?; fi   # (after sleepscreen.c's)
				if [ -z "$first" ]; then first=1; note "powerd: readyToSuspend $a: rtcWakeup $WAKE_S written (exit $r), and again on every tick"
				elif [ "$a" = 1 ] || [ "$a" = 0 ]; then note "powerd: readyToSuspend $a: rtcWakeup $WAKE_S (exit $r)"; fi
			fi ;;
		suspending) note "powerd: suspending $a"; first= ;;
		wakeupFromSuspend) note "powerd: wakeupFromSuspend $a (seconds suspended)"; date +%s > $D/resumed ;;
		outOfScreenSaver) note "powerd: outOfScreenSaver $a"; date +%s > $D/awake ;;
		*) note "powerd: $ev $a" ;;
		esac
	done
}

# ---- the run ----------------------------------------------------------------------------------------------------------
p=$(cat $PIDF 2>/dev/null)
if [ -n "$p" ] && kill -0 "$p" 2>/dev/null; then note "another run is going (pid $p): not started"; exit 1; fi
rm -rf $D; mkdir -p $D
echo $$ > $PIDF
MAIN=$$
T0=$(date +%s); END_AT=$((T0 + DEADLINE_S))
W0=$(get com.lab126.cmd wirelessEnable); B0=$(get com.lab126.btfd BTstate); SSH0=0; ssh_up && SSH0=1
A0=$(sz $APPS); S0=$(sz $SLEEPL); H0=$(sz $SSHL)
FIN= LW= RD= WD= WOKE_BY_US= SLID= ASKED= last_s=
# the sleep screen's own alarm (sleepscreen.c arm: Today with Updates while asleep on) is written on the same ticks
SSC=/mnt/us/rossini/config/screensaver.conf
OWN_ALARM=
ssm=$(sed -n 's/^mode=//p' $SSC 2>/dev/null | head -n 1)   # (unset: Today, 4 a day: app_screensaver.c)
if { [ -z "$ssm" ] || [ "$ssm" = today ]; } && [ "$(sed -n 's/^update=//p' $SSC 2>/dev/null | head -n 1)" != off ]; then OWN_ALARM=1; fi
note "=== start (pid $$): wake $WAKE_S s after the suspend${SLEEP_IN:+, sleep asked in $SLEEP_IN s}, observe $OBSERVE_S s, deadline $DEADLINE_S s; lock=$(sed -n 's/^lock=//p' /mnt/us/rossini/config/startup.conf 2>/dev/null | head -n 1), stay-on $([ -f /mnt/us/sshd/stay-on ] && echo yes || echo no), front $(cat /tmp/rossini-front 2>/dev/null)"
[ -n "$OWN_ALARM" ] && note "the sleep screen sets its own alarm (Today, Updates while asleep on): ours is written again 0.3 s after each tick; an alarm's wake runs its sync"
sample
trap 'finish "a signal (--stop?)"' TERM INT HUP

mkfifo $D/ev
lipc-wait-event -m $P goingToScreenSaver,outOfScreenSaver,readyToSuspend,suspending,wakeupFromSuspend,resuming,notReadyToSuspend > $D/ev 2>/dev/null &
LW=$!
reader < $D/ev &
RD=$!

# the watchdog: the loop below stuck (a lipc call that never returns) past the deadline → the end from here
(
	while [ "$(date +%s)" -lt $((END_AT + 60)) ]; do sleep 5; done
	note "watchdog: 60 s past the deadline and the run hasn't ended: ending it"
	kill -TERM $MAIN 2>/dev/null
	i=0   # (its own end takes up to some minutes: the end command, the wake, SSH's start)
	while [ $i -lt 60 ] && kill -0 $MAIN 2>/dev/null; do sleep 5; i=$((i + 1)); done
	if kill -0 $MAIN 2>/dev/null; then
		kill -KILL $MAIN 2>/dev/null
		FIN= WD=
		finish "the watchdog (the loop was stuck)"
	fi
) &
WD=$!

if [ -n "$START_B64" ]; then run_cmd "$START_B64" start; sample; fi

PHASE=wait-sleep; RESULT=; LAST=0; MARK=0
while :; do
	now=$(date +%s)
	if [ $now -ge $END_AT ]; then RESULT="the deadline ($DEADLINE_S s) came while: $PHASE"; break; fi
	case $PHASE in
	wait-sleep)
		if [ -f $D/slept ]; then
			PHASE=asleep; rm -f $D/awake $D/resumed
			note "phase: asleep (in the screensaver; the suspend's countdown comes ~60 s on)"
		elif [ -n "$SLEEP_IN" ] && [ -z "$ASKED" ] && [ $((now - T0)) -ge "$SLEEP_IN" ]; then
			ASKED=1; MARK=$now
			ask_sleep || { RESULT="sound was playing: never asked to sleep"; break; }
		elif [ -n "$ASKED" ] && [ $((now - MARK)) -ge 20 ]; then RESULT="asked to sleep, but no goingToScreenSaver in 20 s"; break
		fi ;;
	asleep)
		if [ -f $D/awake ]; then
			PHASE=awake; MARK=$now
			note "phase: awake again, not by this script (the button, or a wake of the app's)"
		elif [ -f $D/resumed ] && [ $((now - $(cat $D/resumed))) -ge "$STAY_S" ] && [ "$(state)" != active ]; then
			note "the alarm woke it $STAY_S s ago and powerd is $(state): waking it for real (wakeUp 1)"
			mark "waking the Kindle (wakeUp 1) after its alarm"
			WOKE_BY_US=1; : > $D/rtc-done
			lipc-set-prop $P wakeUp 1 2>> "$LOG"
			PHASE=waking; MARK=$now
		fi ;;
	waking)
		if [ -f $D/awake ] || [ "$(state)" = active ]; then
			PHASE=awake; MARK=$now
			note "phase: awake (our wake)"
			sample
			sleep 2
			slide_if_locked
		elif [ $((now - MARK)) -ge 15 ]; then
			note "wakeUp 1 didn't wake it in 15 s: again"
			lipc-set-prop $P wakeUp 1 2>> "$LOG"; MARK=$now
		fi ;;
	awake)
		if [ $((now - MARK)) -ge "$OBSERVE_S" ]; then RESULT="complete (slept, woke, observed $OBSERVE_S s)"; break; fi ;;
	esac
	if [ $((now - LAST)) -ge "$EVERY_S" ]; then LAST=$now; sample; fi
	sleep 1
done
finish "$RESULT"
