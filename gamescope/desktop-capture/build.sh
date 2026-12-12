#!/bin/sh
set -eu
cd "$(dirname "$0")"
wayland-scanner client-header zkde-screencast-unstable-v1.xml screencast-client.h
wayland-scanner private-code zkde-screencast-unstable-v1.xml screencast-protocol.c
cc -O2 -Wall -Wextra desktop-capture.c screencast-protocol.c -o desktop-capture.new $(pkg-config --cflags --libs wayland-client)
mv desktop-capture.new desktop-capture
