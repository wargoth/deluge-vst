#!/usr/bin/env bash
set -euo pipefail

# Build or download Tier 2 & Tier 3 VST3 validation/host tools locally
# into build/tools/ and build/host-tools/ (no sudo required).
#
# Tools produced:
#   - build/tools/pluginval (Tracktion pluginval pinned v1.0.4: release zip or source fallback)
#   - build/tools/vst3sdk-build/bin/Release/validator (Steinberg VST3 SDK validator, pinned v3.8.1_build_84)
#   - build/host-tools/_deps/juce-build/extras/AudioPluginHost/AudioPluginHost_artefacts/Release/AudioPluginHost (optional via --with-host)

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
REPO_ROOT="$(cd "${SCRIPT_DIR}/.." && pwd)"
TOOLS_DIR="${REPO_ROOT}/build/tools"

PLUGINVAL_TAG="${PLUGINVAL_TAG:-v1.0.4}"
VST3SDK_TAG="${VST3SDK_TAG:-v3.8.1_build_84}"
BUILD_AUDIO_PLUGIN_HOST=0
FORCE_REBUILD=0

usage() {
    cat <<'EOF'
Usage: scripts/build-validators.sh [OPTIONS]

Options:
  --with-host    Also build JUCE AudioPluginHost into build/host-tools/
  --force        Re-download / re-build even if tools already exist
  -h, --help     Show this help message
EOF
}

while [[ $# -gt 0 ]]; do
    case "$1" in
        --with-host)
            BUILD_AUDIO_PLUGIN_HOST=1
            shift
            ;;
        --force)
            FORCE_REBUILD=1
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

mkdir -p "${TOOLS_DIR}"

cpu_jobs() {
    nproc 2>/dev/null || sysctl -n hw.ncpu 2>/dev/null || echo 4
}

build_pluginval_from_source() {
    local pv_src="${TOOLS_DIR}/pluginval-src"
    local pv_build="${TOOLS_DIR}/pluginval-build"
    local target="${TOOLS_DIR}/pluginval"

    if [[ ! -d "${pv_src}/.git" ]]; then
        echo "[build-validators] Cloning Tracktion/pluginval (${PLUGINVAL_TAG})..."
        git clone --depth 1 --branch "${PLUGINVAL_TAG}" https://github.com/Tracktion/pluginval.git "${pv_src}"
    elif [[ "${FORCE_REBUILD}" -eq 1 ]]; then
        git -C "${pv_src}" fetch --depth 1 origin "refs/tags/${PLUGINVAL_TAG}:refs/tags/${PLUGINVAL_TAG}" || true
        git -C "${pv_src}" checkout "${PLUGINVAL_TAG}"
    fi

    echo "[build-validators] Initializing pluginval JUCE submodule..."
    git -C "${pv_src}" submodule update --init --depth 1 modules/juce

    local cmake_flags=()
    if [[ "$(uname -s)" == "Linux" ]]; then
        # Disable LADSPA host support so ladspa-sdk is not required
        cmake_flags+=("-DCMAKE_CXX_FLAGS=-DJUCE_PLUGINHOST_LADSPA=0")
    fi

    cmake -S "${pv_src}" -B "${pv_build}" -G Ninja \
        -DCMAKE_BUILD_TYPE=Release \
        "${cmake_flags[@]}"
    cmake --build "${pv_build}" --target pluginval -j"$(cpu_jobs)"

    local built_bin
    if [[ "$(uname -s)" == "Darwin" ]]; then
        built_bin="${pv_build}/pluginval_artefacts/Release/pluginval.app/Contents/MacOS/pluginval"
    else
        built_bin="${pv_build}/pluginval_artefacts/Release/pluginval"
    fi

    if [[ ! -x "${built_bin}" ]]; then
        built_bin="$(find "${pv_build}" -type f -name 'pluginval' -perm -111 | head -n 1 || true)"
    fi
    if [[ -z "${built_bin}" || ! -x "${built_bin}" ]]; then
        echo "ERROR: pluginval binary not found after source build under ${pv_build}" >&2
        exit 1
    fi

    ln -sf "${built_bin}" "${target}"
    echo "[build-validators] Built pluginval from source -> ${target}"
}

install_pluginval() {
    local target="${TOOLS_DIR}/pluginval"
    if [[ "${FORCE_REBUILD}" -eq 0 && -x "${target}" ]]; then
        echo "[build-validators] pluginval already present at ${target}, skipping."
        return 0
    fi

    local os arch url tmp_dir
    os="$(uname -s)"
    arch="$(uname -m)"
    tmp_dir="$(mktemp -d "${TOOLS_DIR}/pluginval-tmp.XXXXXX")"
    trap 'rm -rf "${tmp_dir}"' RETURN

    if [[ "${os}" == "Linux" && "${arch}" == "x86_64" ]]; then
        url="https://github.com/Tracktion/pluginval/releases/download/${PLUGINVAL_TAG}/pluginval_Linux.zip"
        echo "[build-validators] Trying prebuilt pluginval ${PLUGINVAL_TAG} (${url})..."
        if command -v unzip >/dev/null 2>&1 && curl -fsSL --connect-timeout 10 --max-time 60 -o "${tmp_dir}/pluginval.zip" "${url}"; then
            unzip -q -o "${tmp_dir}/pluginval.zip" -d "${tmp_dir}/unzipped"
            local found_bin
            found_bin="$(find "${tmp_dir}/unzipped" -type f -name 'pluginval' | head -n 1 || true)"
            if [[ -n "${found_bin}" ]]; then
                install -m 0755 "${found_bin}" "${target}"
                echo "[build-validators] Installed prebuilt pluginval -> ${target}"
                return 0
            fi
        fi
        echo "[build-validators] Prebuilt download unavailable; building pluginval ${PLUGINVAL_TAG} from source..."
        build_pluginval_from_source
    elif [[ "${os}" == "Darwin" ]]; then
        url="https://github.com/Tracktion/pluginval/releases/download/${PLUGINVAL_TAG}/pluginval_macOS.zip"
        echo "[build-validators] Trying prebuilt pluginval ${PLUGINVAL_TAG} (${url})..."
        if command -v unzip >/dev/null 2>&1 && curl -fsSL --connect-timeout 10 --max-time 60 -o "${tmp_dir}/pluginval.zip" "${url}"; then
            rm -rf "${TOOLS_DIR}/pluginval-macos"
            unzip -q -o "${tmp_dir}/pluginval.zip" -d "${TOOLS_DIR}/pluginval-macos"
            local app_bin="${TOOLS_DIR}/pluginval-macos/pluginval.app/Contents/MacOS/pluginval"
            if [[ -x "${app_bin}" ]]; then
                ln -sf "${app_bin}" "${target}"
                echo "[build-validators] Installed prebuilt pluginval -> ${target}"
                return 0
            fi
        fi
        echo "[build-validators] Prebuilt download unavailable; building pluginval ${PLUGINVAL_TAG} from source..."
        build_pluginval_from_source
    else
        echo "[build-validators] Building pluginval ${PLUGINVAL_TAG} from source for ${os}/${arch}..."
        build_pluginval_from_source
    fi
}

build_vst3_validator() {
    local sdk_src="${TOOLS_DIR}/vst3sdk-src"
    local sdk_build="${TOOLS_DIR}/vst3sdk-build"
    local validator_cmake="${TOOLS_DIR}/validator-cmake"
    local validator_bin="${sdk_build}/bin/Release/validator"

    if [[ "${FORCE_REBUILD}" -eq 0 && -x "${validator_bin}" ]]; then
        echo "[build-validators] Steinberg validator already built at ${validator_bin}, skipping."
        return 0
    fi

    if [[ ! -d "${sdk_src}/.git" ]]; then
        echo "[build-validators] Cloning steinbergmedia/vst3sdk (${VST3SDK_TAG})..."
        git clone --depth 1 --branch "${VST3SDK_TAG}" --recursive --shallow-submodules \
            https://github.com/steinbergmedia/vst3sdk.git "${sdk_src}"
    elif [[ "${FORCE_REBUILD}" -eq 1 ]]; then
        echo "[build-validators] Refreshing steinbergmedia/vst3sdk (${VST3SDK_TAG})..."
        git -C "${sdk_src}" fetch --depth 1 origin "refs/tags/${VST3SDK_TAG}:refs/tags/${VST3SDK_TAG}" || true
        git -C "${sdk_src}" checkout "${VST3SDK_TAG}"
        git -C "${sdk_src}" submodule update --init --recursive --depth 1
    fi

    # Minimal standalone CMake wrapper for Steinberg validator (avoids editorhost's gtkmm-3.0 requirement)
    mkdir -p "${validator_cmake}"
    cat > "${validator_cmake}/CMakeLists.txt" <<'CMAKE_EOF'
cmake_minimum_required(VERSION 3.25.0)
project(vst3_validator_standalone VERSION 3.8.1 LANGUAGES C CXX)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
get_filename_component(SDK_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/../vst3sdk-src" ABSOLUTE)
list(APPEND CMAKE_MODULE_PATH "${SDK_ROOT}/cmake/modules")
include(SMTG_VST3_SDK)
smtg_setup_platform_toolset()
smtg_setup_symbol_visibility()
set(ROOT "${SDK_ROOT}")
set(public_sdk_SOURCE_DIR "${SDK_ROOT}/public.sdk")
set(pluginterfaces_SOURCE_DIR "${SDK_ROOT}/pluginterfaces")
include_directories("${ROOT}" "${SDK_ROOT}")
smtg_create_lib_base_target()
smtg_create_pluginterfaces_target()
smtg_create_public_sdk_common_target()
smtg_create_public_sdk_target()
smtg_create_public_sdk_hosting_target()
set(SMTG_RUN_VST_VALIDATOR OFF)
add_subdirectory("${SDK_ROOT}/public.sdk/samples/vst-hosting/validator" validator_sub)
CMAKE_EOF

    echo "[build-validators] Configuring Steinberg VST3 SDK validator..."
    cmake -S "${validator_cmake}" -B "${sdk_build}" -G Ninja -DCMAKE_BUILD_TYPE=Release

    echo "[build-validators] Building validator target..."
    cmake --build "${sdk_build}" --target validator -j"$(cpu_jobs)"

    local built_validator="${validator_bin}"
    if [[ ! -x "${built_validator}" ]]; then
        built_validator="$(find "${sdk_build}" -type f -name 'validator' -perm -111 | head -n 1 || true)"
    fi
    if [[ -z "${built_validator}" || ! -x "${built_validator}" ]]; then
        echo "ERROR: validator binary missing after build under ${sdk_build}" >&2
        exit 1
    fi
    ln -sf "${built_validator}" "${TOOLS_DIR}/validator"
    echo "[build-validators] Built validator -> ${built_validator} (symlinked at ${TOOLS_DIR}/validator)"
}

build_audio_plugin_host() {
    local host_build="${REPO_ROOT}/build/host-tools"
    local host_bin
    host_bin="$(find "${host_build}" -type f -name 'AudioPluginHost' -perm -111 2>/dev/null | head -n 1 || true)"

    if [[ "${FORCE_REBUILD}" -eq 0 && -n "${host_bin}" && -x "${host_bin}" ]]; then
        echo "[build-validators] AudioPluginHost already built at ${host_bin}, skipping."
        return 0
    fi

    # Reuse fetched JUCE/deps from linux-release if available to avoid redundant network clones
    local extra_args=()
    local release_deps="${REPO_ROOT}/build/linux-release/_deps"
    if [[ -d "${release_deps}/juce-src" ]]; then
        extra_args+=("-DFETCHCONTENT_SOURCE_DIR_JUCE=${release_deps}/juce-src")
    fi
    if [[ -d "${release_deps}/argon-src" ]]; then
        extra_args+=("-DFETCHCONTENT_SOURCE_DIR_ARGON=${release_deps}/argon-src")
    fi
    if [[ -d "${release_deps}/simde-src" ]]; then
        extra_args+=("-DFETCHCONTENT_SOURCE_DIR_SIMDE=${release_deps}/simde-src")
    fi
    if [[ -d "${release_deps}/etl-src" ]]; then
        extra_args+=("-DFETCHCONTENT_SOURCE_DIR_ETL=${release_deps}/etl-src")
    fi
    if [[ -d "${release_deps}/microsoft.gsl-src" ]]; then
        extra_args+=("-DFETCHCONTENT_SOURCE_DIR_MICROSOFT.GSL=${release_deps}/microsoft.gsl-src")
    fi
    if [[ -d "${release_deps}/r8brain-free-src-src" ]]; then
        extra_args+=("-DFETCHCONTENT_SOURCE_DIR_R8BRAIN-FREE-SRC=${release_deps}/r8brain-free-src-src")
    fi
    if [[ "$(uname -s)" == "Linux" ]]; then
        extra_args+=("-DCMAKE_CXX_FLAGS=-DJUCE_PLUGINHOST_LADSPA=0")
    fi

    echo "[build-validators] Configuring AudioPluginHost in ${host_build}..."
    cmake -S "${REPO_ROOT}" -B "${host_build}" -G Ninja \
        -DCMAKE_BUILD_TYPE=Release \
        -DBUILD_TESTING=OFF \
        -DDELUGE_VST_BUILD_HOST=ON \
        "${extra_args[@]}"

    echo "[build-validators] Building AudioPluginHost..."
    cmake --build "${host_build}" --target AudioPluginHost -j"$(cpu_jobs)"

    host_bin="$(find "${host_build}" -type f -name 'AudioPluginHost' -perm -111 2>/dev/null | head -n 1 || true)"
    if [[ -z "${host_bin}" ]]; then
        echo "ERROR: AudioPluginHost executable not found under ${host_build}" >&2
        exit 1
    fi
    echo "[build-validators] Built AudioPluginHost -> ${host_bin}"
}

install_pluginval
build_vst3_validator

if [[ "${BUILD_AUDIO_PLUGIN_HOST}" -eq 1 ]]; then
    build_audio_plugin_host
fi

echo "[build-validators] Done."
