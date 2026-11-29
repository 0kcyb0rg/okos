#!/bin/sh
# Builds okos-browser (the Web app): needs libwebkit2gtk-4.1-dev and libgtk-3-dev
set -e
cd "$(dirname "$0")/.."
mkdir -p build
gcc -O2 -march=x86-64 -mtune=core2 -Wall -Wno-deprecated-declarations -o build/okos-browser src/browser.c $(pkg-config --cflags --libs webkit2gtk-4.1 gtk+-3.0)
strip build/okos-browser
echo built build/okos-browser
