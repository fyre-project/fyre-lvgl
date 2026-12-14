#!/usr/bin/env bash
set -euo pipefail

ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
TCK_DIR="${FYRE_TCK_DIR:-${ROOT_DIR}/../fyre-tck}"
BUILD_DIR="${FYRE_LVGL_TCK_BUILD_DIR:-${ROOT_DIR}/build}"

if [[ ! -d "${TCK_DIR}/fixtures" ]]; then
    echo "ERROR: FYRE_TCK_DIR fixtures not found at: ${TCK_DIR}/fixtures" >&2
    exit 1
fi

GENERATOR_ARGS=()
if command -v ninja >/dev/null 2>&1; then
    GENERATOR_ARGS=(-G Ninja)
fi

cmake -S "${ROOT_DIR}" -B "${BUILD_DIR}" "${GENERATOR_ARGS[@]}" \
    -DCMAKE_BUILD_TYPE=Debug \
    -DBUILD_TESTING=ON \
    -DFYRE_TCK_DIR="${TCK_DIR}" >/dev/null

cmake --build "${BUILD_DIR}" --target fyre_lvgl_tck_test --parallel >/dev/null

FYRE_TCK_DIR="${TCK_DIR}" "${BUILD_DIR}/fyre_lvgl_tck_test"
