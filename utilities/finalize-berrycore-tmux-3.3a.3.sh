#!/usr/bin/env bash
# Purpose: Ship working tmux 3.3a.3 port in BerryCore (PACKAGES, CATALOG, CHANGELOG, berrycore.zip).
# Usage:   bash utilities/refresh-sys-tmux-3.3a.sh   # refresh port zip first
#          bash utilities/finalize-berrycore-tmux-3.3a.3.sh
# Effects: external (toolchain-bb10)

set -euo pipefail
AGENT_DIR="$(cd "$(dirname "$0")/.." && pwd)"
bash "$AGENT_DIR/utilities/refresh-sys-tmux-3.3a.sh"

ssh toolchain-bb10 'bash -s' <<'REMOTE'
set -euo pipefail
ROOT=/root/BerryCore
cd "$ROOT"
ZIP=sys-tmux-3.3a.zip
SIZE=$(du -h "ports/$ZIP" | awk '{print $1}')
PKG_DESC='tmux 3.3a QNX: qnx terminfo, TMUX_TMPDIR under BerryCore, no history-size'

cp -f "ports/$ZIP" "berrycore/packages/$ZIP"

# ports/PACKAGES: name|cat|ver|size|desc|file|deps
TMUX_LINE="tmux|sys|3.3a.3|${SIZE}|${PKG_DESC}|${ZIP}|none"
if grep -q '^tmux|' ports/PACKAGES; then
  sed -i "/^tmux|/c\\${TMUX_LINE}" ports/PACKAGES
else
  echo "$TMUX_LINE" >> ports/PACKAGES
fi

# berrycore/CATALOG: name|category|description
if [ -f berrycore/CATALOG ] && grep -q '^tmux|' berrycore/CATALOG; then
  sed -i '/^tmux|/c\tmux|sys|Terminal multiplexer 3.3a.3 — QNX qnx terminfo, berrycore-qnx.conf (qpkg install tmux)' berrycore/CATALOG
fi

VER=$(cat berrycore/VERSION)
NEW=0.90.3
if [ "$VER" = "0.90.2" ]; then
  echo "$NEW" > berrycore/VERSION
fi

TS=$(date -u +%Y-%m-%d)
if ! grep -q '3.3a.3' CHANGELOG.md 2>/dev/null; then
  cat >> CHANGELOG.md <<EOF

## [${NEW}] - ${TS}

### Fixed
- **tmux 3.3a.3** (\`${ZIP}\`): QNX \`default-terminal qnx\`, stable \`TMUX_TMPDIR\`, drop invalid \`history-size\`, lighter multi-window defaults (verified 3F7B).

EOF
fi

bash utilities/package.sh

echo "=== verify ==="
grep '^tmux|' ports/PACKAGES
test -f berrycore/packages/$ZIP
unzip -p ports/$ZIP share/tmux/berrycore-qnx.conf | grep -q 'default-terminal "qnx"'
unzip -p ports/$ZIP bin/tmux | grep -q 'TERM=qnx'
echo "OK: BerryCore $(cat berrycore/VERSION) + tmux 3.3a.3"
REMOTE