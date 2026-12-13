#!/usr/bin/env bash
set -euo pipefail

ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
BUILD_DIR="${FYRE_BUILD_DIR:-${ROOT_DIR}/build}"
BUILD_TYPE="${FYRE_BUILD_TYPE:-Debug}"

CMD="${1:-run}"
if [[ $# -gt 0 ]]; then
    shift
fi

ROUTE="/counter"
TARGET="desktop-sim"
WIDTH=""
HEIGHT=""
OUT_PNG="/tmp/fyre-lvgl-screenshot.png"
EXTRA_ARGS=()

while [[ $# -gt 0 ]]; do
    case "$1" in
        --route)
            ROUTE="$2"
            shift 2
            ;;
        --route=*)
            ROUTE="${1#*=}"
            shift
            ;;
        --target)
            TARGET="$2"
            shift 2
            ;;
        --target=*)
            TARGET="${1#*=}"
            shift
            ;;
        --width)
            WIDTH="$2"
            shift 2
            ;;
        --height)
            HEIGHT="$2"
            shift 2
            ;;
        --out|--screenshot)
            OUT_PNG="$2"
            shift 2
            ;;
        --inspector)
            EXTRA_ARGS+=("--inspector")
            shift
            ;;
        *)
            EXTRA_ARGS+=("$1")
            shift
            ;;
    esac
done

configure_and_build() {
    cmake -S "${ROOT_DIR}" -B "${BUILD_DIR}" -G Ninja -DCMAKE_BUILD_TYPE="${BUILD_TYPE}"
    cmake --build "${BUILD_DIR}" -j
}

case "${CMD}" in
    build)
        configure_and_build
        ;;
    test)
        configure_and_build
        ctest --test-dir "${BUILD_DIR}" --output-on-failure
        ;;
    run)
        configure_and_build
        ARGS=(--route "${ROUTE}" --target "${TARGET}")
        [[ -n "${WIDTH}" ]] && ARGS+=(--width "${WIDTH}")
        [[ -n "${HEIGHT}" ]] && ARGS+=(--height "${HEIGHT}")
        exec "${BUILD_DIR}/app/FyreLvglShowcase" "${ARGS[@]}" "${EXTRA_ARGS[@]}"
        ;;
    screenshot)
        configure_and_build
        ARGS=(--route "${ROUTE}" --target "${TARGET}" --screenshot "${OUT_PNG}")
        [[ -n "${WIDTH}" ]] && ARGS+=(--width "${WIDTH}")
        [[ -n "${HEIGHT}" ]] && ARGS+=(--height "${HEIGHT}")
        "${BUILD_DIR}/app/FyreLvglShowcase" "${ARGS[@]}" "${EXTRA_ARGS[@]}"
        ;;
    *)
        echo "Usage: $0 [build|test|run|screenshot] [--route /path] [--target preset] [--out file.png] [--inspector]" >&2
        exit 1
        ;;
esac
