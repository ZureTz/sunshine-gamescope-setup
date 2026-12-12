#!/bin/sh
set -eu
cd -- "$(dirname -- "$0")"
mkdir -p input-geometry-build
protocol=/usr/share/wayland-protocols/unstable/xdg-output/xdg-output-unstable-v1.xml
wayland-scanner client-header "$protocol" input-geometry-build/xdg-output-client.h
wayland-scanner private-code "$protocol" input-geometry-build/xdg-output-protocol.c
output=${1:-input-route.so}
cc -shared -fPIC -O2 -Wall -Wextra -Werror input-route.c input-geometry.c \
  input-geometry-build/xdg-output-protocol.c -o "$output.new" \
  $(pkg-config --cflags --libs libevdev x11 xtst wayland-client) -ldl -pthread
mv -- "$output.new" "$output"
