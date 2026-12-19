#!/bin/sh
# kobo-ssh.sh — wrapper so CyberSlate Settings > SSH & Control Center toggle Kobo's OpenSSH daemon
exec /bin/sh /opt/cyberslate/kobo-startup.sh ssh "$@"
