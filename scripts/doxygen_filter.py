#!/usr/bin/env python3
##
# @file        scripts/doxygen_filter.py
# @brief       Doxygen input filter converting hash-comment Doxygen headers into C-style docblocks.
# @author      John S. Durham
# @date        2026-12-10
# @version     0.2.0-alpha
# @copyright   GNU General Public License v3.0 (GPL-3.0)
# @details     Allows Doxygen to index CMake, Shell, YAML, TOML, and Python file headers
#              uniformly alongside C++20 headers and sources without syntax errors.
##

import os
import sys


def main() -> int:
    if len(sys.argv) < 2:
        return 0
    path = sys.argv[1]
    _, ext = os.path.splitext(path)
    base = os.path.basename(path)

    with open(path, "r", encoding="utf-8", errors="replace") as fh:
        lines = fh.readlines()

    # Pass C/C++/JS/CSS/Markdown through untouched
    if ext in {".hpp", ".cpp", ".h", ".c", ".js", ".css", ".md"}:
        sys.stdout.writelines(lines)
        return 0

    # Convert top hash-comment Doxygen block into a C-style /** ... */ comment for Doxygen
    if ext in {".sh", ".py", ".toml", ".yml", ".yaml", ".txt"} or base == "CMakeLists.txt":
        out = ["/**\n"]
        in_header = False
        for line in lines:
            stripped = line.strip()
            if stripped.startswith("#!"):
                continue
            if stripped == "##":
                if not in_header:
                    in_header = True
                    continue
                break
            if in_header and stripped.startswith("#"):
                out.append(" * " + stripped.lstrip("#").lstrip() + "\n")
            elif in_header:
                break
        out.append(" */\n")
        sys.stdout.writelines(out)
        return 0

    sys.stdout.writelines(lines)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
