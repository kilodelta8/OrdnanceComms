#!/usr/bin/env bash
##
# @file        scripts/check_headers.sh
# @brief       Repository-wide Doxygen file header compliance verifier for OrdnanceComms.
# @author      John S. Durham
# @date        2026-12-10
# @version     0.2.0-alpha
# @copyright   GNU General Public License v3.0 (GPL-3.0)
# @details     Scans every tracked/project file (excluding build/, vendor/, .git/, LICENSE,
#              and strict machine-format Debian metadata files like compat/changelog) and
#              verifies presence of "@author      John S. Durham" and "@file".
##

set -euo pipefail

ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
MISSING=0
CHECKED=0

while IFS= read -r -d '' file; do
    rel="${file#${ROOT_DIR}/}"

    # Skip generated build artifacts, VCS internals, binary media assets, license text, and strict Debian parser files
    case "${rel}" in
        .git/*|build/*|vendor/*|docs/api/*|dist/*|obj-*/*|debian/tmp/*|debian/ordnance-comms/*|debian/.debhelper/*|debian/files|debian/*.substvars|debian/*-stamp|debian/*.log|LICENSE|debian/compat|debian/changelog|debian/copyright|debian/control|debian/ordnance-comms.install|*.png|*.jpg|*.jpeg|*.gif|*.ico|*.icns|*.webp|*.pdf|*.ttf|*.otf)
            continue
            ;;
    esac

    CHECKED=$((CHECKED + 1))
    if ! grep -q "@author      John S. Durham" "${file}" || ! grep -q "@file" "${file}"; then
        echo "[MISSING HEADER] ${rel}"
        MISSING=$((MISSING + 1))
    fi
done < <(find "${ROOT_DIR}" -type f -not -path '*/.git/*' -not -path '*/build/*' -not -path '*/vendor/*' -not -path '*/docs/api/*' -not -path '*/dist/*' -not -path '*/obj-*/*' -not -path '*/debian/tmp/*' -not -path '*/debian/ordnance-comms/*' -not -path '*/debian/.debhelper/*' -print0 | sort -z)

if [[ "${MISSING}" -gt 0 ]]; then
    echo "[FAIL] ${MISSING} file(s) missing mandatory Doxygen header (@author      John S. Durham)."
    exit 1
fi

echo "[PASS] Verified standardized Doxygen headers across ${CHECKED} repository files."
