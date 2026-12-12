#!/bin/sh
set -eu
cd -- "$(dirname -- "$0")"
cc -shared -fPIC -O2 -Wall -Wextra -Werror capture-shm.c -o capture-shm.so.new -ldl
mv -- capture-shm.so.new capture-shm.so
