<#
.SYNOPSIS
    Audits a Windows COFF static library (.lib) or object file (.obj) for
    disallowed mutable non-const globals in deluge_core.
.DESCRIPTION
    Mirrors scripts/audit-globals.sh for Windows COFF archives using
    llvm-nm --defined-only --demangle.

    Usage:
      scripts/windows/audit-globals.ps1 <path\to\deluge_core.lib>
      scripts/windows/audit-globals.ps1 -TestInput <path\to\nm-output.txt>
      scripts/windows/audit-globals.ps1 -SelfTest
#>

[CmdletBinding(DefaultParameterSetName = 'Library')]
param(
    [Parameter(ParameterSetName = 'Library', Position = 0, Mandatory = $true)]
    [string]$Target,

    [Parameter(ParameterSetName = 'TestInput', Mandatory = $true)]
    [string]$TestInput,

    [Parameter(ParameterSetName = 'SelfTest', Mandatory = $true)]
    [switch]$SelfTest
)

$ErrorActionPreference = 'Stop'

function Normalize-MsvcDemangledSymbol {
    param(
        [Parameter(Mandatory = $true)]
        [string]$RawSymbol
    )

    $s = $RawSymbol.Trim()

    # Strip MSVC demangled visibility/storage/calling-convention/type prefixes that precede the qualified symbol name.
    # Examples from llvm-nm --demangle on COFF:
    #   "private: static int deluge::vst::`anonymous namespace'::g_rtAllocViolations"
    #   "public: static class GeneralMemoryAllocator GeneralMemoryAllocator::get(void)::instance"
    #   "unsigned char * paramRanges"
    #   "int (* g_violationCb)(char const *)"
    $s = $s -replace '^(?:public|protected|private):\s+', ''
    $s = $s -replace '^(?:static|extern)\s+', ''

    # Normalize MSVC empty parameter list "(void)" -> "()" to match allowlist regexes
    $s = $s.Replace('(void)', '()')

    # If the symbol has a function-pointer declarator like "void (__cdecl * deluge::vst::`anonymous namespace'::g_violationCb)(...)",
    # extract the symbol name inside the inner parentheses before converting "`anonymous namespace'" to "(anonymous namespace)".
    # Guard: only match outside <...> template angle brackets and require an identifier character in the captured name so
    # template types such as "std::atomic<void (__cdecl *)(bool, unsigned __int64)> ..." are never mangled.
    $fpRegex = [regex]'\(\s*(?:__cdecl|__stdcall|__fastcall|__vectorcall)?\s*\*\s*([^)]+)\)\s*\('
    foreach ($m in $fpRegex.Matches($s)) {
        $angleDepth = 0
        for ($i = 0; $i -lt $m.Index; $i++) {
            if ($s[$i] -eq '<') { $angleDepth++ }
            elseif ($s[$i] -eq '>' -and $angleDepth -gt 0) { $angleDepth-- }
        }
        $capturedName = $m.Groups[1].Value.Trim()
        if ($angleDepth -eq 0 -and $capturedName -match '[A-Za-z_:]') {
            $s = $capturedName
            break
        }
    }

    # Normalize MSVC anonymous namespace token to Itanium-style "(anonymous namespace)"
    # Also handle llvm-nm's hashed anonymous namespace form for pointers/objects:
    #   "class vst::0x916B6D8A::EngineContext *deluge::vst::`anonymous namespace'::g_activeContext"
    $s = $s.Replace("``anonymous namespace'", '(anonymous namespace)')

    # Handle MSVC ABI function-local static backtick format:
    #   class GeneralMemoryAllocator `public: static class GeneralMemoryAllocator & __cdecl GeneralMemoryAllocator::get()'::`2'::instance
    #   `char const * __cdecl deluge::modulation::params::getPatchedParamShortName(unsigned char)'::`2'::NAMES[66]
    #   unsigned __int64 `extern "C" __local_stdio_printf_options'::`2'::_OptionsStorage
    # Normalizes to: <func>(<args>)::<var>
    if ($s -match "^(?:.*\s)?``(.+)'::``\d+'::(.+)$") {
        $innerSig = $Matches[1].Trim()
        $localVar = $Matches[2].Trim()

        $innerSig = $innerSig -replace '^(?:public|protected|private):\s+', ''
        $innerSig = $innerSig -replace '^(?:static|virtual|extern(?:\s+"C")?)\s+', ''
        $innerSig = $innerSig -replace '(?<=\))(?:\s*(?:const|volatile|__ptr64|__unaligned|&|&&))+$', ''
        $innerSig = $innerSig.Trim()

        $paramStart = -1
        if ($innerSig.EndsWith(')')) {
            $pDepth = 0
            for ($i = $innerSig.Length - 1; $i -ge 0; $i--) {
                $ch = $innerSig[$i]
                if ($ch -eq ')') { $pDepth++ }
                elseif ($ch -eq '(') {
                    $pDepth--
                    if ($pDepth -eq 0) {
                        $paramStart = $i
                        break
                    }
                }
            }
        }

        if ($paramStart -gt 0) {
            $pDepth = 0
            $aDepth = 0
            $lastSigSpace = -1
            for ($i = 0; $i -lt $paramStart; $i++) {
                $ch = $innerSig[$i]
                switch ($ch) {
                    '(' { $pDepth++ }
                    ')' { if ($pDepth -gt 0) { $pDepth-- } }
                    '<' { $aDepth++ }
                    '>' { if ($aDepth -gt 0) { $aDepth-- } }
                    ' ' {
                        if ($pDepth -eq 0 -and $aDepth -eq 0) {
                            $lastSigSpace = $i
                        }
                    }
                }
            }
            $funcAndArgs = if ($lastSigSpace -ge 0) { $innerSig.Substring($lastSigSpace + 1).Trim() } else { $innerSig }
            $s = "${funcAndArgs}::${localVar}"
        }
        else {
            # e.g. extern "C" __local_stdio_printf_options -> __local_stdio_printf_options::_OptionsStorage
            $lastSpace = $innerSig.LastIndexOf(' ')
            $funcName = if ($lastSpace -ge 0) { $innerSig.Substring($lastSpace + 1).Trim() } else { $innerSig }
            $s = "${funcName}::${localVar}"
        }
    }

    # Strip leading MSVC type specifiers if a trailing qualified/unqualified identifier remains.
    # Preserve special MSVC/compiler-generated prefixes & RTTI/vftable/string/guard symbols (e.g. `vftable', `RTTI ...').
    if ($s -notmatch "(?:^|::|\s)``(?:vftable|RTTI |local static guard|string)" -and
        $s -notmatch "^(``|guard variable for |typeinfo |vtable for |VTT for |construction vtable for |reference temporary |TLS init function for |__|\.)") {
        # Find the last top-level space (outside '()' and '<>') so "(anonymous namespace)" and
        # "(unsigned char)" stay intact inside the trailing symbol name.
        # Note: llvm-nm attaches pointer '*' or reference '&' directly to the symbol name
        # (e.g. "class Song *currentSong", "int *paramRanges"), so strip leading '*'/'&' on the candidate.
        $parenDepth = 0
        $angleDepth = 0
        $lastTopSpace = -1
        for ($i = 0; $i -lt $s.Length; $i++) {
            $ch = $s[$i]
            switch ($ch) {
                '(' { $parenDepth++ }
                ')' { if ($parenDepth -gt 0) { $parenDepth-- } }
                '<' { $angleDepth++ }
                '>' { if ($angleDepth -gt 0) { $angleDepth-- } }
                ' ' {
                    if ($parenDepth -eq 0 -and $angleDepth -eq 0) {
                        $lastTopSpace = $i
                    }
                }
            }
        }
        if ($lastTopSpace -ge 0 -and ($lastTopSpace + 1) -lt $s.Length) {
            $candidate = $s.Substring($lastTopSpace + 1).Trim() -replace '^(?:[*&]+)', ''
            if ($candidate -and $candidate -notmatch '^(?:const|volatile|\*|\&)+$') {
                $s = $candidate
            }
        }
    }

    # Strip trailing C/C++ array dimensions (e.g. int paramRanges[128], NAMES[66])
    $s = $s -replace '(\s*\[\d*\])+$', ''

    return $s
}

# Exact logical allowlist matching scripts/audit-globals.sh:54 plus MSVC-ABI compiler metadata exclusions.
$AllowedPatterns = @(
    '^guard variable for '
    '^typeinfo '
    '^vtable for '
    '^VTT for '
    '^construction vtable for '
    '^reference temporary '
    '^\.L'
    '^\.CRT\$'
    "::``vftable'"
    "^``vftable'"
    "::``RTTI "
    "^``RTTI "
    "\s``RTTI Type Descriptor'$"
    "::``local static guard'"
    "^``local static guard'"
    "^``string'"
    '\$S\d+$'
    '^__local_vftable'
    '^__local_stdio_printf_options::_OptionsStorage$'
    '^_Avx2WmemEnabledWeakValue$'
    '^__odr_asan[._]'
    '^___?asan'
    '^__ubsan'
    '^__tsan'
    '^__sanitizer'
    '^__gcov'
    '^__dso_handle$'
    '^_GLOBAL_'
    '^_tls_'
    '^TLS init function for '
    '^simde_x_aes_'
    '^deluge::vst::\(anonymous namespace\)::g_rtAllocTrapDepth$'
    '^deluge::vst::\(anonymous namespace\)::g_rtTrapSuppressDepth$'
    '^deluge::vst::\(anonymous namespace\)::g_rtAllocViolations$'
    '^deluge::vst::\(anonymous namespace\)::g_rtDeallocViolations$'
    '^deluge::vst::\(anonymous namespace\)::g_violationCb$'
    '^deluge::vst::\(anonymous namespace\)::g_activeContext$'
    '^deluge::vst::\(anonymous namespace\)::g_immutableTablesOnce$'
    '^deluge::vst::g_rtAllocViolations$'
    '^deluge::vst::g_rtDeallocViolations$'
    '^deluge::vst::g_violationCb$'
    '^deluge::dsp::reverb::debug::out_of_bounds_access$'
    '^deluge::l10n::chosenLanguage$'
    '^deluge::hid::encoders::select$'
    '^GeneralMemoryAllocator::get\(\)::instance$'
    '^playbackHandler$'
    '^midiEngine$'
    '^sdRoutineLock$'
    '^allowSomeUserActionsEvenWhenInCardRoutine$'
    '^picFirmwareVersion$'
    '^currentSong$'
    '^preLoadedSong$'
    '^currentUIMode$'
    '^TCNT$'
    '^display$'
    '^displayInstance$'
    '^uart$'
    '^audioFileManager$'
    '^flashStorage$'
    '^runtimeFeatureSettings$'
    '^actionLogger$'
    '^view$'
    '^rootUI$'
    '^activeModControllable$'
    '^soundEditor$'
    '^encoders::'
    '^qwertyUI$'
    '^automationView$'
    '^performanceView$'
    '^sessionView$'
    '^session$'
    '^currentPlaybackMode$'
    '^zeroMPEValues$'
    '^nothing$'
    '^paramRanges$'
    '^paramNeutralValues$'
    '^exp2tab$'
    '^tanhtab$'
    '^sintab$'
    '^freq_lut$'
    '^DxEngine::(exp2tab|tanhtab|sintab|freq_lut)$'
    '^sinLogTable$'
    '^sinExpTable$'
    '^PitchEnv::unit_$'
    '^Env::sr_multiplier$'
    '^deluge::dsp::(squareTables|analogSawTables|analogSquareTables|sawTables)$'
    '^deluge::modulation::params::getPatchedParamShortName\(unsigned char\)::NAMES$'
)
$CombinedAllowRegex = [regex]::new(($AllowedPatterns -join '|'), [System.Text.RegularExpressions.RegexOptions]::Compiled)

function Find-DisallowedMutableGlobals {
    param(
        [Parameter(Mandatory = $true)]
        [AllowEmptyCollection()]
        [string[]]$NmLines
    )

    $disallowed = New-Object System.Collections.Generic.List[string]
    # Skip empty/whitespace lines produced by llvm-nm between archive members
    foreach ($line in $NmLines) {
        if ([string]::IsNullOrWhiteSpace($line)) {
            continue
        }
        if ($line -match '^[0-9a-fA-F]+\s+[DdBbSsGgCc]\s+(.+)$') {
            $rawSym = $Matches[1]
            $normSym = Normalize-MsvcDemangledSymbol -RawSymbol $rawSym
            if (-not $CombinedAllowRegex.IsMatch($normSym)) {
                $disallowed.Add($normSym)
            }
        }
    }
    return $disallowed
}

function Invoke-SelfTest {
    Write-Host '[audit-globals] Running synthetic red-then-green self-test...'

    $redLines = @(
        '00000000 D int g_bad_dsp_global[16]'
        '00000000 D int deluge::dsp::Voice::g_bad_voice_cache'
        '00000000 D class Song *g_bad_song_ptr'
    )
    $redHits = @(Find-DisallowedMutableGlobals -NmLines $redLines)
    if ($redHits.Count -ne 3) {
        [Console]::Error.WriteLine("Self-test RED check failed: expected 3 disallowed symbols, got $($redHits.Count).")
        exit 1
    }
    Write-Host "[audit-globals] RED check passed (caught disallowed globals: $($redHits -join ', '))"

    $greenLines = @(
        '00000000 D int paramRanges[128]'
        '00000000 D class Song *currentSong'
        '00000000 B int *paramNeutralValues'
        "00000000 D class GeneralMemoryAllocator ``public: static class GeneralMemoryAllocator & __cdecl GeneralMemoryAllocator::get(void)'::``2'::instance"
        "00000000 D ``char const * __cdecl deluge::modulation::params::getPatchedParamShortName(unsigned char)'::``2'::NAMES[66]"
        "00000000 D struct std::atomic<void (__cdecl *)(bool, unsigned __int64)> deluge::vst::``anonymous namespace'::g_violationCb"
        "00000000 D private: static int deluge::vst::``anonymous namespace'::g_rtAllocViolations"
        "00000000 D void (__cdecl * deluge::vst::``anonymous namespace'::g_violationCb)(char const *)"
        '00000000 B public: static class GeneralMemoryAllocator GeneralMemoryAllocator::get(void)::instance'
        '00000000 D struct PlaybackHandler playbackHandler'
        '00000000 D float exp2tab[2048]'
        '00000000 B public: static int *DxEngine::exp2tab'
        '00000000 B private: static int PitchEnv::unit_'
        '00000000 D const char * const deluge::modulation::params::getPatchedParamShortName(unsigned char)::NAMES[66]'
        "00000000 D const Foo::``vftable'"
        "00000000 D struct Foo::``RTTI Complete Object Locator'"
        "00000000 D class Foo ``RTTI Type Descriptor'"
        "00000000 B ``local static guard'{1}"
        "00000000 B Foo::``local static guard'{1}"
        "00000000 D ``string'"
        '00000000 B int x::$S1'
        '00000000 B _Avx2WmemEnabledWeakValue'
        "00000000 B unsigned __int64 ``extern ""C"" __local_stdio_printf_options'::``2'::_OptionsStorage"
        '00000000 D __local_vftable'
        '00000000 D __odr_asan.foo'
        '00000000 D ___asan_globals_registered'
        '00000000 D _tls_used'
        '00000000 D .CRT$XCU'
    )
    $greenHits = @(Find-DisallowedMutableGlobals -NmLines $greenLines)
    if ($greenHits.Count -ne 0) {
        [Console]::Error.WriteLine("Self-test GREEN check failed: unexpected disallowed symbols: $($greenHits -join ', ')")
        exit 1
    }
    Write-Host '[audit-globals] GREEN check passed (all allowlisted & MSVC-metadata symbols accepted).'
    Write-Host 'OK: Self-test red-then-green verification passed'
    exit 0
}

if ($PSCmdlet.ParameterSetName -eq 'SelfTest') {
    Invoke-SelfTest
}

if ($PSCmdlet.ParameterSetName -eq 'TestInput') {
    if (-not (Test-Path -LiteralPath $TestInput)) {
        [Console]::Error.WriteLine("ERROR: TestInput does not exist: $TestInput")
        exit 2
    }
    $nmLines = @(Get-Content -LiteralPath $TestInput)
    $label = $TestInput
}
else {
    if (-not (Test-Path -LiteralPath $Target)) {
        [Console]::Error.WriteLine("ERROR: Target does not exist: $Target")
        exit 2
    }

    $llvmNm = Get-Command 'llvm-nm' -ErrorAction SilentlyContinue | Select-Object -First 1
    if (-not $llvmNm) {
        [Console]::Error.WriteLine("ERROR: 'llvm-nm' not found in PATH. Run '. .\scripts\windows\enter-dev-env.ps1' first.")
        exit 2
    }

    $prevEap = $ErrorActionPreference
    $ErrorActionPreference = 'Continue'
    try {
        $nmLines = @(& $llvmNm.Source --defined-only --demangle $Target)
        $nmExit = $LASTEXITCODE
    }
    finally {
        $ErrorActionPreference = $prevEap
    }
    if ($nmExit -ne 0) {
        [Console]::Error.WriteLine("ERROR: llvm-nm failed with exit code $nmExit on '$Target'")
        exit 2
    }
    # Note: llvm-nm outputs empty blank lines between COFF archive members, and PowerShell's
    # @(& $llvmNm.Source ...) wraps stdout lines; filter out empty strings before passing
    # to Find-DisallowedMutableGlobals (whose [string[]]$NmLines parameter forbids empty strings by default unless filtered).
    $nmLines = @($nmLines | Where-Object { $_ -ne $null -and $_ -ne '' })
    $label = $Target
}

$disallowed = @(Find-DisallowedMutableGlobals -NmLines $nmLines)
if ($disallowed.Count -gt 0) {
    [Console]::Error.WriteLine("FAILED: Mutable non-const globals detected in ${label}:")
    foreach ($sym in $disallowed) {
        [Console]::Error.WriteLine($sym)
    }
    exit 1
}

Write-Host "OK: Zero disallowed mutable DSP/audio/pool/PRNG/buffer globals in $label"
exit 0
