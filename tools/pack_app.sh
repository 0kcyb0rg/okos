#!/bin/sh
# pack_app.sh <app folder> <id> <version> <out dir> [category] [description]
# Makes <out dir>/<id>-<version>.tar.gz (an okOS Store package) and prints its catalog entry.
# Upload the .tar.gz next to catalog.txt (e.g. okcyborg.com/okos/) and paste the entry into catalog.txt.
set -e
SRC=$1; ID=$2; VER=$3; OUT=$4; CAT=${5:-Apps}; DESC=${6:-}
[ -f "$SRC/config.json" ] || { echo "$SRC has no config.json"; exit 1; }
mkdir -p "$OUT"
PKG="$OUT/$ID-$VER.tar.gz"
tar --exclude='.git' --exclude='src' --exclude='build' --exclude='*.o' --exclude='log.txt' --exclude='.store' \
    -czf "$PKG" -C "$SRC" .
NAME=$(sed -n 's/.*"label"[^"]*"\([^"]*\)".*/\1/p' "$SRC/config.json" | head -1)
[ -n "$DESC" ] || DESC=$(sed -n 's/.*"description"[^"]*"\([^"]*\)".*/\1/p' "$SRC/config.json" | head -1)
cat <<EOT

[${NAME:-$ID}]
id = $ID
version = $VER
category = $CAT
by = @0kCyb0rg
description = $DESC
url = $(basename "$PKG")
size = $(wc -c < "$PKG" | tr -d ' ')
sha256 = $(sha256sum "$PKG" | cut -d' ' -f1)
EOT
