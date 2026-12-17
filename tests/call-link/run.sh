#!/bin/sh
# tests/call-link/run.sh SCRIPT [MODE] — on the Kindle (tests/call-link-device.py puts it there): the stand-in server and
# the harness on loopback, each of the harness's lines with its time. `sh down` and `sh up` in a script cut and mend the
# link: two iptables rules that drop the test's own port on lo, taken out again when the run ends however it ends.
D=/var/tmp/call-link; P=18765; PY=/mnt/base-us/python3/bin/python3.14
cd $D || exit 1
down() { iptables -I INPUT -i lo -p tcp --dport $P -j DROP; iptables -I INPUT -i lo -p tcp --sport $P -j DROP; }
up() {
	while iptables -D INPUT -i lo -p tcp --dport $P -j DROP 2>/dev/null; do :; done
	while iptables -D INPUT -i lo -p tcp --sport $P -j DROP 2>/dev/null; do :; done
}
case "$1" in down) down; exit ;; up) up; exit ;; esac
trap 'up; kill $SP 2>/dev/null' EXIT INT TERM HUP
up
rm -rf $D/save $D/srv.log; mkdir -p $D/save
$PY -u fakestt.py $P $2 > srv.log 2>&1 & SP=$!
for i in 1 2 3 4 5 6 7 8 9 10; do grep -q listening srv.log 2>/dev/null && break; sleep 1; done
sed "s#^sh down#sh $D/run.sh down#; s#^sh up#sh $D/run.sh up#" "$1" |
	./call-link ws://127.0.0.1:$P/v1/audio/transcriptions/stream http://127.0.0.1:$P/v1/audio/transcriptions $D/save 2>&1 |
	$PY -u -c "
import sys,time
t0=time.time()
for l in sys.stdin: print(f'{time.time()-t0:7.2f} {l}', end='', flush=True)"
sed 's/^/srv /' srv.log
ls $D/save | sed 's/^/left /'
