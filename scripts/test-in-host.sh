#!/usr/bin/env bash
set -euo pipefail

# Tier 3 interactive Linux / WSLg VST3 host testing helper (WS6.3).
#
# Launches a VST3 host (JUCE AudioPluginHost, Carla, or REAPER) with WSLg env
# defaults configured.
#
# Standard VST3 hosts scan ~/.vst3/ (Linux) or ~/Library/Audio/Plug-Ins/VST3/
# (macOS), not VST3_PATH. Pass --install to symlink both bundles there, or add
# the build artefact directories manually in the host's VST3 scan settings.

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
REPO_ROOT="$(cd "${SCRIPT_DIR}/.." && pwd)"

BUILD_ARG="build/linux-release"
HOST_KIND="audiopluginhost"
DO_INSTALL=0
LAUNCH_HOST=1

usage() {
    cat <<'EOF'
Usage: scripts/test-in-host.sh [OPTIONS]

Options:
  --build-dir DIR    Build directory or preset name (default: build/linux-release)
  --host HOST        Host to launch: audiopluginhost | carla | reaper | none
                     (default: audiopluginhost)
  --install          Symlink DelugeSynth.vst3 and DelugeFX.vst3 into user VST3 dir
                     (~/.vst3 on Linux, ~/Library/Audio/Plug-Ins/VST3 on macOS)
  --no-launch        Do not launch a host (useful with --install or to print env)
  -h, --help         Show this help message

Environment:
  WSLg defaults (Linux when unset):
    DISPLAY=:0
    WAYLAND_DISPLAY=wayland-0 (if /mnt/wslg/runtime-dir/wayland-0 exists)
    PULSE_SERVER=unix:/mnt/wslg/PulseServer (if socket exists)

Examples:
  scripts/test-in-host.sh
  scripts/test-in-host.sh --host carla --install
  scripts/test-in-host.sh --build-dir linux-debug --host audiopluginhost
EOF
}

while [[ $# -gt 0 ]]; do
    case "$1" in
        --build-dir)
            [[ $# -ge 2 ]] || { echo "Missing value for --build-dir" >&2; exit 2; }
            BUILD_ARG="$2"
            shift 2
            ;;
        --host)
            [[ $# -ge 2 ]] || { echo "Missing value for --host" >&2; exit 2; }
            HOST_KIND="$2"
            shift 2
            ;;
        --install)
            DO_INSTALL=1
            shift
            ;;
        --no-launch)
            LAUNCH_HOST=0
            shift
            ;;
        -h|--help)
            usage
            exit 0
            ;;
        *)
            echo "Unknown option: $1" >&2
            usage >&2
            exit 2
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

SYNTH_VST3="$(find "${BUILD_DIR}" -maxdepth 6 -type d -name 'DelugeSynth.vst3' | head -n 1 || true)"
FX_VST3="$(find "${BUILD_DIR}" -maxdepth 6 -type d -name 'DelugeFX.vst3' | head -n 1 || true)"

if [[ -z "${SYNTH_VST3}" || -z "${FX_VST3}" ]]; then
    echo "ERROR: DelugeSynth.vst3 and/or DelugeFX.vst3 not found under ${BUILD_DIR}" >&2
    exit 1
fi

SYNTH_DIR="$(dirname "${SYNTH_VST3}")"
FX_DIR="$(dirname "${FX_VST3}")"

if [[ "$(uname -s)" == "Linux" ]]; then
    USER_VST3_DIR="${HOME}/.vst3"
    # WSLg defaults when running inside WSL2 without explicit GUI/audio env
    if [[ -d /mnt/wslg ]]; then
        export DISPLAY="${DISPLAY:-:0}"
        if [[ -z "${WAYLAND_DISPLAY:-}" && -S /mnt/wslg/runtime-dir/wayland-0 ]]; then
            export WAYLAND_DISPLAY="wayland-0"
        fi
        if [[ -z "${PULSE_SERVER:-}" && -S /mnt/wslg/PulseServer ]]; then
            export PULSE_SERVER="unix:/mnt/wslg/PulseServer"
        fi
    fi
else
    USER_VST3_DIR="${HOME}/Library/Audio/Plug-Ins/VST3"
fi

if [[ "${DO_INSTALL}" -eq 1 ]]; then
    mkdir -p "${USER_VST3_DIR}"
    ln -sfn "${SYNTH_VST3}" "${USER_VST3_DIR}/DelugeSynth.vst3"
    ln -sfn "${FX_VST3}" "${USER_VST3_DIR}/DelugeFX.vst3"
    echo "[test-in-host] Symlinked bundles into ${USER_VST3_DIR}:"
    echo "  ${USER_VST3_DIR}/DelugeSynth.vst3 -> ${SYNTH_VST3}"
    echo "  ${USER_VST3_DIR}/DelugeFX.vst3    -> ${FX_VST3}"
fi

export VST3_PATH="${SYNTH_DIR}:${FX_DIR}${VST3_PATH:+:${VST3_PATH}}"

echo "[test-in-host] Build dir : ${BUILD_DIR}"
echo "[test-in-host] VST3_PATH : ${VST3_PATH}"
if [[ "$(uname -s)" == "Linux" ]]; then
    echo "[test-in-host] DISPLAY=${DISPLAY:-<unset>} WAYLAND_DISPLAY=${WAYLAND_DISPLAY:-<unset>} PULSE_SERVER=${PULSE_SERVER:-<unset>}"
fi

if [[ "${LAUNCH_HOST}" -eq 0 || "${HOST_KIND}" == "none" ]]; then
    exit 0
fi

case "${HOST_KIND}" in
    audiopluginhost)
        HOST_BIN="$(find "${REPO_ROOT}/build/host-tools" "${BUILD_DIR}" -type f -name 'AudioPluginHost' -perm -111 2>/dev/null | head -n 1 || true)"
        if [[ -z "${HOST_BIN}" ]]; then
            echo "ERROR: JUCE AudioPluginHost not built. Run: scripts/build-validators.sh --with-host" >&2
            exit 1
        fi
        echo "[test-in-host] Launching AudioPluginHost: ${HOST_BIN}"
        exec "${HOST_BIN}"
        ;;
    carla)
        if ! command -v carla >/dev/null 2>&1; then
            echo "ERROR: 'carla' not found in PATH. Install with: sudo apt-get install -y carla" >&2
            exit 1
        fi
        echo "[test-in-host] Launching Carla..."
        exec carla
        ;;
    reaper)
        if [[ "$(uname -s)" == "Darwin" ]]; then
            REAPER_BIN="$(command -v reaper 2>/dev/null || echo "/Applications/REAPER.app/Contents/MacOS/REAPER")"
        else
            REAPER_BIN="$(command -v reaper 2>/dev/null || echo "${HOME}/opt/REAPER/reaper")"
        fi
        if [[ ! -x "${REAPER_BIN}" ]]; then
            echo "ERROR: 'reaper' not found (checked PATH and default install location)" >&2
            exit 1
        fi
        echo "[test-in-host] Launching REAPER: ${REAPER_BIN}"
        exec "${REAPER_BIN}"
        ;;
    *)
        echo "ERROR: Unsupported host '${HOST_KIND}'. Expected: audiopluginhost | carla | reaper | none" >&2
        exit 2
        ;;
esac
