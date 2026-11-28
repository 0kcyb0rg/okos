#!/bin/sh
# Brings any okOS (even one from before okOS updates existed) up to the newest version:
#   curl -L raw.githubusercontent.com/0kcyb0rg/okos/updates/u | sudo sh
set -e
[ "$(id -u)" = 0 ] || { echo "Run it with sudo:  curl -L raw.githubusercontent.com/0kcyb0rg/okos/updates/u | sudo sh"; exit 1; }
echo "Getting the okOS updater..."
curl -fsSL -o /usr/bin/okos-update https://raw.githubusercontent.com/0kcyb0rg/okos/main/os/rootfs/usr/bin/okos-update
chmod 755 /usr/bin/okos-update
echo "Installing the newest okOS (this takes a few minutes)..."
rm -f /run/okos-update.status
okos-update install || { echo; echo "It didn't finish:"; cat /run/okos-update.status 2>/dev/null | tail -2; exit 1; }
echo
echo "Done! okOS $(. /etc/os-release; echo "$VERSION_ID") is installed. Restarting in 5 seconds..."
sleep 5
systemctl reboot
