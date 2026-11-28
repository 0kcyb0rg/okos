#!/bin/sh
# ArchiveTV on okOS. The app folder is read-only; your saved shows, guide, playlists, settings and
# downloaded videos live in ~/.local/share/ArchiveTV (VIDEOS can point somewhere bigger).
APPDIR=$(cd "$(dirname "$0")" && pwd)
DATA="${XDG_DATA_HOME:-$HOME/.local/share}/ArchiveTV"
mkdir -p "$DATA/music"
for f in sfx overlays cacert.pem; do [ -e "$DATA/$f" ] || ln -s "$APPDIR/$f" "$DATA/$f"; done
for f in music.ogg music.txt; do [ -e "$DATA/music/$f" ] || ln -s "$APPDIR/music/$f" "$DATA/music/$f"; done
for f in guide.txt channels.txt; do [ -e "$DATA/$f" ] || cp "$APPDIR/$f" "$DATA/$f"; done
[ -n "$VIDEOS" ] && [ ! -e "$DATA/videos" ] && ln -s "$VIDEOS" "$DATA/videos"
LOG="$DATA/log.txt"
if [ -f "$LOG" ] && [ "$(wc -c < "$LOG")" -gt 524288 ]; then mv "$LOG" "$LOG.old"; fi
echo "--- $(date)" >> "$LOG"
exec "$APPDIR/archivetv" "$DATA" 0 >> "$LOG" 2>&1
