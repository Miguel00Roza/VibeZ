#!/bin/sh
# Starts VibeZServer with the mounted configuration and lets a few environment
# variables override the most common settings.
set -eu

if [ "$#" -gt 0 ]; then
    exec "$@"
fi

config="${VIBEZ_CONFIG:-/etc/vibez/vibez-server.ini}"
set -- /usr/local/bin/VibeZServer --config "$config"

if [ -n "${VOICE_PORT:-}" ]; then
    set -- "$@" --voice-port "$VOICE_PORT"
fi
if [ -n "${WEB_PORT:-}" ]; then
    set -- "$@" --web-port "$WEB_PORT"
fi
if [ -n "${WEB_BIND:-}" ]; then
    set -- "$@" --web-bind "$WEB_BIND"
fi
if [ "${NO_WEB:-0}" = "1" ]; then
    set -- "$@" --no-web
fi

exec "$@"
