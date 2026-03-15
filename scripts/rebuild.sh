#!/usr/bin/env bash
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
PROJECT_ROOT="$(cd "${SCRIPT_DIR}/.." && pwd)"
BUILD_DIR="${PROJECT_ROOT}/build"
BUILD_TYPE="${BUILD_TYPE:-Release}"

if [[ -n "${JOBS:-}" ]]; then
  PARALLEL_ARGS=(--parallel "${JOBS}")
else
  PARALLEL_ARGS=(--parallel)
fi

echo "[rebuild] Project root: ${PROJECT_ROOT}"
echo "[rebuild] Build dir: ${BUILD_DIR}"
echo "[rebuild] Build type: ${BUILD_TYPE}"

echo "[rebuild] Removing old build directory..."
rm -rf "${BUILD_DIR}"

echo "[rebuild] Configuring CMake..."
cmake -S "${PROJECT_ROOT}" -B "${BUILD_DIR}" -DCMAKE_BUILD_TYPE="${BUILD_TYPE}"

echo "[rebuild] Building all targets..."
cmake --build "${BUILD_DIR}" "${PARALLEL_ARGS[@]}"

echo "[rebuild] Done."
