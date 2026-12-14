#!/usr/bin/env bash
set -euo pipefail

ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
BUILD_DIR="${ROOT_DIR}/build-release"
STARTER_BUILD_DIR="${ROOT_DIR}/build-starter-release"

list_defined_symbols() {
    local target="$1"
    if [[ "$(uname -s)" == "Darwin" ]]; then
        nm -gU "${target}" 2>/dev/null || true
    else
        nm --defined-only -g "${target}" 2>/dev/null || nm -g "${target}" 2>/dev/null || true
    fi
}

echo "=== [1/6] Configuring Release build (${BUILD_DIR}) ==="
cmake -S "${ROOT_DIR}" -B "${BUILD_DIR}" -G Ninja -DCMAKE_BUILD_TYPE=Release

echo "=== [2/6] Building Release targets (enforcing 0 compiler/linker warnings) ==="
BUILD_LOG="$(mktemp)"
trap 'rm -f "${BUILD_LOG}"' EXIT
cmake --build "${BUILD_DIR}" -j 2>&1 | tee "${BUILD_LOG}"

if grep -E "warning:" "${BUILD_LOG}" >/dev/null 2>&1; then
    echo "FAIL: Compiler/linker warnings detected in Release build!"
    exit 1
fi
echo "PASS: Release build completed with 0 warnings."

echo "=== [3/6] Running Release CTest conformance suite ==="
ctest --test-dir "${BUILD_DIR}" --output-on-failure

echo "=== [4/6] Running 200-op RenderCommit burst & microbenchmark telemetry ==="
"${BUILD_DIR}/libs/fyre-showcase-kit/fyre_showcase_tests" --benchmark

echo "=== [5/6] Building standalone Example/FyreStarter in Release (0 warnings) ==="
cmake -S "${ROOT_DIR}/Example/FyreStarter" -B "${STARTER_BUILD_DIR}" -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build "${STARTER_BUILD_DIR}" -j 2>&1 | tee "${BUILD_LOG}"
if grep -E "warning:" "${BUILD_LOG}" >/dev/null 2>&1; then
    echo "FAIL: Compiler/linker warnings detected in FyreStarter Release build!"
    exit 1
fi
"${STARTER_BUILD_DIR}/FyreStarter"

echo "=== [6/6] Auditing Release privacy isolation & DEBUG symbol stripping ==="
APP_BIN="${BUILD_DIR}/app/FyreLvglShowcase"
STARTER_BIN="${STARTER_BUILD_DIR}/FyreStarter"
CORE_LIB="${BUILD_DIR}/libs/fyre-lvgl/libfyre_lvgl.a"

for BIN in "${APP_BIN}" "${STARTER_BIN}"; do
    if [[ ! -x "${BIN}" ]]; then
        echo "FAIL: Release binary not found at ${BIN}"
        exit 1
    fi
done

FORBIDDEN_LIBS="CoreLocation|CoreMotion|UserNotifications|AVFoundation|Contacts|Photos|fyre_location|fyre_motion|fyre_notifications"
for BIN in "${APP_BIN}" "${STARTER_BIN}"; do
    if command -v otool >/dev/null 2>&1; then
        LINK_OUT="$(otool -L "${BIN}")"
    elif command -v ldd >/dev/null 2>&1; then
        LINK_OUT="$(ldd "${BIN}")"
    else
        echo "FAIL: Neither otool nor ldd is available to audit linkage."
        exit 1
    fi
    if echo "${LINK_OUT}" | grep -E "${FORBIDDEN_LIBS}" >/dev/null 2>&1; then
        echo "FAIL: ${BIN} links forbidden privacy/opt-in library:"
        echo "${LINK_OUT}" | grep -E "${FORBIDDEN_LIBS}"
        exit 1
    fi
    if list_defined_symbols "${BIN}" | grep -E "FyreLocationCapability|FyreMotionCapability|FyreNotificationsCapability" >/dev/null 2>&1; then
        echo "FAIL: ${BIN} statically linked opt-in privacy capability symbols!"
        exit 1
    fi
done
echo "PASS: FyreLvglShowcase and FyreStarter have 0 privacy/opt-in library or symbol linkage."

FORBIDDEN_DX_SYMBOLS="FyreDiagnosticsOverlay|FyreNodeHighlightOverlay|DevToolsServer"
if list_defined_symbols "${APP_BIN}" | grep -E "${FORBIDDEN_DX_SYMBOLS}" >/dev/null 2>&1 \
   || list_defined_symbols "${STARTER_BIN}" | grep -E "${FORBIDDEN_DX_SYMBOLS}" >/dev/null 2>&1 \
   || nm "${CORE_LIB}" 2>/dev/null | grep -E "${FORBIDDEN_DX_SYMBOLS}" >/dev/null 2>&1; then
    echo "FAIL: Release build contains stripped debug-only DevTools / overlay symbols!"
    nm "${CORE_LIB}" 2>/dev/null | grep -E "${FORBIDDEN_DX_SYMBOLS}" || true
    exit 1
fi
echo "PASS: Release binaries and libfyre_lvgl.a contain 0 debug-only DevTools/overlay symbols."

echo "=== ALL RELEASE BENCHMARK & AUDIT CHECKS PASSED ==="
