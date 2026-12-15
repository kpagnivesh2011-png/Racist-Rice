#!/bin/sh
# Install the session scripts tracked in Racist-Rice bin/ (~/.config/bin)
# by symlinking them into ~/.local/bin. Run after cloning Racist-Rice.
# Idempotent: existing real files are moved aside to <path>.bak-<timestamp>.
set -eu

here=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
TS=$(date +%Y%m%d-%H%M%S)

link() {
    src=$1
    dst=$2
    mkdir -p "$(dirname "$dst")"
    if [ -L "$dst" ] && [ "$(readlink "$dst")" = "$src" ]; then
        echo "ok      $dst"
        return 0
    fi
    if [ -e "$dst" ] || [ -L "$dst" ]; then
        mv "$dst" "$dst.bak-$TS"
        echo "moved   $dst -> $dst.bak-$TS"
    fi
    ln -s "$src" "$dst"
    echo "linked  $dst -> $src"
}

for src in "$here"/*; do
    [ -f "$src" ] || continue
    [ "$(basename -- "$src")" = "install.sh" ] && continue
    chmod +x "$src"
    link "$src" "$HOME/.local/bin/$(basename -- "$src")"
done
