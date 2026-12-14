#!/usr/bin/env bash
##
# @file        scripts/check_headers.sh
# @brief       Verify mandatory Doxygen file headers across OrdnanceComms
# @author      John S. Durham
# @date        2026-12-14
# @version     0.2.0-alpha
# @copyright   GNU General Public License v3.0 (GPL-3.0)
# @details     Scans repository source, build, script, and doc files for the
#              standard @author John S. Durham Doxygen block while ignoring
#              build directories, third-party vendor caches, runtime ini files,
#              binary assets, and debhelper staging artifacts.
##

set -euo pipefail

ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
cd "$ROOT_DIR"

MISSING=0

while IFS= read -r -d '' file; do
  rel="${file#./}"

  case "$rel" in
    .git/*|vendor/*|third_party/*|build/*|build-*/*|obj-*/*|docs/api/*|assets/raw/*|assets/icons/*|assets/logo/*|assets/macos/*|assets/social-preview.png|docs/assets/*|LICENSE|.gitignore|.gitattributes|imgui.ini)
      continue
      ;;
    debian/*.debhelper|debian/*.debhelper.log|debian/*-stamp|debian/*.substvars|debian/files|debian/.debhelper/*|debian/tmp/*|debian/ordnance-comms/*|debian/changelog|debian/compat|debian/control|debian/copyright|debian/*.install|debian/*.service)
      continue
      ;;
    *.png|*.jpg|*.jpeg|*.webp|*.ico|*.icns|*.svg|*.deb|*.tar.gz|*.dmg|*.sqlite|*.db|*.ini)
      continue
      ;;
  esac

  if ! grep -q "@author[[:space:]]\+John S\. Durham" "$rel"; then
    echo "[MISSING HEADER] $rel"
    MISSING=$((MISSING + 1))
  fi
done < <(find . -type f -print0)

if [ "$MISSING" -gt 0 ]; then
  echo "[FAIL] $MISSING file(s) missing mandatory Doxygen header (@author John S. Durham)."
  exit 1
fi

echo "[PASS] All checked files contain mandatory Doxygen headers."
