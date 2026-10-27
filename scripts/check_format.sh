#!/usr/bin/env bash
set -euo pipefail

if ! command -v clang-format >/dev/null 2>&1; then
    echo "ERROR: clang-format is required for format checking" >&2
    exit 1
fi

find include src tests scripts \( -name "*.h" -o -name "*.hpp" -o -name "*.cpp" \) | xargs clang-format --dry-run --Werror
