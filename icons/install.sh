#!/bin/sh
# Install the claude-cursors icon theme (used by niri's cursor config) from
# the bundled archive into ~/.local/share/icons. Idempotent: re-running
# extracts over the existing theme.
set -eu

here=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
archive="$here/claude-cursors.tar.xz"
dest="${XDG_DATA_HOME:-$HOME/.local/share}/icons"

mkdir -p "$dest"
tar -xJf "$archive" -C "$dest"
echo "installed claude-cursors -> $dest/claude-cursors"
