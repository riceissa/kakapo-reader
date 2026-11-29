#!/bin/sh
set -e
cd "$(dirname "$0")"
mkdir -p build

CFLAGS="-std=c23 -g -O0 -Wall -Wextra -Wno-unused-parameter"
LIBS="$(pkg-config --cflags --libs sdl2) -lmupdf -lm"

cc $CFLAGS src/main.c -o build/kakapo-reader $LIBS
