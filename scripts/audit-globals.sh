#!/usr/bin/env bash
set -euo pipefail

# Audit a static library (.a) or object files for mutable non-const globals in
# deluge_core (handles ELF on Linux via nm and Mach-O on macOS via nm).
# Usage: scripts/audit-globals.sh <path/to/libdeluge_core.a>

if [[ $# -ne 1 ]]; then
    echo "Usage: $0 <archive-or-object>" >&2
    exit 2
fi

TARGET="$1"
if [[ ! -e "$TARGET" ]]; then
    echo "ERROR: Target does not exist: $TARGET" >&2
    exit 2
fi

OS="$(uname -s)"
if [[ "$OS" == "Darwin" ]]; then
    NM_OUT="$(nm -U "$TARGET" | c++filt)"
else
    NM_OUT="$(nm --defined-only -C "$TARGET")"
fi

# Extract defined data/bss/common symbols (uppercase = external, lowercase = internal):
#   D / d : initialized writable data
#   B / b : uninitialized writable BSS
#   S / s : uninitialized/small writable data (Mach-O / some ELF)
#   G / g : small initialized writable data
#   C     : common uninitialized symbol
# Allowlist:
#   - C++ guard variables ("guard variable for ..."), std::once_flag, ASan ODR symbols (__odr_asan.*)
#   - Vtables / typeinfo / RTTI / string literals / ASan/UBSan/TSan runtime symbols
#   - Host shim non-DSP stubs/traps (g_rtAlloc*, g_violationCb, currentUIMode,
#     playbackHandler, midiEngine, sdRoutineLock, allowSomeUserActions*,
#     picFirmwareVersion, chosenLanguage, currentSong, preLoadedSong,
#     audioDriver, activeDeserializer, runtimeFeatureSettings, flashStorage, etc.)
#   - Immutable read-only LUTs / constexpr-like tables initialized once via std::call_once
#     (paramRanges, paramNeutralValues, exp2tab, tanhtab, sintab, freq_lut, sinLogTable,
#     sinExpTable, PitchEnv::unit_, Env::sr_multiplier) and const pointer/SIMD arrays
#     (squareTables, sawTables, analogSquareTables, analogSawTables, getPatchedParamShortName::NAMES,
#     simde_x_aes_*)

MUTABLE_SYMS="$(echo "$NM_OUT" | awk -v os="$OS" '
    /^[0-9a-fA-F]+[[:space:]]+[DdBbSsGgCc][[:space:]]+/ {
        sym = $0
        sub(/^[0-9a-fA-F]+[[:space:]]+[DdBbSsGgCc][[:space:]]+/, "", sym)
        if (os == "Darwin") {
            sub(/^_/, "", sym)
        }
        print sym
    }
' | grep -Ev '^(guard variable for |typeinfo |vtable for |VTT for |construction vtable for |reference temporary |\.L|__odr_asan\.|__asan|__ubsan|__tsan|__sanitizer|__gcov|__dso_handle|_GLOBAL_|TLS init function for |simde_x_aes_|deluge::vst::\(anonymous namespace\)::g_rtAllocTrapDepth$|deluge::vst::\(anonymous namespace\)::g_rtTrapSuppressDepth$|deluge::vst::\(anonymous namespace\)::g_rtAllocViolations$|deluge::vst::\(anonymous namespace\)::g_rtDeallocViolations$|deluge::vst::\(anonymous namespace\)::g_violationCb$|deluge::vst::\(anonymous namespace\)::g_activeContext$|deluge::vst::\(anonymous namespace\)::g_immutableTablesOnce$|deluge::vst::g_rtAllocViolations$|deluge::vst::g_rtDeallocViolations$|deluge::vst::g_violationCb$|deluge::dsp::reverb::debug::out_of_bounds_access$|deluge::l10n::chosenLanguage$|deluge::hid::encoders::select$|GeneralMemoryAllocator::get\(\)::instance$|playbackHandler$|midiEngine$|sdRoutineLock$|allowSomeUserActionsEvenWhenInCardRoutine$|picFirmwareVersion$|currentSong$|preLoadedSong$|currentUIMode$|TCNT$|display$|uart$|audioFileManager$|flashStorage$|runtimeFeatureSettings$|actionLogger$|view$|rootUI$|activeModControllable$|soundEditor$|encoders::|qwertyUI$|zeroMPEValues$|nothing$|paramRanges$|paramNeutralValues$|exp2tab$|tanhtab$|sintab$|freq_lut$|sinLogTable$|sinExpTable$|PitchEnv::unit_$|Env::sr_multiplier$|deluge::dsp::(squareTables|analogSawTables|analogSquareTables|sawTables)$|deluge::modulation::params::getPatchedParamShortName\(unsigned char\)::NAMES$)' || true)"

if [[ -n "$MUTABLE_SYMS" ]]; then
    echo "FAILED: Mutable non-const globals detected in $TARGET:" >&2
    echo "$MUTABLE_SYMS" >&2
    exit 1
fi

echo "OK: Zero disallowed mutable DSP/audio/pool/PRNG/buffer globals in $TARGET"
