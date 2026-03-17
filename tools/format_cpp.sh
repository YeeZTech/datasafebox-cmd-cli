#!/usr/bin/env bash
set -euo pipefail

ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"

if ! command -v clang-format >/dev/null 2>&1; then
  echo "clang-format not found. Please install clang-format first." >&2
  exit 1
fi

mapfile -t CPP_FILES < <(rg --files "${ROOT_DIR}/src" -g '*.cpp' -g '*.h' -g '*.hpp' | sort)

if [[ "${#CPP_FILES[@]}" -eq 0 ]]; then
  echo "No C++ source files found under src/."
  exit 0
fi

clang-format -i "${CPP_FILES[@]}"
echo "Formatted ${#CPP_FILES[@]} files under src/."
