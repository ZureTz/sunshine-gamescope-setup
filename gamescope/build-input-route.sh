#!/bin/sh
set -eu
cd -- "$(dirname -- "$0")"
mkdir -p input-geometry-build
protocol=
for candidate in \
    ./xdg-output-unstable-v1.xml \
    /usr/share/wayland-protocols/unstable/xdg-output/xdg-output-unstable-v1.xml \
    /usr/share/qt6/wayland/protocols/xdg-output/xdg-output-unstable-v1.xml
do
    if [ -f "$candidate" ]; then
        protocol=$candidate
        break
    fi
done
if [ -n "$protocol" ]; then
    wayland-scanner client-header "$protocol" input-geometry-build/xdg-output-client.h
    wayland-scanner private-code "$protocol" input-geometry-build/xdg-output-protocol.c
fi
output=${1:-input-route.so}
cc -shared -fPIC -O2 -Wall -Wextra -Werror input-route.c input-geometry.c \
  input-geometry-build/xdg-output-protocol.c -o "$output.new" \
  $(pkg-config --cflags --libs libevdev xcb xcb-xtest xcb-xfixes wayland-client) -ldl -pthread
mv -- "$output.new" "$output"
