# Kakapo Reader

Kakapo Reader is a vibecoded document (PDF, EPUB, etc.) viewer. All of
the code was written by Claude Opus 5.5, with a security audit done by
Claude Fable 5.2 (as of this writing, Fable's recommendations from the
audit have partly been implemented). This README file is entirely
written by a human (namely me, Issa Rice).

Currently Kakapo Reader only works on Linux, but this might change in
the future.

Document rendering is done by MuPDF, and windowing/input uses SDL3.

## Installation

```bash
# If you are on Ubuntu, run this first; Fedora already comes with
# Flatpak so you don't need to do this:
sudo apt update && sudo apt install flatpak

flatpak install --user ~/Downloads/kakapo-reader.flatpak

# If you are on Wayland, I recommend turning off some unnecessary
# permissions (you can also do this in a program like Flatseal):
flatpak override --user \
  --unshare=ipc \
  --nosocket=x11 \
  --nosocket=fallback-x11 \
  io.github.riceissa.kakapo-reader

# If you want to use the built-in file picker instead of the system one, you
# can do the following. This makes the Flatpak sandbox both stronger and
# weaker. Stronger, because now Kakapo Reader will only have read access
# to files (the Flatpak portal picker for some reason always gives
# read and write access to the files you pick using it). Weaker, because
# now Kakapo Reader will have access to all files in your home folder,
# not just the specific files you have chosen to open.
# Instead of --filesystem=home:ro you can do something like
# --filesystem=~/Documents:ro to limit Kakapo Reader to more specific
# folders.
flatpak override --user --filesystem=home:ro \
  --env=READER_FILE_PICKER=overlay io.github.riceissa.kakapo-reader
```

You might need to log out and back in before you can see Kakapo Reader
in the programs list.

## Building

These instructions are mostly for myself.

```bash
# Build the native version and run it
time ./build.sh && ./build/kakapo-reader

# Build the Flatpak version and install it on the current computer
time ./flatpak/install.sh

# Build and create the .flatpak file, so that it can be released and
# installed on other computers
time ./flatpak/bundle.sh
```
