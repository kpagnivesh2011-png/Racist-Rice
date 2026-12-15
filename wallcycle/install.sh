#!/bin/sh
# Install wallcycle into ~/.local/bin and ~/.config/systemd/user.
# Run after cloning Racist-Rice (or any time after editing wallcycle/).
set -eu

here=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)

mkdir -p "$HOME/.local/bin" "$HOME/.config/systemd/user"

cp "$here/bin/wallcycle" "$here/bin/wallcycle-next" "$HOME/.local/bin/"
cp "$here/wallcycle.md" "$HOME/.local/bin/" 2>/dev/null || true
chmod +x "$HOME/.local/bin/wallcycle" "$HOME/.local/bin/wallcycle-next"

# Build + install the C++ picker when the toolchain is available.
if command -v meson >/dev/null 2>&1 && command -v ninja >/dev/null 2>&1; then
    if [ ! -f "$here/picker/build/build.ninja" ]; then
        meson setup "$here/picker/build" "$here/picker"
    fi
    ninja -C "$here/picker/build"
    install -s -m 755 "$here/picker/build/wallcycle-pick" "$HOME/.local/bin/wallcycle-pick"
else
    echo "wallcycle: meson/ninja not found; skipping picker build" >&2
    echo "wallcycle: install gtk4 + meson + ninja, then re-run this script" >&2
fi

cp "$here/systemd/wallcycle.service" "$here/systemd/wallcycle.timer" "$HOME/.config/systemd/user/"
systemctl --user daemon-reload 2>/dev/null || true

echo "wallcycle installed. The rotation timer is disabled by design"
echo "(boot/session-start one-shot only); enable with:"
echo "  systemctl --user enable --now wallcycle.timer"
