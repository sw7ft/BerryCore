# tmux on BerryCore (QNX / BB10)

## What we ship

| Item | Detail |
|------|--------|
| Port | `sys-tmux-3.3a.zip` / `qpkg install tmux` |
| Catalog | **3.3a.3** (lighter conf: 250 history, mouse off, status 60s, ansi overrides) |
| Version | **3.3a** (2025-10-27) |
| Binary | `bin/tmux` → wrapper, `bin/tmux.bin` **~734KB** ARM PIE, **not stripped** |
| Bundled | **libevent 2.1** (several duplicate `.so` names in zip — harmless but ~3MB) |
| System | **libncursesw.so.1** (QNX, not vendored) |
| Wrapper | `LD_LIBRARY_PATH`, `LC_ALL=C`, `TMUX_TMPDIR=$BC_ROOT/var/tmux`, `SHELL` → BerryCore **bash** |
| `TERM` | Defaults to **`qnx`** when `TERM` is empty/`dumb`; **`default-terminal "qnx"`** matches QNX terminfo — does not override Term49 `xterm` |

Legacy **`berrycore/packages/tmux-2.0.zip`** is an old **source tree**, not the runtime port; ignore for device behaviour.

## Why lag / glitches after ~3–4 windows

Likely **stack of QNX + Term49 + tmux 3.3a defaults**, not a single bug:

1. **Scrollback per pane** — default **2000 lines × N panes** adds RAM and redraw work (tmux issue [#2551](https://github.com/tmux/tmux/issues/2551) pattern: sluggish after many panes/windows fill history).
2. **`TERM` / terminfo** — README pushes **`ansi`**; Term49 often uses **`xterm`** / **`xterm-256color`**. Mismatch between **outer client** term and **`default-terminal`** inside panes causes redraw oddities and “random” display bugs on limited QNX terminfo.
3. **Slow terminal back-pressure** — if the client cannot absorb output, tmux uses **periodic full redraws** (`client_discarded` grows). Feels like lag with multiple busy panes ([tmux/wezterm discussion](https://github.com/wezterm/wezterm/issues/999)).
4. **ARM + libevent + many PTYs** — each window/pane is a fork + pty; **3.3a** is heavier than 2.x; **unstripped** binary does not help.
5. **Multiple tmux servers** — if **`$HOME` differs** (Term49 vs SSH), `~/t` sockets split sessions and feel “buggy”. **3.3a.2** wrapper pins **`TMUX_TMPDIR`** to **`$BERRYCORE_ROOT/var/tmux`** (default install: `/accounts/1000/shared/misc/berrycore/var/tmux`).
6. **Bad bundled option** — **`set -g history-size`** is **not valid in tmux 3.3** (only **`history-limit`**). The old **3.3a.1** conf could spam unknown-option errors on every start.

## On-device checks (when SSH works)

```sh
tmux -V
echo "outer TERM=$TERM"
tmux display -p 'discarded=#{client_discarded} width=#{client_width}'
pgrep -l tmux
ls -la ~/t/
```

If **`client_discarded`** increases while typing in another pane → terminal/tmux back-pressure; reduce output (fewer `tail -f`, smaller history) or use a faster client.

## Mitigations (try on Passport)

Put in **`~/.tmux.conf`** (or we can bundle as BerryCore defaults in a future port rev):

Shipped as **`share/tmux/berrycore-qnx.conf`** (auto `-f` unless `~/.tmux.conf` exists). Refresh: `utilities/refresh-sys-tmux-3.3a.sh`; deploy 3F7B: `utilities/deploy-sys-tmux-3f7b.sh`.

After upgrade on device:

```sh
tmux kill-server
rm -rf ~/t/* /accounts/1000/shared/misc/berrycore/var/tmux/*
```

**Before starting tmux** (Term49):

```sh
export TERM=xterm   # or screen — match what QNX terminfo actually has
# do not copy old snippets with history-size into ~/.tmux.conf
```

Kill stale servers after bugs:

```sh
tmux kill-server   # drops all sessions
rm -rf ~/t/*       # if sockets wedged
```

## Build / port gaps (toolchain)

- No rebuild script in repo path found; port is a **prebuilt zip** only.
- **Improvements for next port bump** (`sys-tmux-3.3a.1` or 3.4):
  - Ship **`share/tmux/berrycore-qnx.conf`** + wrapper `tmux.bin -f …` (unless `~/.tmux.conf` exists).
  - **Strip** `tmux.bin`; dedupe libevent copies in zip.
  - Document **outer TERM** vs `default-terminal`; bundle minimal **screen** / **xterm** terminfo if missing on device.
  - Optional: test **tmux 3.4** / compile with `-O2` and QNX-specific `configure` notes.

## Open

- Reproduce on **3F7B** with Term49: 4 windows, measure `client_discarded`, CPU (`pidin`/`top`), and whether lag tracks **history-limit**.
- Decide catalog **patch release** vs wait for next BerryCore core version.