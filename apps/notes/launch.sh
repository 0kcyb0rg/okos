#!/bin/sh
APPDIR=$(cd "$(dirname "$0")" && pwd)
LOG="${XDG_DATA_HOME:-$HOME/.local/share}/Notes.log"
mkdir -p "$(dirname "$LOG")"
if [ -f "$LOG" ] && [ "$(wc -c < "$LOG")" -gt 262144 ]; then mv "$LOG" "$LOG.old"; fi
exec "$APPDIR/notes" "$APPDIR" "$@" >> "$LOG" 2>&1
