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
