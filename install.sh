#!/bin/sh
# Install the reader for the current user (no sudo), so it shows up in the
# app grid and the file manager's "Open With", and make it the default
# for PDF and EPUB.
#
#   ./install.sh            build, install, set as default for PDF/EPUB
#   ./install.sh uninstall  remove it again (defaults go back to the system's)
#
# The installed binary is a symlink to build/kakapo-reader, so every ./build.sh
# updates the installed reader too.
set -e
cd "$(dirname "$0")"

APP_ID=io.github.riceissa.kakapo-reader   # must match APP_ID in src/main.c
APP_NAME="Kakapo Reader"
COMMAND=kakapo-reader
OLD_APP_ID=kakapo-reader   # the app ID before: its files get cleaned up
BIN_DIR="$HOME/.local/bin"
APPS_DIR="${XDG_DATA_HOME:-$HOME/.local/share}/applications"
DESKTOP_FILE="$APPS_DIR/$APP_ID.desktop"
ICONS_DIR="${XDG_DATA_HOME:-$HOME/.local/share}/icons/hicolor"
ICON_FILE="$ICONS_DIR/scalable/apps/$APP_ID.svg"
MIMEAPPS="${XDG_CONFIG_HOME:-$HOME/.config}/mimeapps.list"

# Remove what an install under the old app ID left (a no-op otherwise).
remove_old_app_id() {
    rm -f "$APPS_DIR/$OLD_APP_ID.desktop" "$ICONS_DIR/scalable/apps/$OLD_APP_ID.svg"
    if [ -f "$MIMEAPPS" ]; then sed -i "/=$OLD_APP_ID.desktop;\?\$/d" "$MIMEAPPS"; fi
}

# Opened by default:
DEFAULT_TYPES="application/pdf application/epub+zip"
# Also offered in "Open With" (other formats mupdf reads):
OTHER_TYPES="application/vnd.comicbook+zip application/x-cbz application/oxps application/vnd.ms-xpsdocument application/x-fictionbook+xml application/x-mobipocket-ebook"

# Whether the system's MuPDF opens Markdown (1.28 and later, unless built
# without it): asks the library itself, as the file picker does.
mupdf_opens_markdown() {
    printf '%s\n' '#include <mupdf/fitz.h>' \
        'int main(void) {' \
        '    fz_context *ctx = fz_new_context(nullptr, nullptr, FZ_STORE_DEFAULT);' \
        '    fz_register_document_handlers(ctx);' \
        '    return fz_recognize_document(ctx, "x.md") ? 0 : 1;' \
        '}' > build/markdown-check.c
    cc -std=c23 $CFLAGS build/markdown-check.c -o build/markdown-check ${MUPDF_LIBS:--lmupdf} -lm $LDFLAGS 2>/dev/null &&
        ./build/markdown-check
}

if [ "$1" = "uninstall" ]; then
    rm -f "$BIN_DIR/$COMMAND" "$DESKTOP_FILE" "$ICON_FILE"
    remove_old_app_id
    # Drop our default-app entries; the system defaults apply again.
    if [ -f "$MIMEAPPS" ]; then
        sed -i "/=$APP_ID.desktop;\?\$/d" "$MIMEAPPS"
    fi
    update-desktop-database "$APPS_DIR" 2>/dev/null || true
    echo "uninstalled $APP_NAME"
    exit 0
fi

./build.sh
remove_old_app_id
if mupdf_opens_markdown; then OTHER_TYPES="$OTHER_TYPES text/markdown"; fi

mkdir -p "$BIN_DIR" "$APPS_DIR" "$(dirname "$ICON_FILE")"
ln -sf "$PWD/build/kakapo-reader" "$BIN_DIR/$COMMAND"
cp assets/$APP_ID.svg "$ICON_FILE"
touch "$ICONS_DIR" # nudge the icon theme to notice

mime_list=""
for t in $DEFAULT_TYPES $OTHER_TYPES; do mime_list="$mime_list$t;"; done

cat > "$DESKTOP_FILE" <<EOF
[Desktop Entry]
Type=Application
Name=$APP_NAME
Comment=Read PDF and EPUB documents
Exec=$BIN_DIR/$COMMAND %F
Icon=$APP_ID
Terminal=false
Categories=Office;Viewer;
MimeType=$mime_list
StartupWMClass=$APP_ID
EOF

if command -v desktop-file-validate >/dev/null; then desktop-file-validate "$DESKTOP_FILE"; fi
update-desktop-database "$APPS_DIR" 2>/dev/null || true
for t in $DEFAULT_TYPES; do xdg-mime default "$APP_ID.desktop" "$t"; done

echo "installed $APP_NAME:"
echo "  $BIN_DIR/$COMMAND -> $PWD/build/kakapo-reader"
echo "  $DESKTOP_FILE"
echo "  $ICON_FILE"
for t in $DEFAULT_TYPES; do echo "  default for $t: $(xdg-mime query default "$t")"; done
