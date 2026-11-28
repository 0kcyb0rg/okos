#!/bin/sh
# Radio on okOS. Favorites and settings live in ~/.local/share/Radio.
APPDIR=$(cd "$(dirname "$0")" && pwd)
DATA="${XDG_DATA_HOME:-$HOME/.local/share}/Radio"
mkdir -p "$DATA"
LOG="$DATA/log.txt"
if [ -f "$LOG" ] && [ "$(wc -c < "$LOG")" -gt 262144 ]; then mv "$LOG" "$LOG.old"; fi
echo "--- $(date)" >> "$LOG"
exec "$APPDIR/radio" "$APPDIR" "$DATA" "$@" >> "$LOG" 2>&1
