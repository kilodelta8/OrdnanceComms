#!/usr/bin/env bash
##
# @file        scripts/build_assets.sh
# @brief       Shell wrapper executing the OrdnanceComms Pillow asset conversion & verification pipeline.
# @author      John S. Durham
# @date        2026-12-10
# @version     0.2.0-alpha
# @copyright   GNU General Public License v3.0 (GPL-3.0)
# @details     Automatically locates a Python 3 interpreter with Pillow (system python3 or
#              optional local .venv-assets / /tmp/ordnance_pil_venv) and runs scripts/build_assets.py.
##

set -euo pipefail

ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
PY_BIN="${ORDNANCE_PYTHON:-}"

if [[ -z "${PY_BIN}" ]]; then
    for cand in \
        "${ROOT_DIR}/.venv-assets/bin/python3" \
        "/tmp/ordnance_pil_venv/bin/python3" \
        "$(command -v python3 || true)"; do
        if [[ -n "${cand}" && -x "${cand}" ]] && "${cand}" -c "import PIL" >/dev/null 2>&1; then
            PY_BIN="${cand}"
            break
        fi
    done
fi

if [[ -z "${PY_BIN}" ]]; then
    echo "[ERROR] Python 3 with Pillow (PIL) is required. Install python3-pil (Ubuntu) or pip install pillow." >&2
    exit 1
fi

exec "${PY_BIN}" "${ROOT_DIR}/scripts/build_assets.py" "$@"
