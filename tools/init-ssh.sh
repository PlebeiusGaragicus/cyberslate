#!/bin/sh
# init-ssh.sh [HOST] — generate a local, gitignored Ed25519 SSH keypair for your slate (tools/kssh uses it).
#
# Writes:
#   ssh/cyberslate_ed25519      private key (never committed, stays on your workstation)
#   ssh/cyberslate_ed25519.pub  public key
#   ssh/authorized_keys         copy of the public key, for the Kobo's /.ssh/authorized_keys
#   ssh/kobo_host               optional default host/IP
set -e
ROOT=$(cd "$(dirname "$0")/.." && pwd)
mkdir -p "$ROOT/ssh"
chmod 700 "$ROOT/ssh"
KEY="$ROOT/ssh/cyberslate_ed25519"
if [ ! -f "$KEY" ]; then
	ssh-keygen -t ed25519 -N "" -C "cyberslate" -f "$KEY"
fi
cp "$KEY.pub" "$ROOT/ssh/authorized_keys"
chmod 600 "$KEY" "$ROOT/ssh/authorized_keys"
if [ -n "$1" ]; then
	printf '%s\n' "$1" > "$ROOT/ssh/kobo_host"
fi
echo "SSH key ready:"
echo "  private key:     $KEY"
echo "  authorized_keys: $ROOT/ssh/authorized_keys (copy to /.ssh/authorized_keys on the Kobo)"
[ -f "$ROOT/ssh/kobo_host" ] && echo "  default host:    $(cat "$ROOT/ssh/kobo_host")"
