#!/bin/sh
# ./build.sh         optimized build: build/kakapo-reader (what install.sh installs)
# ./build.sh debug   unoptimized, for stepping through in a debugger:
#                    build/kakapo-reader-debug (the installed reader is untouched)
set -e
cd "$(dirname "$0")"
mkdir -p build

WARN="-Wall -Wextra -Wno-unused-parameter"
LIBS="$(pkg-config --cflags --libs sdl3) -lmupdf -lm"

if [ "$1" = "debug" ]; then
    cc -std=c23 -g -O0 $WARN src/main.c -o build/kakapo-reader-debug $LIBS
else
    # -g too: optimized, but crashes still have readable stack traces.
    cc -std=c23 -g -O2 $WARN src/main.c -o build/kakapo-reader $LIBS
fi
