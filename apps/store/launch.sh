#!/bin/sh
APPDIR=$(cd "$(dirname "$0")" && pwd)
DATA="${XDG_DATA_HOME:-$HOME/.local/share}/Store"
mkdir -p "$DATA"
exec "$APPDIR/store" "$APPDIR" "$DATA" >> "$DATA/log.txt" 2>&1
