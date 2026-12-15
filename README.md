# Racist-Rice

A cohesive Wayland desktop configuration ("rice") built around the [niri](https://github.com/YaLTeR/niri) scrollable-tiling compositor, with a floating-island Waybar, matching launchers, drop-down panels, and a wallpaper rotator/picker (wallcycle).

The repository root mirrors `~/.config`. Only the paths listed below are tracked; everything else in `~/.config` is ignored via an allowlist-style `.gitignore`.

<!-- Add a screenshot or short screen recording here, for example:
![Desktop overview](assets/screenshot.png)
-->

---

## Table of Contents

- [Overview](#overview)
- [Repository Layout](#repository-layout)
- [Requirements](#requirements)
- [Installation](#installation)
- [Components](#components)
- [Configuration Notes](#configuration-notes)
- [Security](#security)
- [Contributing and Extending](#contributing-and-extending)
- [License](#license)

---

## Overview

| Area | Choice |
|---|---|
| Compositor | [niri](https://github.com/YaLTeR/niri) |
| Status bar | Waybar (floating islands: stats, clock, timers, drift, gitstatus, panels, power-panel popup) |
| Launchers | Fuzzel (Wayland-native launcher) and Schnell (Alt+A, submodule) |
| Panels | Agent Deck, Gemini Chat, Endcord, Power, Lyrics, Clipboard, and Countdown drop-down panels |
| Wallpaper | wallcycle rotator + native C++/GTK4 picker (`Ctrl+Alt+W` in niri) |
| Chat client | Endcord (Discord TUI) |

---

## Repository Layout

| Path | Type | Description |
|---|---|---|
| `waybar/` | Submodule | Floating-island Waybar configuration. See its [README](https://github.com/kpagnivesh2011-png/waybar#readme). |
| `niri/` | Submodule | Niri configuration: key bindings, startup, output rules. See its [README](https://github.com/kpagnivesh2011-png/niri#readme). |
| `schnell-launcher/` | Submodule | [Schnell](https://github.com/kpagnivesh2011-png/Schnell-launcher) launcher application (niri `Alt+A`); build with `make release` inside it (`build/` is gitignored). |
| `fuzzel/` | Tracked | `fuzzel.ini` launcher configuration (One Dark palette). |
| `foot/` | Tracked | `foot.ini` terminal configuration. |
| `icons/` | Tracked | `claude-cursors.tar.xz` cursor-theme archive + `install.sh` (extracts into `~/.local/share/icons`). |
| `gemini-chat/` | Tracked | `config.example.json` template for the `gemini-chat` app (source lives in the `panels/` submodule, symlinked to `~/gemini-chat`); the real `config.json` with the API key is gitignored. Copy the example to `config.json` and fill in your key. |
| `endcord/` | Tracked | Endcord `config.ini` and version. `profiles.json` (Discord tokens) and `summaries.json` are gitignored; runtime caches and logs are ignored. |
| `wallcycle/` | Tracked | Wallpaper rotator (`bin/wallcycle`, `bin/wallcycle-next`), C++ picker source (`picker/`), `wallcycle.conf`, `wallcycle.md` notes, systemd units (`systemd/`), and `install.sh` (installs into `~/.local/bin` and `~/.config/systemd/user`, building the picker with Meson). |
| `panels/` | Submodule | The separate [panels](https://github.com/kpagnivesh2011-png/panels) repo: the drop-down panel daemons (agent-deck, gemini-chat-panel, endcord-foot-panel, power-panel, lyrics-panel, clipboard-panel, countdown-panel), shared helpers, launchers, and the `gemini-chat` application source (itself symlinked to `~/gemini-chat`); live paths symlink into it via `panels/install.sh`. |
| `bin/` | Tracked | Session scripts called by the niri/waybar configs (`gamma-step`, `niri-clipboard-watch`, `niri-run-or-raise`, `niri-workspace-alternate`); `install.sh` symlinks them into `~/.local/bin`. Personal scripts and binaries in `~/.local/bin` stay untracked. |
| `.gitignore` | Tracked | Allowlist for the paths above; every other `~/.config` entry is ignored. |
| `.gitmodules` | Tracked | Submodule definitions for Waybar, niri, panels, and Schnell-Launcher. |
| `LICENSE` | Tracked | GNU General Public License v3.0 (see [License](#license)). |
| `AGENTS.md` | Tracked | Commit map / hierarchy notes for this repo (which paths are tracked directly vs. submodules). |

> `schnell-launcher/build/` is gitignored build output; run `make -C schnell-launcher release` after cloning for the `Alt+A` bind to work.

---

## Requirements

- A Wayland-capable system with [niri](https://github.com/YaLTeR/niri) installed
- [Waybar](https://github.com/Alexays/Waybar)
- [Fuzzel](https://codeberg.org/dnkl/fuzzel)
- [Endcord](https://github.com/sparklost/endcord), if you want the Discord panel
- Git with submodule support
- Meson + Ninja with GTK4 development headers, only to (re)build the wallcycle picker (`wallcycle/install.sh` skips the build with a warning if they are missing)
- Only for wallcycle rotation: a wallpaper setter (awww/swww, swaybg, or hyprpaper) and ImageMagick (`magick`/`convert`); a systemd user session for the optional `wallcycle.service`/`wallcycle.timer` units

All panel daemon sources (agent-deck, gemini-chat-panel, endcord-foot-panel, power-panel, lyrics-panel, clipboard-panel, countdown-panel) live in the `panels/` submodule and are symlinked into `~/.local/share` / `~/.local/bin` by `panels/install.sh`; run it after cloning or the panel configs will not do anything.

---

## Installation

### 1. Clone

```sh
git clone --recurse-submodules https://github.com/kpagnivesh2011-png/Racist-Rice.git
cd Racist-Rice
```

If you already have a checkout without submodules:

```sh
git submodule update --init --recursive
```

### 2. Back up your existing configuration

```sh
cp -r ~/.config ~/.config.bak
```

### 3. Link the configs into place

Do **not** clone directly into a populated `~/.config`; it will fail or mix with unrelated files. Instead, clone elsewhere and symlink (or copy) the tracked directories:

```sh
for dir in waybar niri schnell-launcher fuzzel foot icons gemini-chat endcord panels wallcycle bin; do
    [ -e "$HOME/.config/$dir" ] && mv "$HOME/.config/$dir" "$HOME/.config/$dir.bak"
    ln -s "$PWD/$dir" "$HOME/.config/$dir"
done
```

Then link the panel daemons into place (symlinks `panels/` sources into
`~/.local/share`, `~/.local/bin`, and `~/.local/lib`; pre-existing real
files are moved aside to `*.bak-<timestamp>`):

```sh
~/.config/panels/install.sh
~/.config/wallcycle/install.sh
~/.config/bin/install.sh
~/.config/icons/install.sh
make -C ~/.config/schnell-launcher release
```

The wallcycle rotation timer is disabled by design (boot/session-start one-shot only); enable it explicitly if you want periodic rotation:

```sh
systemctl --user enable --now wallcycle.timer
```

### 4. Adapt machine-specific values

See [Configuration Notes](#configuration-notes) before launching; several values will not match your system.

### 5. Start niri

Log out and start a niri session from your display manager, or launch it from a TTY.

---

## Components

### Waybar

Floating-island bar providing system stats, clock, timers, drift, a `gitstatus` module (periodic poll, untracked files listed individually, left-click commit/push flow), panel toggles, and power controls: a plain click on the power button toggles the panels power-panel popup, while the scroll/arm/confirm legacy flow remains available. Maintained as its own repository; see the [Waybar README](https://github.com/kpagnivesh2011-png/waybar#readme).

### Niri

Scrollable-tiling compositor configuration covering key bindings, startup commands, and output rules. Recent binds include `Ctrl+Alt+W` (spawn `wallcycle --pick`, the wallpaper picker) and `Ctrl+Alt+Escape` (lock with swaylock, then suspend); the focus ring is disabled. Maintained as its own repository; see the [niri README](https://github.com/kpagnivesh2011-png/niri#readme).

### Fuzzel

The Wayland-native launcher: niri `Mod+F1` and the Waybar launcher buttons spawn it. Schnell (`Alt+A`, `schnell-launcher/` submodule) is the alternate launcher.

### Panels

Drop-down panel daemons — agent-deck, gemini-chat-panel, endcord-foot-panel, the animated power-panel popup (spin/morph hover transfers, outside-click catcher; toggled from the Waybar power button), lyrics-panel, clipboard-panel, and countdown-panel (standalone window managing the Waybar countdown entries, toggled by right-clicking the countdown module). Panel settings (`config.json`) and styling (`style.css`) live in the untracked runtime directories `~/.config/agent-deck/`, `~/.config/gemini-chat-panel/`, `~/.config/endcord-foot-panel/`, `~/.config/clipboard-panel/`, and `~/.config/countdown-panel/`; each daemon recreates them with defaults on first run if absent. The `gemini-chat` TUI application the Gemini panel spawns lives in `panels/gemini-chat/`, symlinked to `~/gemini-chat` by `panels/install.sh` (its config lives in `~/.config/gemini-chat/config.json`, gitignored — only `config.example.json` is tracked). The daemon sources live in the separate [panels](https://github.com/kpagnivesh2011-png/panels) repo, linked into this repo as the `panels/` submodule (initialised by the `--recurse-submodules` clone above); they are in turn symlinked into `~/.local/share/<panel>/` (with launchers in `~/.local/bin/`) by `panels/install.sh` — run that after cloning. The launchers run client commands under `python3 -S` with no GTK import — Gtk/Vte load only in the long-lived daemon process — keeping Waybar toggles near-instant.

### Wallcycle

Standalone wallpaper rotator tracked directly in `wallcycle/`: `bin/wallcycle` picks an image from the folders configured in `wallcycle.conf` (by default `~/Pictures/walls/walls` and `~/Pictures/walls/backgrounds`), scales it (optionally with an ImageMagick clock overlay, under tight `MAGICK_LIMITS`), and applies it via awww/swaybg/hyprpaper; `bin/wallcycle-next` rotates manually. The picker is a native C++/GTK4 binary (`picker/`, Meson build — search-as-you-type filtering, frame-clock slide navigation, disk thumbnail cache; see `picker/README.md` and `wallcycle.md`). `wallcycle --pick` execs it and is bound to `Ctrl+Alt+W` in niri. `install.sh` installs the scripts and picker into `~/.local/bin` and the systemd user units into `~/.config/systemd/user`; the periodic timer stays disabled by design (see Installation).

### Endcord

Only configuration is tracked. The following runtime files are ignored: `*.log`, `*.ndjson`, `detected_apps_cache.json`, and `state_*.json`.

---

## Configuration Notes

Most configs were written for a single machine and contain hard-coded values that you will need to change:

| Value | Where it appears | What to change it to |
|---|---|---|
| `/home/mish` | Absolute paths across several configs | Your own home directory |
| `HDMI-A-1` | Niri output rules | Your monitor name (`niri msg outputs`) |
| `enp1s0` | Waybar network module | Your network interface (`ip link`) |
| hwmon device | Waybar temperature module | Your sensor path under `/sys/class/hwmon/` |
| `~/Pictures/walls/...` | `wallcycle/wallcycle.conf` `[sources]` | Your wallpaper folders (plus the clock fonts named in `clock_filter`, if you keep the overlay) |

To find every occurrence quickly, including inside submodules:

```sh
grep -rnE '/home/mish|HDMI-A-1|enp1s0|hwmon' --exclude-dir=.git .
```

---

## Security

Some helper configs, particularly the JSON files for the Gemini and Agent Deck tooling, may contain credentials or API keys. **Review every tracked file before publishing or sharing this repository.**

```sh
grep -rniE 'api[_-]?key|token|secret|password' --exclude-dir=.git .
```

Prefer environment variables or a secrets manager over committing keys. If a key has ever been committed, rotate it and purge it from history.

---

## Contributing and Extending

To track a new top-level config directory, add it to the allowlist in `.gitignore`; otherwise git will not see it. With the usual ignore-everything-then-allow pattern, that means adding a negation line such as:

```gitignore
!/your-new-directory/
```

Waybar, niri, and panels are separate repositories, so changes to them should be committed there first, then the submodule pointer updated here:

```sh
git add waybar niri panels
git commit -m "Update submodules"
```

Issues and pull requests are welcome.

---

## License

This repository is licensed under the **GNU General Public License v3.0** (GPL-3.0) — see the [`LICENSE`](LICENSE) file in the repository root (added 2026-12-12) and the [GNU GPL v3 text](https://www.gnu.org/licenses/gpl-3.0.html).

This is a copyleft license: you may use, study, share, and modify this configuration, but derivative works distributed to others must also be licensed under GPL-3.0 with their source made available, and the license notices must be kept intact. There is no warranty, as stated in the license.

The `waybar/`, `niri/`, and `panels/` submodules are separate repositories linked from this one; check each of those repositories for its own terms.
