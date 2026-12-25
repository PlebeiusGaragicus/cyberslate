#!/bin/sh
# 019-tailscale-grants.sh — allow Cyberstudio's Tailscale MagicDNS host (and any configured Studio host in llm.env)
# alongside api.abvstudio.net in existing Studio app grants under $SECRETS/grants/.
set -e
S=${CYBERSLATE_SECRETS:-/var/local/cyberslate}
G="$S/grants"
[ -d "$G" ] || exit 0

add_host() {
	h=$1
	[ -n "$h" ] || return 0
	[ "$h" = "api.abvstudio.net" ] && return 0
	for f in "$G"/*; do
		[ -f "$f" ] || continue
		line=$(grep '^host=' "$f" 2>/dev/null | head -n 1 || true)
		case "$line" in
		*api.abvstudio.net*)
			case " ${line#host=} " in
			*" $h "*) ;;
			*)
				tmp="$f.new.$$"
				awk -v add="$h" '
					/^host=/ && !done { print $0 " " add; done = 1; next }
					{ print }
				' "$f" > "$tmp" && chmod 600 "$tmp" && mv "$tmp" "$f"
				;;
			esac
			;;
		esac
	done
}

# Add the configured Studio host from llm.env (if any) plus the household Tailscale Studio host.
if [ -f "$S/llm.env" ]; then
	for k in STUDIO_URL LLM_URL URL; do
		u=$(awk -F= -v key="$k" '$1==key { sub(/^[^=]*=/, ""); gsub(/["'\''\r ]/, ""); print; exit }' "$S/llm.env" 2>/dev/null || true)
		case "$u" in
		http://* | https://*)
			hp=${u#*://}
			hp=${hp%%/*}
			h=${hp%%:*}
			case "$h" in
			*.ts.net) add_host "$h" ;;
			esac
			;;
		esac
	done
fi
[ -f "$S/tailscale/tailscaled.state" ] && add_host "cyberstudio.tailacb9e2.ts.net"
exit 0
