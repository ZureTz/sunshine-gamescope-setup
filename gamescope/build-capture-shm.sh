#!/bin/sh
set -eu
cd -- "$(dirname -- "$0")"
output=${1:-capture-shm.so}
cc -shared -fPIC -O2 -Wall -Wextra -Werror capture-shm.c -o "$output.new" -ldl
mv -- "$output.new" "$output"
