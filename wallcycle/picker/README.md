# wallcycle-pick (C++/GTK4)

Native rebuild of the Python wallcycle wallpaper picker. Same CLI contract:
`wallcycle --pick` execve()s this binary (installed at
`~/.local/bin/wallcycle-pick`), Left/Right navigate the 3-pane panorama,
Enter applies (`wallcycle --image <path>` spawned detached), Esc closes.

Search: typing printable characters filters live (case-insensitive,
whitespace-separated tokens must all appear in the filename) and shows a
small pill at the top centre with the query and match position
(`north · 1/4`, or `0 results` with panes blanked). Left/Right (including
keypad arrows) and mouse-wheel/touchpad scrolling loop within the matches
only. Backspace edits, Esc first clears the search (second Esc closes).
Ctrl/Alt/Super+letter shortcuts are not treated as text.

Design notes:

- One custom GTK widget drawing cached GSK nodes. Each pane (rounded
  corners + soft shadow) is baked to a texture once on arrival via
  `Gsk.CairoRenderer`; animation frames only composite textures with
  transform/opacity nodes. No per-frame widget snapshots, no polling timers.
- Decode: priority worker pool (cores−1, capped at 2) with a disk JPEG
  thumbnail cache at `~/.cache/wallcycle-pick/v1/` (keyed by path+size+mtime),
  so repeat views skip full-size 4K decodes. Memory caches are LRU-bounded.
- Navigation presses accumulate in a pure `NavReducer` (`pick_logic.hpp`,
  unit-tested in `tests/test_logic.cpp`): rapid presses during a slide
  retarget/accelerate the running segment, never get dropped, and the
  picker always lands exactly on the desired index.
- Images are read directly from `~/.config/wallcycle/wallcycle.conf`
  sources (no `wallcycle --list` subprocess on the normal path; subprocess
  fallback only if the direct scan finds nothing). Start index is the last
  line of `~/.local/state/wallcycle/wallcycle-history`.

## Build

```sh
cd ~/.config/wallcycle/picker
meson setup build --wipe   # first time only
ninja -C build             # single TU; ~25-45s on the 2-core Bay Trail box
meson test -C build        # pure-logic tests
install -s -m 755 build/wallcycle-pick ~/.local/bin/wallcycle-pick
```

## Debug / smoke hooks (env, unset in normal use)

- `WALLCYCLE_PICKER_DEBUG=1` — state-machine traces on stderr
  (navigate / start_segment / finish_segment).
- `WALLCYCLE_PICKER_AUTOQUIT_MS=<n>` — close without applying after n ms.
- `WALLCYCLE_BIN` — wallcycle binary for `--list` fallback and `--image`
  apply (set automatically by `wallcycle --pick`).
- `WALLCYCLE_CONF` — alternate wallcycle.conf path.

## Rollback

The original Python picker is backed up at
`~/.local/state/wallcycle/backup-20261211-225055-picker-rebuild/`
(see its `RESTORE.md`).
