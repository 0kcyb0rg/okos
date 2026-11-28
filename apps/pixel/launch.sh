#!/bin/sh
APPDIR=$(cd "$(dirname "$0")" && pwd)
LOG="${XDG_DATA_HOME:-$HOME/.local/share}/Pixel.log"
mkdir -p "$(dirname "$LOG")"
exec "$APPDIR/pixel" "$APPDIR" >> "$LOG" 2>&1
