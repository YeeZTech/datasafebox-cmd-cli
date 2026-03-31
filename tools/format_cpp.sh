#!/usr/bin/env bash
set -euo pipefail

ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
SOURCE_DIRS=("${ROOT_DIR}/src" "${ROOT_DIR}/test")

if ! command -v clang-format >/dev/null 2>&1; then
  echo "clang-format not found. Please install clang-format first." >&2
  exit 1
fi

if command -v rg >/dev/null 2>&1; then
  mapfile -t CPP_FILES < <(rg --files "${SOURCE_DIRS[@]}" -g '*.cpp' -g '*.h' -g '*.hpp' | sort)
else
  mapfile -t CPP_FILES < <(
    find "${SOURCE_DIRS[@]}" -type f \( -name '*.cpp' -o -name '*.h' -o -name '*.hpp' \) | sort
  )
fi

if [[ "${#CPP_FILES[@]}" -eq 0 ]]; then
  echo "No C++ source files found under ${SOURCE_DIRS[*]}."
  exit 0
fi

clang-format -i "${CPP_FILES[@]}"
echo "Formatted ${#CPP_FILES[@]} files under ${SOURCE_DIRS[*]}."
