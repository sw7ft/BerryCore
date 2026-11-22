#!/usr/bin/env bash
# Purpose: Push refreshed sys-tmux-3.3a.zip to Passport 3F7B BerryCore install.
# Usage:   bash utilities/refresh-sys-tmux-3.3a.sh   # on toolchain first
#          bash utilities/deploy-sys-tmux-3f7b.sh
# Effects: external (SSH)

set -euo pipefail
AGENT_DIR="$(cd "$(dirname "$0")/.." && pwd)"
SSH_3F7B="$AGENT_DIR/utilities/passport-3f7b-ssh.sh"
ZIP_LOCAL="$(mktemp)"
trap 'rm -f "$ZIP_LOCAL"' EXIT

ssh -o ConnectTimeout=20 toolchain-bb10 'cat /root/BerryCore/ports/sys-tmux-3.3a.zip' > "$ZIP_LOCAL"

"$SSH_3F7B" -- 'mkdir -p /accounts/1000/shared/misc/berrycore/packages /accounts/1000/shared/misc/berrycore/var/tmux'
"$SSH_3F7B" -- 'cat > /tmp/sys-tmux-3.3a.zip' < "$ZIP_LOCAL"

"$SSH_3F7B" -- /bin/sh -s <<'REMOTE'
set -e
BC=/accounts/1000/shared/misc/berrycore
cp /tmp/sys-tmux-3.3a.zip "$BC/packages/"
cd "$BC" && unzip -o -q /tmp/sys-tmux-3.3a.zip
chmod 755 bin/tmux
. "$BC/env.sh" 2>/dev/null || true
"$BC/bin/tmux" kill-server 2>/dev/null || true
rm -rf ~/t/* "$BC/var/tmux"/* 2>/dev/null || true
mkdir -p "$BC/var/tmux"
chmod 700 "$BC/var/tmux"
"$BC/bin/tmux" -V
grep 'default-terminal' share/tmux/berrycore-qnx.conf
echo "deployed to $BC"
REMOTE