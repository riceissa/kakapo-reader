#!/bin/sh
# ./test.sh              build the tests natively (against the system's
#                        MuPDF and SDL) and run them all
# ./test.sh search tab   only the tests whose names contain "search" or "tab"
# ./test.sh --list       list the tests
# ./test.sh --flatpak [names...]
#                        the same, built and run inside the Flatpak's SDK
#                        against what the Flatpak ships: its MuPDF (static,
#                        from the manifest) and the runtime's SDL, compiler
#                        and libc. Binary and test folders: build/flatpak-test.
# See tests/test.c. Nothing here touches your own session, settings or
# running reader: each test has its own folders under build/test/out.
set -e
cd "$(dirname "$0")"
mkdir -p build

if [ "$1" = "--help" ] || [ "$1" = "-h" ]; then
    sed -n '2,/^# See/{/^# See/d;s/^# //;s/^#//;p}' test.sh   # the usage above
    exit 0
fi

if [ "$1" = "--flatpak" ]; then
    shift
    APP_ID=io.github.riceissa.kakapo-reader
    mkdir -p build/flatpak-test
    # Build the manifest's modules before the reader (just MuPDF) into
    # build/flatpak-test-app, where its headers and .a files stay (the full
    # build deletes them). Shares build/flatpak-state, the cache of
    # ./flatpak/install.sh, so MuPDF is built once per manifest change.
    ./build.sh commit > /dev/null # the manifest copies build/commit
    echo "building the Flatpak's MuPDF (the first time takes a few minutes; log: build/flatpak-test/build.log)"
    flatpak remote-add --user --if-not-exists flathub https://dl.flathub.org/repo/flathub.flatpakrepo
    if ! flatpak-builder --user --force-clean --build-only --stop-at=kakapo-reader \
            --install-deps-from=flathub --state-dir=build/flatpak-state \
            build/flatpak-test-app "flatpak/$APP_ID.yml" > build/flatpak-test/build.log 2>&1; then
        tail -n 30 build/flatpak-test/build.log
        exit 1
    fi
    # This script again, inside the SDK with /app as built above. The flags
    # are the ones the manifest gives the kakapo-reader module, plus one
    # telling the tests which MuPDF they have.
    exec flatpak-builder --run build/flatpak-test-app "flatpak/$APP_ID.yml" \
        env CFLAGS="-I/app/include -DKAKAPO_TEST_FLATPAK_MUPDF" LDFLAGS="-L/app/lib" MUPDF_LIBS="-lmupdf -lmupdf-third" \
            KAKAPO_TEST_BIN=build/flatpak-test/kakapo-test ./test.sh "$@"
fi

# The test folders go next to the binary (build/test for build/kakapo-test).
BIN="${KAKAPO_TEST_BIN:-build/kakapo-test}"
WARN="-Wall -Wextra -Wno-unused-parameter -Wno-unused-function -Wno-format-truncation"
LIBS="$(pkg-config --cflags --libs sdl3) ${MUPDF_LIBS:--lmupdf} -lm $LDFLAGS"
COMMIT="$(./build.sh commit)"
cc -std=c23 -g -O1 $WARN "-DKAKAPO_COMMIT=\"$COMMIT\"" $CFLAGS tests/test.c -o "$BIN" $LIBS
exec "./$BIN" "$@"
