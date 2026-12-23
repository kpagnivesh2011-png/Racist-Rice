# wallcycle

Standalone wallpaper rotator (`~/.local/bin/wallcycle`) that picks an image from configured sources, scales it, optionally renders an ImageMagick clock overlay, and sets the wallpaper via `awww`.

## Schedule (Boot / Session Start Only)

- **At boot / session start:** niri's `spawn-sh-at-startup` runs `systemctl --user start wallcycle.service` (falling back to `~/.local/bin/wallcycle --once`).
- **Periodic timer disabled:** `wallcycle.timer` (the old 5-minute timer) is disabled (`systemctl --user disable --now wallcycle.timer`) and is not started at session start.
- **Manual rotation:** Run `wallcycle --once` (or `wallcycle-next` / `wallcycle --pick`).

## Resource / Age Guard

Automatic runs are skipped (exit 0, logged to stderr/journal as
`wallcycle: skipped (guard): …`) unless all three pass — checked before any
ImageMagick work, with the CPU value from a 1s `/proc/stat` sample:

- at least `guard_min_age_sec` (600s) since the last successful change
  (mtime of `wallcycle-history` / newest applied wallpaper in the cache)
- system CPU busy below `guard_max_cpu_percent` (40%)
- RAM used (`MemTotal − MemAvailable`) below `guard_max_ram_mb` (1700 MB)

Thresholds live in `wallcycle.conf` (`guard_enabled`, `guard_min_age_sec`,
`guard_max_cpu_percent`, `guard_max_ram_mb`; invalid values fall back to the
defaults above). Guarded paths: the boot-service `--once` and automatic
`--loop` ticks (retry next interval). Manual paths bypass it: `--force`,
`--image`, `--pick`, `--render-only`, and `wallcycle-next` (which passes
`--force`; loop SIGUSR1 requests are manual too).

A `--once` run re-checks transient cpu/ram failures every `guard_poll_sec`
(10s) for up to `guard_wait_sec` (240s) before skipping — at boot/login the
machine is saturated (CPU was 91–99% at the first sample on every boot
2026-12-20…22, so a single-shot check never passed and, with the timer
disabled, never retried). An age failure skips immediately. The service
unit's `TimeoutStartSec=600` covers the wait plus the render.

## Resource Limits

To minimize CPU, memory, and I/O impact:

- **ImageMagick (`~/.local/bin/wallcycle`):**
  - `MAGICK_LIMITS = ["-limit", "memory", "16MiB", "-limit", "map", "32MiB", "-limit", "thread", "1"]`
- **Systemd user unit (`~/.config/systemd/user/wallcycle.service`):**
  - `Nice=19`
  - `IOSchedulingClass=idle`
  - `OOMScoreAdjust=1000`
  - `CPUQuota=25%`
  - `MemoryHigh=512M`
  - `MemoryMax=768M`
  - `MemorySwapMax=256M`
  - `TasksMax=32`
  - `TimeoutStartSec=600` (240s guard retry wait + render)
  - Memory limits were 96M/128M/64M until 2026-12-22: at those values a
    4096x2303 PNG render crawled (>600s, timeout-killed; tmpfs pixel-cache
    pages count toward the cgroup) while the same render took ~12s with
    memory limits lifted, so they are now sized to actually fit a render.

## Related Files

- Script: `~/.local/bin/wallcycle`
- Helpers: `~/.local/bin/wallcycle-next`, `~/.local/bin/wallcycle-pick`
- Config: `~/.config/wallcycle/wallcycle.conf`
- Systemd units: `~/.config/systemd/user/wallcycle.service`, `~/.config/systemd/user/wallcycle.timer`
- Session startup: niri `spawn-sh-at-startup` in `~/.config/niri/config.kdl`
- State & history: `~/.local/state/wallcycle/wallcycle-history`
- Cache: `~/.cache/wallcycle/wallpaper/`

## Backups (2026-12-05)

Originals before switching to boot-only and adding tight resource limits are saved in:
`~/.local/state/wallcycle/backup-20261205/` (`wallcycle`, `wallcycle.service`, `wallcycle.timer`, `start.sh`).

To re-enable the 5-minute timer later:
```sh
systemctl --user enable --now wallcycle.timer
```

## Picker Rebuild (C++, 2026-12-12)

`wallcycle-pick` was rebuilt from Python/GTK4 to a native C++/GTK4 binary
(source: `~/.config/wallcycle/picker/`, Meson build). CLI contract unchanged:
`wallcycle --pick` and niri `Ctrl+Alt+W` both invoke it the same way.

Key changes vs the Python picker:

- No polling waits: texture arrivals are callbacks and navigation is
  frame-clock driven; side panes fade in on decode instead of gating slides.
  Rapid arrow presses accumulate in a pure `NavReducer` and always land on
  the exact desired image (unit-tested in `tests/test_logic.cpp`).
- Panes are baked once (rounded corners + shadow) via `Gsk.CairoRenderer`
  and cache-composited per frame — no Cairo page re-renders per navigation.
- Disk JPEG thumbnail cache at `~/.cache/wallcycle-pick/v1/`; priority
  decode pool sized cores−1. Images are read directly from
  `wallcycle.conf` (subprocess `--list` only as fallback).
- Build: `meson setup build --wipe && ninja -C build && meson test -C build`,
  then `install -s build/wallcycle-pick ~/.local/bin/wallcycle-pick`.
  Single-TU compile takes ~25–45s on this 2-core machine.
- Env smoke hooks: `WALLCYCLE_PICKER_DEBUG=1` (state traces),
  `WALLCYCLE_PICKER_AUTOQUIT_MS=<n>` (timed close without applying).
- Search (added 2026-12-12): typing filters filenames live (case-insensitive
  token match) with a small top-centre pill (`query · n/total`, or
  `0 results` with panes blanked); Left/Right + keypad arrows and
  mouse-wheel/touchpad scrolling loop within matches only.
  Backspace edits, Esc clears search first, second Esc closes.

Rollback to the Python picker: restore from
`~/.local/state/wallcycle/backup-20261211-225055-picker-rebuild/`
(see `RESTORE.md` there). The niri `Ctrl+Alt+W` bind and focus-ring-off
change are in `~/.config/niri/config.kdl` (uncommitted in the niri
submodule at time of writing).
