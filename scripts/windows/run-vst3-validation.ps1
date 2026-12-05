<#
.SYNOPSIS
    Runs the Tier 2 headless Windows VST3 validation suite:
      1. Steinberg VST3 SDK validator.exe
      2. Tracktion pluginval.exe (strictness >= 5, synchronous Process.Start + WaitForExit + log check)
      3. Custom C++ deluge_vst3_smoke_host.exe (if built in target build dir)
.DESCRIPTION
    Usage:
      scripts/windows/run-vst3-validation.ps1 [OPTIONS] [BuildDirOrPreset]

    Examples:
      scripts/windows/run-vst3-validation.ps1
      scripts/windows/run-vst3-validation.ps1 windows-clangcl-release
      scripts/windows/run-vst3-validation.ps1 build\windows-clangcl-asan -SkipGuiTests
#>

[CmdletBinding()]
param(
    [Parameter(Position = 0)]
    [string]$BuildArg = 'build\windows-clangcl-release',

    [int]$Strictness = 5,

    [int]$TimeoutMs = 60000,

    [switch]$SkipGuiTests,

    [switch]$NoSmokeHost
)

$ErrorActionPreference = 'Stop'

$ScriptDir = $PSScriptRoot
$RepoRoot = (Resolve-Path (Join-Path (Join-Path $ScriptDir '..') '..')).Path

function Resolve-BuildDirectory {
    param([Parameter(Mandatory = $true)][string]$InputArg)

    $candidates = @(
        $InputArg,
        (Join-Path $RepoRoot $InputArg),
        (Join-Path (Join-Path $RepoRoot 'build') $InputArg)
    )
    foreach ($candidate in $candidates) {
        if (Test-Path -LiteralPath $candidate -PathType Container) {
            return (Resolve-Path -LiteralPath $candidate).Path
        }
    }
    throw "Build directory not found for '$InputArg'."
}

function Find-Vst3Bundle {
    param(
        [Parameter(Mandatory = $true)][string]$SearchRoot,
        [Parameter(Mandatory = $true)][string]$Name
    )
    $bundle = Get-ChildItem -LiteralPath $SearchRoot -Recurse -Depth 6 -Directory -Filter "$Name.vst3" -ErrorAction SilentlyContinue |
        Select-Object -First 1
    if (-not $bundle) {
        throw "$Name.vst3 not found under '$SearchRoot'. Build it first (e.g. cmake --build ... --target ${Name}_VST3)."
    }
    return $bundle.FullName
}

function Resolve-ToolBinary {
    param(
        [Parameter(Mandatory = $true)][AllowEmptyString()][AllowNull()][string[]]$Candidates,
        [Parameter(Mandatory = $true)][string]$CommandName
    )
    foreach ($c in $Candidates) {
        if (-not [string]::IsNullOrWhiteSpace($c) -and (Test-Path -LiteralPath $c -PathType Leaf)) {
            return (Resolve-Path -LiteralPath $c).Path
        }
    }
    $cmd = Get-Command $CommandName -ErrorAction SilentlyContinue | Select-Object -First 1
    if ($cmd) {
        return $cmd.Source
    }
    return $null
}

function Format-WindowsArgumentString {
    param([Parameter(Mandatory = $true)][string[]]$Arguments)
    $quoted = foreach ($arg in $Arguments) {
        if ([string]::IsNullOrEmpty($arg) -or $arg -match '[\s"]') {
            '"' + ($arg -replace '(\\*)"', '$1$1\"' -replace '(\\+)$', '$1$1') + '"'
        }
        else {
            $arg
        }
    }
    return ($quoted -join ' ')
}

function Invoke-PluginvalChecked {
    param(
        [Parameter(Mandatory = $true)][string]$PluginvalExe,
        [Parameter(Mandatory = $true)][string]$BundlePath,
        [Parameter(Mandatory = $true)][string]$PluginName
    )

    $logDir = Join-Path ([System.IO.Path]::GetTempPath()) ("deluge-pluginval-" + [guid]::NewGuid().ToString('N').Substring(0, 8))
    New-Item -ItemType Directory -Force -Path $logDir | Out-Null

    try {
        $argList = @(
            '--strictness-level', "$Strictness",
            '--timeout-ms', "$TimeoutMs"
        )
        if ($SkipGuiTests) {
            $argList += '--skip-gui-tests'
        }
        $argList += @('--output-dir', $logDir, '--validate', $BundlePath)

        $argString = Format-WindowsArgumentString -Arguments $argList
        # Prebuilt pluginval.exe uses /SUBSYSTEM:WINDOWS, which returns asynchronously if invoked directly from PowerShell.
        $psi = New-Object System.Diagnostics.ProcessStartInfo
        $psi.FileName = $PluginvalExe
        $psi.Arguments = $argString
        $psi.UseShellExecute = $false
        $psi.CreateNoWindow = $true
        $proc = [System.Diagnostics.Process]::Start($psi)
        if (-not $proc) {
            throw "Failed to start pluginval.exe for $PluginName"
        }
        try {
            $null = $proc.Handle
            $proc.WaitForExit()
            $exitCode = $proc.ExitCode
        }
        finally {
            $proc.Dispose()
        }
        if ($null -eq $exitCode -or $exitCode -ne 0) {
            throw "pluginval.exe exited with code $exitCode for $PluginName"
        }

        $logFiles = @(Get-ChildItem -LiteralPath $logDir -File -Recurse -ErrorAction SilentlyContinue)
        if ($logFiles.Count -eq 0) {
            throw "pluginval.exe produced no output log under '$logDir' for $PluginName (possible premature/async exit)."
        }

        $hasSuccess = $false
        $hasFailure = $false
        foreach ($lf in $logFiles) {
            $content = Get-Content -LiteralPath $lf.FullName -Raw
            Write-Host $content
            if ($content -match '(?im)All tests completed successfully' -or
                ($content -match '(?im)^\s*SUCCESS\s*$' -and $content -notmatch '(?im)(?:Number of (?:failed tests|tests failed)|Tests failed)\s*:\s*[1-9]\d*')) {
                $hasSuccess = $true
            }
            if ($content -match '(?im)(?:^|!+\s*|\*+\s*)(?:FAILED|Test \d+ failed|ERROR:|timed out|crashed)\b' -or
                $content -match '(?im)(?:Number of (?:failed tests|tests failed)|Tests failed)\s*:\s*[1-9]\d*') {
                $hasFailure = $true
            }
        }

        if ($hasFailure -or (-not $hasSuccess)) {
            throw "pluginval log verification failed for $PluginName (hasSuccess=$hasSuccess, hasFailure=$hasFailure)."
        }
    }
    finally {
        if (Test-Path -LiteralPath $logDir) {
            Remove-Item -LiteralPath $logDir -Recurse -Force -ErrorAction SilentlyContinue
        }
    }
}

$BuildDir = Resolve-BuildDirectory -InputArg $BuildArg
$SynthVst3 = Find-Vst3Bundle -SearchRoot $BuildDir -Name 'DelugeSynth'
$FxVst3 = Find-Vst3Bundle -SearchRoot $BuildDir -Name 'DelugeFX'

$Validator = Resolve-ToolBinary -CommandName 'validator.exe' -Candidates @(
    $env:VALIDATOR_BIN,
    (Join-Path (Join-Path (Join-Path $RepoRoot 'build') 'tools') 'validator.exe'),
    (Join-Path (Join-Path (Join-Path (Join-Path (Join-Path $RepoRoot 'build') 'tools') 'vst3sdk-build') 'bin') (Join-Path 'Release' 'validator.exe')),
    (Join-Path (Join-Path (Join-Path (Join-Path (Join-Path $RepoRoot 'build') 'tools') 'vst3sdk-build') 'bin') (Join-Path 'Debug' 'validator.exe'))
)
if (-not $Validator) {
    throw "Steinberg VST3 validator.exe not found. Run 'pwsh scripts/windows/build-validators.ps1' first."
}

$Pluginval = Resolve-ToolBinary -CommandName 'pluginval.exe' -Candidates @(
    $env:PLUGINVAL_BIN,
    (Join-Path (Join-Path (Join-Path $RepoRoot 'build') 'tools') 'pluginval.exe')
)
if (-not $Pluginval) {
    throw "pluginval.exe not found. Run 'pwsh scripts/windows/build-validators.ps1' first."
}

Write-Host '=== Tier 2 VST3 Validation (Windows) ==='
Write-Host "Build dir   : $BuildDir"
Write-Host "DelugeSynth : $SynthVst3"
Write-Host "DelugeFX    : $FxVst3"
Write-Host "validator   : $Validator"
Write-Host "pluginval   : $Pluginval (strictness=$Strictness, timeout=${TimeoutMs}ms, skip-gui=$($SkipGuiTests.IsPresent))"
Write-Host ''

function Invoke-NativeChecked {
    param(
        [Parameter(Mandatory = $true)][string]$Exe,
        [Parameter(Mandatory = $true)][string[]]$Arguments,
        [Parameter(Mandatory = $true)][string]$FailureMessage
    )
    # Prevent Windows PowerShell 5.1 from turning native stderr progress/warnings into terminating errors.
    $prevEap = $ErrorActionPreference
    $ErrorActionPreference = 'Continue'
    try {
        & $Exe @Arguments
        $ec = $LASTEXITCODE
    }
    finally {
        $ErrorActionPreference = $prevEap
    }
    if ($ec -ne 0) {
        throw "$FailureMessage (exit $ec)"
    }
}

Write-Host '--- [1/3] Steinberg VST3 validator: DelugeSynth.vst3 ---'
Invoke-NativeChecked -Exe $Validator -Arguments @($SynthVst3) -FailureMessage 'Steinberg validator.exe failed on DelugeSynth.vst3'

Write-Host ''
Write-Host '--- [1/3] Steinberg VST3 validator: DelugeFX.vst3 ---'
Invoke-NativeChecked -Exe $Validator -Arguments @($FxVst3) -FailureMessage 'Steinberg validator.exe failed on DelugeFX.vst3'

Write-Host ''
Write-Host '--- [2/3] Tracktion pluginval: DelugeSynth.vst3 ---'
Invoke-PluginvalChecked -PluginvalExe $Pluginval -BundlePath $SynthVst3 -PluginName 'DelugeSynth.vst3'

Write-Host ''
Write-Host '--- [2/3] Tracktion pluginval: DelugeFX.vst3 ---'
Invoke-PluginvalChecked -PluginvalExe $Pluginval -BundlePath $FxVst3 -PluginName 'DelugeFX.vst3'

if (-not $NoSmokeHost) {
    $smokeHost = Get-ChildItem -LiteralPath $BuildDir -Recurse -Depth 5 -File -Filter 'deluge_vst3_smoke_host.exe' -ErrorAction SilentlyContinue |
        Select-Object -First 1
    if ($smokeHost) {
        Write-Host ''
        Write-Host '--- [3/3] deluge_vst3_smoke_host.exe ---'
        $smokeArgs = @()
        if ($SkipGuiTests) {
            $smokeArgs += '--no-gui'
        }
        $smokeArgs += @($SynthVst3, $FxVst3, (Join-Path (Join-Path $RepoRoot 'tests') 'fixtures'))
        Invoke-NativeChecked -Exe $smokeHost.FullName -Arguments $smokeArgs -FailureMessage 'deluge_vst3_smoke_host.exe failed'
    }
    else {
        Write-Host ''
        Write-Host "--- [3/3] deluge_vst3_smoke_host.exe not built in $BuildDir, skipping ---"
    }
}

Write-Host ''
Write-Host 'ALL TIER 2 VST3 VALIDATION CHECKS PASSED.'
