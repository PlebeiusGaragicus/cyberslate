#!/bin/sh
# netd-migrate.sh [--force] — One-time, secret-safe migration of saved Wi-Fi profiles from Amazon's wifid
# (and any queued Web Config wifi-pending entries) into /var/local/cyberslate/wpa_supplicant.conf (mode 0600).
#
# Never prints passwords to stdout, stderr, or logs. Idempotent: skips if DEST already has at least one
# `network={` block unless --force is passed.

FORCE=0
[ "$1" = "--force" ] && FORCE=1

DIR=${CYBERSLATE_DIR:-/mnt/us/cyberslate}
HOME_DIR=${CYBERSLATE_HOME:-$DIR}
SECRETS=${CYBERSLATE_SECRETS:-/var/local/cyberslate}
DEST=${CYBERSLATE_NETD_WPA_CONF:-$SECRETS/wpa_supplicant.conf}
CTRL_DIR=${CYBERSLATE_NETD_WPA_CTRL_DIR:-/var/run/wpa_supplicant}
PENDING=${CYBERSLATE_WIFI_PENDING:-$SECRETS/wifi-pending}
LOG=${CYBERSLATE_NETD_LOG:-$HOME_DIR/logs/netd.txt}

note() {
	mkdir -p "$(dirname "$LOG")" 2>/dev/null
	echo "$(date '+%F %T') migrate: $1" >> "$LOG" 2>/dev/null || true
}

if [ "$FORCE" != 1 ] && [ -s "$DEST" ] && grep -q '^network={' "$DEST" 2>/dev/null; then
	exit 0
fi

umask 077
mkdir -p "$(dirname "$DEST")" 2>/dev/null || { note "cannot create dir for $DEST"; exit 1; }
TMP="${DEST}.tmp.$$"
trap 'rm -f "$TMP"' EXIT

cat > "$TMP" <<EOF
ctrl_interface=$CTRL_DIR
update_config=1
ap_scan=1
country=US
sae_pwe=2
pmf=1
okc=1
scan_res_valid_for_connect=25
EOF

# Parse lipc-hash-prop com.lab126.wifid profileData (plus any queued Web Config wifi-pending entries) in one
# pure POSIX awk pass so credentials never hit argv, stdout, or logs and duplicate SSIDs are deduplicated.
# Supports WPA2/WPA3-SAE passphrases, 64-hex raw PSKs, and open networks (key_mgmt=NONE).
COUNT=$(
	{
		echo '{}' | lipc-hash-prop com.lab126.wifid profileData 2>/dev/null || true
		echo "Hash Index: END"
	} | awk -v out="$TMP" -v pend="$PENDING" '
	function esc(s) {
		gsub(/\\/, "\\\\", s)
		gsub(/"/, "\\\"", s)
		return s
	}
	function unesc(s) {
		gsub(/\\"/, "\"", s)
		gsub(/\\\\/, "\\", s)
		return s
	}
	function emit_net(e, sec, kmgmt, key) {
		if (e == "" || seen[e]) return
		seen[e] = 1
		n++
		print "" >> out
		print "network={" >> out
		printf "\tssid=\"%s\"\n", esc(e) >> out
		print "\tscan_ssid=1" >> out
		if (sec == "no" || kmgmt == "NONE" || key == "") {
			print "\tkey_mgmt=NONE" >> out
		} else if (length(key) == 64 && key ~ /^[0-9a-fA-F]+$/) {
			printf "\tpsk=%s\n", key >> out
			print "\tkey_mgmt=WPA-PSK" >> out
		} else {
			printf "\tpsk=\"%s\"\n", esc(key) >> out
			print "\tkey_mgmt=WPA-PSK SAE" >> out
		}
		print "}" >> out
	}
	/^Hash Index/ {
		emit_net(essid, secured, km, psk)
		essid = ""; psk = ""; km = ""; secured = ""
		next
	}
	/^[[:space:]]*essid[[:space:]]*=/ {
		if (match($0, /".*"/)) essid = unesc(substr($0, RSTART + 1, RLENGTH - 2))
		next
	}
	/^[[:space:]]*psk[[:space:]]*=/ {
		if (match($0, /".*"/)) psk = unesc(substr($0, RSTART + 1, RLENGTH - 2))
		next
	}
	/^[[:space:]]*key_mgmt[[:space:]]*=/ {
		if (match($0, /".*"/)) km = substr($0, RSTART + 1, RLENGTH - 2)
		next
	}
	/^[[:space:]]*secured[[:space:]]*=/ {
		if (match($0, /".*"/)) secured = substr($0, RSTART + 1, RLENGTH - 2)
		next
	}
	END {
		if (pend != "") {
			while ((getline pline < pend) > 0) {
				sub(/\r$/, "", pline)
				nf = split(pline, a, "\t")
				if (nf >= 1 && a[1] != "") {
					sec = (a[2] == "none" || a[3] == "") ? "no" : "yes"
					emit_net(a[1], sec, "", a[3])
				}
			}
			close(pend)
		}
		print n + 0
	}
	'
)

chmod 600 "$TMP"
mv "$TMP" "$DEST"
trap - EXIT
sync
note "migrated $COUNT saved Wi-Fi profile(s) to $DEST (0600)"
echo "migrated $COUNT"
exit 0
