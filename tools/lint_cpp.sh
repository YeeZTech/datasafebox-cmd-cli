#!/usr/bin/env bash
set -euo pipefail

ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
BUILD_DIR="${BUILD_DIR:-${ROOT_DIR}/build}"

if ! command -v clang-tidy >/dev/null 2>&1; then
  echo "clang-tidy not found. Please install clang-tidy first." >&2
  exit 1
fi

if [[ ! -f "${BUILD_DIR}/compile_commands.json" ]]; then
  echo "compile_commands.json not found in ${BUILD_DIR}." >&2
  echo "Run CMake configure first, for example:" >&2
  echo "  cmake -S ${ROOT_DIR} -B ${BUILD_DIR} -DOPENBAO_SERVICE_URL=http://127.0.0.1:8200" >&2
  exit 1
fi

mapfile -t CPP_FILES < <(rg --files "${ROOT_DIR}/src" -g '*.cpp' | sort)

if [[ "${#CPP_FILES[@]}" -eq 0 ]]; then
  echo "No C++ source files found under src/."
  exit 0
fi

status=0
for cpp_file in "${CPP_FILES[@]}"; do
  if ! clang-tidy -p "${BUILD_DIR}" \
      --warnings-as-errors='*' \
      "${cpp_file}"; then
    status=1
  fi
done

exit "${status}"
