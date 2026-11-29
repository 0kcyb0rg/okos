#!/bin/sh
# Web: okos-browser (WebKit) full screen in cage. The Windows key closes it (tabs come back next time).
# The older terminal browser (Carbonyl) is still there as the command okos-web.
export WEBKIT_DISABLE_COMPOSITING_MODE=1 GDK_BACKEND=wayland NO_AT_BRIDGE=1
LOG="${XDG_DATA_HOME:-$HOME/.local/share}/Web.log"; mkdir -p "$(dirname "$LOG")"
if [ -f "$LOG" ] && [ "$(wc -c < "$LOG")" -gt 262144 ]; then mv "$LOG" "$LOG.old"; fi
if command -v dbus-run-session >/dev/null 2>&1 && [ -z "$DBUS_SESSION_BUS_ADDRESS" ]; then
    exec dbus-run-session -- cage -s -- okos-browser "$@" >> "$LOG" 2>&1
fi
exec cage -s -- okos-browser "$@" >> "$LOG" 2>&1
