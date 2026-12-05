#!/usr/bin/env bash
set -euo pipefail

# Tier 2 headless Linux/macOS VST3 validation suite (WS6.2):
#   1. Steinberg VST3 SDK validator
#   2. Tracktion pluginval (strictness >= 5, out-of-process by default, under xvfb-run on Linux)
#   3. Custom C++ deluge_vst3_smoke_host (if built in the target build directory)
#
# Usage:
#   scripts/run-vst3-validation.sh [OPTIONS] [build-dir-or-preset]
#
# Examples:
#   scripts/run-vst3-validation.sh
#   scripts/run-vst3-validation.sh build/linux-release
#   scripts/run-vst3-validation.sh linux-asan --skip-gui-tests

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
REPO_ROOT="$(cd "${SCRIPT_DIR}/.." && pwd)"

BUILD_ARG="build/linux-release"
BUILD_ARG_SET=0
STRICTNESS=5
TIMEOUT_MS=60000
SKIP_GUI_TESTS=0
RUN_SMOKE_HOST=1

usage() {
    cat <<'EOF'
Usage: scripts/run-vst3-validation.sh [OPTIONS] [build-dir-or-preset]

Arguments:
  build-dir-or-preset   Build directory (e.g. build/linux-release) or preset name
                        (e.g. linux-release, linux-asan). Default: build/linux-release

Options:
  --strictness N        pluginval strictness level (default: 5)
  --timeout-ms N        pluginval per-test timeout in ms (default: 60000)
  --skip-gui-tests      Pass --skip-gui-tests to pluginval (display-less CI fallback)
  --no-smoke-host       Skip deluge_vst3_smoke_host even if built
  -h, --help            Show this help message
EOF
}

while [[ $# -gt 0 ]]; do
    case "$1" in
        --strictness)
            [[ $# -ge 2 ]] || { echo "Missing value for --strictness" >&2; exit 2; }
            STRICTNESS="$2"
            shift 2
            ;;
        --timeout-ms)
            [[ $# -ge 2 ]] || { echo "Missing value for --timeout-ms" >&2; exit 2; }
            TIMEOUT_MS="$2"
            shift 2
            ;;
        --skip-gui-tests)
            SKIP_GUI_TESTS=1
            shift
            ;;
        --no-smoke-host)
            RUN_SMOKE_HOST=0
            shift
            ;;
        -h|--help)
            usage
            exit 0
            ;;
        -*)
            echo "Unknown option: $1" >&2
            usage >&2
            exit 2
            ;;
        *)
            if [[ "${BUILD_ARG_SET}" -eq 1 ]]; then
                echo "Unexpected positional argument: $1" >&2
                usage >&2
                exit 2
            fi
            BUILD_ARG="$1"
            BUILD_ARG_SET=1
            shift
            ;;
    esac
done

if [[ -d "${BUILD_ARG}" ]]; then
    BUILD_DIR="$(cd "${BUILD_ARG}" && pwd)"
elif [[ -d "${REPO_ROOT}/${BUILD_ARG}" ]]; then
    BUILD_DIR="$(cd "${REPO_ROOT}/${BUILD_ARG}" && pwd)"
elif [[ -d "${REPO_ROOT}/build/${BUILD_ARG}" ]]; then
    BUILD_DIR="$(cd "${REPO_ROOT}/build/${BUILD_ARG}" && pwd)"
else
    echo "ERROR: Build directory not found for '${BUILD_ARG}'" >&2
    exit 1
fi

find_vst3_bundle() {
    local name="$1"
    local found
    found="$(find "${BUILD_DIR}" -maxdepth 6 -type d -name "${name}.vst3" | head -n 1 || true)"
    if [[ -z "${found}" ]]; then
        echo "ERROR: ${name}.vst3 not found under ${BUILD_DIR}. Build it first (e.g. cmake --build ... --target ${name}_VST3)." >&2
        exit 1
    fi
    printf '%s\n' "${found}"
}

SYNTH_VST3="$(find_vst3_bundle "DelugeSynth")"
FX_VST3="$(find_vst3_bundle "DelugeFX")"

resolve_validator() {
    local candidates=(
        "${VALIDATOR_BIN:-}"
        "${REPO_ROOT}/build/tools/validator"
        "${REPO_ROOT}/build/tools/vst3sdk-build/bin/Release/validator"
        "${REPO_ROOT}/build/tools/vst3sdk-build/bin/Debug/validator"
        "$(command -v validator 2>/dev/null || true)"
    )
    for c in "${candidates[@]}"; do
        if [[ -n "${c}" && -x "${c}" ]]; then
            printf '%s\n' "${c}"
            return 0
        fi
    done
    return 1
}

resolve_pluginval() {
    local candidates=(
        "${PLUGINVAL_BIN:-}"
        "${REPO_ROOT}/build/tools/pluginval"
        "${HOME}/.local/bin/pluginval"
        "$(command -v pluginval 2>/dev/null || true)"
    )
    for c in "${candidates[@]}"; do
        if [[ -n "${c}" && -x "${c}" ]]; then
            printf '%s\n' "${c}"
            return 0
        fi
    done
    return 1
}

VALIDATOR="$(resolve_validator || true)"
PLUGINVAL="$(resolve_pluginval || true)"

if [[ -z "${VALIDATOR}" ]]; then
    echo "ERROR: Steinberg VST3 validator not found. Run scripts/build-validators.sh first." >&2
    exit 1
fi
if [[ -z "${PLUGINVAL}" ]]; then
    echo "ERROR: pluginval not found. Run scripts/build-validators.sh first." >&2
    exit 1
fi

run_with_display() {
    if [[ "$(uname -s)" == "Linux" ]]; then
        if [[ "${SKIP_GUI_TESTS}" -eq 1 && -z "${DISPLAY:-}" ]]; then
            if command -v xvfb-run >/dev/null 2>&1; then
                xvfb-run -a "$@"
            else
                "$@"
            fi
        elif command -v xvfb-run >/dev/null 2>&1; then
            xvfb-run -a "$@"
        else
            "$@"
        fi
    else
        "$@"
    fi
}

echo "=== Tier 2 VST3 Validation ==="
echo "Build dir : ${BUILD_DIR}"
echo "DelugeSynth: ${SYNTH_VST3}"
echo "DelugeFX   : ${FX_VST3}"
echo "validator  : ${VALIDATOR}"
echo "pluginval  : ${PLUGINVAL} (strictness=${STRICTNESS}, timeout=${TIMEOUT_MS}ms, skip-gui=${SKIP_GUI_TESTS})"
echo

echo "--- [1/3] Steinberg VST3 validator: DelugeSynth.vst3 ---"
"${VALIDATOR}" "${SYNTH_VST3}"

echo
echo "--- [1/3] Steinberg VST3 validator: DelugeFX.vst3 ---"
"${VALIDATOR}" "${FX_VST3}"

PLUGINVAL_ARGS=(
    --strictness-level "${STRICTNESS}"
    --timeout-ms "${TIMEOUT_MS}"
)
if [[ "${SKIP_GUI_TESTS}" -eq 1 ]]; then
    PLUGINVAL_ARGS+=(--skip-gui-tests)
fi

echo
echo "--- [2/3] Tracktion pluginval: DelugeSynth.vst3 ---"
run_with_display "${PLUGINVAL}" "${PLUGINVAL_ARGS[@]}" --validate "${SYNTH_VST3}"

echo
echo "--- [2/3] Tracktion pluginval: DelugeFX.vst3 ---"
run_with_display "${PLUGINVAL}" "${PLUGINVAL_ARGS[@]}" --validate "${FX_VST3}"

if [[ "${RUN_SMOKE_HOST}" -eq 1 ]]; then
    SMOKE_HOST="$(find "${BUILD_DIR}" -maxdepth 5 -type f -name 'deluge_vst3_smoke_host' -perm -111 | head -n 1 || true)"
    if [[ -n "${SMOKE_HOST}" ]]; then
        echo
        echo "--- [3/3] deluge_vst3_smoke_host ---"
        SMOKE_ARGS=()
        if [[ "${SKIP_GUI_TESTS}" -eq 1 ]]; then
            SMOKE_ARGS+=(--no-gui)
        fi
        SMOKE_ARGS+=("${SYNTH_VST3}" "${FX_VST3}" "${REPO_ROOT}/tests/fixtures")
        run_with_display "${SMOKE_HOST}" "${SMOKE_ARGS[@]}"
    else
        echo
        echo "--- [3/3] deluge_vst3_smoke_host not built in ${BUILD_DIR}, skipping ---"
    fi
fi

echo
echo "ALL TIER 2 VST3 VALIDATION CHECKS PASSED."
