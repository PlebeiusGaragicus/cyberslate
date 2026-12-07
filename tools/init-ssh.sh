#!/bin/sh
# init-ssh.sh [HOST] — generate a local, gitignored Ed25519 SSH keypair for your Kindle.
#
# Writes:
#   ssh/cyberslate_ed25519      private key (never committed, stays on your workstation)
#   ssh/cyberslate_ed25519.pub  public key
#   ssh/authorized_keys         copy of the public key ready to install at /mnt/us/sshd/authorized_keys
#   ssh/host                    optional default Kindle hostname/IP (e.g. cyberslate-xxxx.local)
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
	printf '%s\n' "$1" > "$ROOT/ssh/host"
fi
echo "SSH key ready:"
echo "  private key:     $KEY"
echo "  authorized_keys: $ROOT/ssh/authorized_keys (copy to /mnt/us/sshd/authorized_keys on the Kindle)"
[ -f "$ROOT/ssh/host" ] && echo "  default host:    $(cat "$ROOT/ssh/host")"
