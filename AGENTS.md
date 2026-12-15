# AGENTS.md — Racist-Rice (`~/.config`)

## Where to commit

**This folder is the Racist-Rice repo** (`kpagnivesh2011-png/Racist-Rice`, branch `master`, remote `origin`).
Commit files tracked *directly* here only:

- `README.md`, `.gitignore`, `.gitmodules`, `AGENTS.md`
- `fuzzel/` — `fuzzel.ini`
- `foot/` — `foot.ini` terminal configuration
- `icons/` — `claude-cursors.tar.xz` cursor-theme archive; `icons/install.sh` extracts it into `~/.local/share/icons`
- `endcord/` — Endcord `config.ini`/version (`profiles.json` with Discord tokens and `summaries.json` are gitignored/untracked; runtime caches/logs ignored)
- `gemini-chat/config.example.json` — template for the gemini-chat app config; the real `config.json` (contains the API key) is gitignored/untracked — never copy it into the repo
- `wallcycle/` — wallpaper rotator + C++ picker (`bin/`, `picker/`, `systemd/` units, `wallcycle.conf`); run `wallcycle/install.sh` after cloning to install into `~/.local/bin` + `~/.config/systemd/user`
- `bin/` — session scripts called by the niri/waybar configs (`gamma-step`, `niri-clipboard-watch`, `niri-run-or-raise`, `niri-workspace-alternate`); run `bin/install.sh` after cloning to symlink them into `~/.local/bin`. Personal scripts and binaries in `~/.local/bin` stay untracked. (`gamma-step` state lives in `~/.local/state/gamma-step/`, not in this repo.)

Do **not** commit submodule contents in this repo. For those, commit inside the
submodule, push it, then bump its gitlink here in a separate commit
(`git add <submodule> && git commit`).

## Current hierarchy

```
Racist-Rice (~/.config)                        <- you are here
├── fuzzel/          tracked directly
├── foot/            tracked directly
├── icons/           tracked directly (claude-cursors archive; install.sh extracts theme)
├── endcord/         tracked directly
├── gemini-chat/     tracked directly (config.example.json only; real config.json gitignored; app source is in panels/)
├── wallcycle/       tracked directly (rotator + C++ picker source; install.sh -> ~/.local/bin)
├── bin/             tracked directly (session scripts; install.sh symlinks into ~/.local/bin)
├── waybar/          SUBMODULE -> kpagnivesh2011-png/waybar
├── niri/            SUBMODULE -> kpagnivesh2011-png/niri
├── schnell-launcher/ SUBMODULE -> kpagnivesh2011-png/Schnell-launcher (build with `make release`; Alt+A bind)
└── panels/          SUBMODULE -> kpagnivesh2011-png/panels
    ├── agent-deck/          panel daemon
    ├── gemini-chat-panel/   panel daemon (+ panel_core.py)
    ├── endcord-foot-panel/  panel daemon
    ├── power-panel/         panel daemon
    ├── lyrics-panel/        panel daemon (+ panel_core.py)
    ├── clipboard-panel/     panel daemon
    ├── countdown-panel/     panel daemon + pure-logic tests
    ├── lib/                 shared dropdown_panels.py
    ├── bin/                 launchers
    ├── tests/               no-GTK client-path tests
    └── gemini-chat/         gemini-chat TUI app (symlinked as ~/gemini-chat)
```

## Untracked runtime dirs (do not commit)

`~/.config/agent-deck/`, `~/.config/gemini-chat-panel/`, `~/.config/endcord-foot-panel/`,
`~/.config/clipboard-panel/`, `~/.config/countdown-panel/`
hold live panel `config.json`/`style.css`. They are intentionally **not** tracked;
each daemon recreates defaults on first run if absent. `panels/install.sh` symlinks
panel sources into `~/.local/share|bin|lib` and `~/gemini-chat`.

## Notes

- Fresh clone: `git clone --recurse-submodules https://github.com/kpagnivesh2011-png/Racist-Rice.git`, then run `panels/install.sh`, `wallcycle/install.sh`, `bin/install.sh`, and `icons/install.sh`; build Schnell with `make -C schnell-launcher release` for the `Alt+A` bind.
- Git identity is set locally in this repo only (`mish <mish@localhost>`). Submodule
  clones may not inherit it — set the same locally there if a commit fails with
  "author identity unknown". Don't set it globally.
