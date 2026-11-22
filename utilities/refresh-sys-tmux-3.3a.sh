#!/usr/bin/env bash
# Purpose: Refresh sys-tmux-3.3a.zip on toolchain-bb10 (conf + wrapper); copy to berrycore/packages.
# Usage:   bash utilities/refresh-sys-tmux-3.3a.sh
# Effects: external (SSH to toolchain-bb10)

set -euo pipefail
REMOTE='ssh -o ConnectTimeout=20 toolchain-bb10'
$REMOTE 'test -f /root/BerryCore/ports/sys-tmux-3.3a.zip'
SCRIPT_DIR="$(cd "$(dirname "$0")" && pwd)"
# Same logic as inline refresh on toolchain — keep in sync with share/tmux/berrycore-qnx.conf below.
$REMOTE bash -s <<'REMOTE'
set -euo pipefail
WORKDIR=/tmp/tmux-port-refresh
ZIP=/root/BerryCore/ports/sys-tmux-3.3a.zip
rm -rf "$WORKDIR" && mkdir -p "$WORKDIR"
cd "$WORKDIR" && unzip -q "$ZIP"

cat > share/tmux/berrycore-qnx.conf <<'CONF'
# BerryCore QNX — tmux 3.3a.3 (auto-loaded unless ~/.tmux.conf exists)

set -g history-limit 250
set -sg escape-time 0
set -g aggressive-resize off
set -g focus-events off
set -g status-interval 60
set -g default-terminal "qnx"
setw -g mode-keys vi
set -g monitor-activity off
setw -g monitor-activity off
set -g visual-activity off
set -g visual-bell off
set -g bell-action none
set -g renumber-windows on
set -g set-titles off
set -g mouse off
set -g assume-paste-time 0
set -g display-panes-time 2000
set -as terminal-overrides 'xterm*:smcup@:rmcup@:Ms@'
set -as terminal-overrides 'screen*:smcup@:rmcup@'
set -as terminal-overrides 'ansi*:smcup@:rmcup@'
set -as terminal-overrides 'qnx*:smcup@:rmcup@'
CONF

cat > bin/tmux <<'WRAP'
#!/bin/sh
# tmux wrapper for QNX (BerryCore)

SCRIPT_DIR="$(cd "$(dirname "$0")" && pwd)"
export LD_LIBRARY_PATH="$SCRIPT_DIR/../lib${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}"

export LC_ALL="${LC_ALL:-C}"
export LANG="${LANG:-C}"

case "${TERM:-}" in
  ""|dumb|unknown) export TERM=qnx ;;
esac

if [ -z "${SHELL:-}" ]; then
    if [ -x "/accounts/1000/shared/misc/berrycore/bin/bash" ]; then
        export SHELL="/accounts/1000/shared/misc/berrycore/bin/bash"
    elif [ -x "$SCRIPT_DIR/bash" ]; then
        export SHELL="$SCRIPT_DIR/bash"
    elif [ -x "$HOME/berrycore/bin/bash" ]; then
        export SHELL="$HOME/berrycore/bin/bash"
    else
        export SHELL="/bin/sh"
    fi
fi

BC_ROOT=""
if [ -n "${BERRYCORE_ROOT:-}" ] && [ -d "$BERRYCORE_ROOT/bin" ]; then
    BC_ROOT="$BERRYCORE_ROOT"
elif [ -d "/accounts/1000/shared/misc/berrycore/bin" ]; then
    BC_ROOT="/accounts/1000/shared/misc/berrycore"
elif [ -d "$SCRIPT_DIR/../bin" ] && [ -f "$SCRIPT_DIR/tmux.bin" ]; then
    BC_ROOT="$(cd "$SCRIPT_DIR/.." && pwd)"
fi

if [ -n "$BC_ROOT" ]; then
    export TMUX_TMPDIR="$BC_ROOT/var/tmux"
else
    export TMUX_TMPDIR="${TMUX_TMPDIR:-$HOME/t}"
fi
mkdir -p "$TMUX_TMPDIR" 2>/dev/null
chmod 700 "$TMUX_TMPDIR" 2>/dev/null

if [ -z "${TMUX_NO_BC_CONF:-}" ] && [ ! -f "$HOME/.tmux.conf" ] && [ -f "$SCRIPT_DIR/../share/tmux/berrycore-qnx.conf" ]; then
  set -- -f "$SCRIPT_DIR/../share/tmux/berrycore-qnx.conf" "$@"
fi

exec "$SCRIPT_DIR/tmux.bin" "$@"
WRAP
chmod 755 bin/tmux

rm -f "$ZIP"
( cd "$WORKDIR" && zip -qr "$ZIP" . )
cp -a "$ZIP" /root/BerryCore/berrycore/packages/sys-tmux-3.3a.zip
echo "OK: $ZIP ($(wc -c < "$ZIP") bytes)"
REMOTE