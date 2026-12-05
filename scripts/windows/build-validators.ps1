<#
.SYNOPSIS
    Builds or downloads Tier 2 & Tier 3 VST3 validation and host tools on Windows
    into build\tools\ and build\host-tools\ (no Administrator privileges required).
.DESCRIPTION
    Mirrors scripts/build-validators.sh for Windows:
      - build\tools\pluginval.exe (Tracktion pluginval v1.0.4: release zip or source fallback)
      - build\tools\validator.exe (Steinberg VST3 SDK validator v3.8.1_build_84)
      - build\host-tools\...\AudioPluginHost.exe (optional via -WithHost)
#>

[CmdletBinding()]
param(
    [switch]$WithHost,
    [switch]$Force
)

$ErrorActionPreference = 'Stop'

$ScriptDir = $PSScriptRoot
$RepoRoot = (Resolve-Path (Join-Path (Join-Path $ScriptDir '..') '..')).Path
$ToolsDir = Join-Path (Join-Path $RepoRoot 'build') 'tools'

$PluginvalTag = if ($env:PLUGINVAL_TAG) { $env:PLUGINVAL_TAG } else { 'v1.0.4' }
$Vst3SdkTag = if ($env:VST3SDK_TAG) { $env:VST3SDK_TAG } else { 'v3.8.1_build_84' }

New-Item -ItemType Directory -Force -Path $ToolsDir | Out-Null

function Assert-Tool {
    param([Parameter(Mandatory = $true)][string]$Name)
    $cmd = Get-Command $Name -ErrorAction SilentlyContinue | Select-Object -First 1
    if (-not $cmd) {
        throw "Required command '$Name' not found in PATH. Run '. .\scripts\windows\enter-dev-env.ps1' first."
    }
    return $cmd.Source
}

function Invoke-Checked {
    param(
        [Parameter(Mandatory = $true)][string]$Exe,
        [Parameter(Mandatory = $true)][string[]]$Arguments
    )
    # Prevent Windows PowerShell 5.1 from treating git/cmake stderr progress output as a terminating error.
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
        throw "Command failed (exit $ec): $Exe $($Arguments -join ' ')"
    }
}

function Get-CpuJobs {
    if ($env:NUMBER_OF_PROCESSORS -and ($env:NUMBER_OF_PROCESSORS -as [int]) -gt 0) {
        return [int]$env:NUMBER_OF_PROCESSORS
    }
    return 4
}

function Build-PluginvalFromSource {
    $pvSrc = Join-Path $ToolsDir 'pluginval-src'
    $pvBuild = Join-Path $ToolsDir 'pluginval-build'
    $target = Join-Path $ToolsDir 'pluginval.exe'

    Assert-Tool 'cmake' | Out-Null
    Assert-Tool 'ninja' | Out-Null
    Assert-Tool 'clang-cl' | Out-Null

    $hasLocalJuce = Test-Path -LiteralPath (Join-Path (Join-Path (Join-Path $pvSrc 'modules') 'juce') 'CMakeLists.txt') -PathType Leaf
    if ((-not $Force) -and $hasLocalJuce -and (Test-Path -LiteralPath (Join-Path $pvSrc 'CMakeLists.txt') -PathType Leaf)) {
        Write-Host "[build-validators] Using existing pluginval source tree at $pvSrc"
    }
    else {
        if (-not (Get-Command 'git' -ErrorAction SilentlyContinue)) {
            throw "pluginval prebuilt download failed, '$pvSrc' is not pre-populated, and 'git' is not installed in PATH. Install Git ('winget install Git.Git') or pre-populate '$pvSrc' with 'modules\juce'."
        }
        if (-not (Test-Path -LiteralPath (Join-Path $pvSrc '.git') -PathType Container)) {
            if ($Force -and (Test-Path -LiteralPath $pvSrc)) {
                Remove-Item -LiteralPath $pvSrc -Recurse -Force
            }
            Write-Host "[build-validators] Cloning Tracktion/pluginval ($PluginvalTag)..."
            Invoke-Checked 'git' @('clone', '--depth', '1', '--branch', $PluginvalTag, 'https://github.com/Tracktion/pluginval.git', $pvSrc)
        }
        elseif ($Force) {
            $prevEap = $ErrorActionPreference
            $ErrorActionPreference = 'Continue'
            try { & git -C $pvSrc fetch --depth 1 origin "refs/tags/${PluginvalTag}:refs/tags/${PluginvalTag}" } finally { $ErrorActionPreference = $prevEap }
            Invoke-Checked 'git' @('-C', $pvSrc, 'checkout', $PluginvalTag)
        }

        Write-Host '[build-validators] Initializing pluginval JUCE submodule...'
        Invoke-Checked 'git' @('-C', $pvSrc, 'submodule', 'update', '--init', '--depth', '1', 'modules/juce')
    }

    if ($Force -and (Test-Path -LiteralPath $pvBuild)) {
        Remove-Item -LiteralPath $pvBuild -Recurse -Force
    }

    Invoke-Checked 'cmake' @(
        '-S', $pvSrc,
        '-B', $pvBuild,
        '-G', 'Ninja',
        '-DCMAKE_BUILD_TYPE=Release',
        '-DCMAKE_C_COMPILER=clang-cl',
        '-DCMAKE_CXX_COMPILER=clang-cl'
    )
    Invoke-Checked 'cmake' @('--build', $pvBuild, '--target', 'pluginval', '-j', "$(Get-CpuJobs)")

    $builtBin = Join-Path (Join-Path (Join-Path $pvBuild 'pluginval_artefacts') 'Release') 'pluginval.exe'
    if (-not (Test-Path -LiteralPath $builtBin -PathType Leaf)) {
        $found = Get-ChildItem -LiteralPath $pvBuild -Recurse -Filter 'pluginval.exe' -File -ErrorAction SilentlyContinue | Select-Object -First 1
        if ($found) {
            $builtBin = $found.FullName
        }
    }
    if (-not (Test-Path -LiteralPath $builtBin -PathType Leaf)) {
        throw "pluginval.exe not found after source build under '$pvBuild'."
    }

    Copy-Item -LiteralPath $builtBin -Destination $target -Force
    Write-Host "[build-validators] Built pluginval from source -> $target"
}

function Install-Pluginval {
    $target = Join-Path $ToolsDir 'pluginval.exe'
    if ((-not $Force) -and (Test-Path -LiteralPath $target -PathType Leaf)) {
        Write-Host "[build-validators] pluginval.exe already present at $target, skipping."
        return
    }

    $url = "https://github.com/Tracktion/pluginval/releases/download/$PluginvalTag/pluginval_Windows.zip"
    $tmpDir = Join-Path $ToolsDir ("pluginval-tmp-" + [guid]::NewGuid().ToString('N').Substring(0, 8))
    New-Item -ItemType Directory -Force -Path $tmpDir | Out-Null

    try {
        $zipPath = Join-Path $tmpDir 'pluginval_Windows.zip'
        $unzipDir = Join-Path $tmpDir 'unzipped'
        Write-Host "[build-validators] Trying prebuilt pluginval $PluginvalTag ($url)..."
        try {
            if ($PSVersionTable.PSVersion.Major -lt 6) {
                [System.Net.ServicePointManager]::SecurityProtocol = [System.Net.ServicePointManager]::SecurityProtocol -bor [System.Net.SecurityProtocolType]::Tls12
            }
            Invoke-WebRequest -Uri $url -OutFile $zipPath -UseBasicParsing -TimeoutSec 60
            Expand-Archive -LiteralPath $zipPath -DestinationPath $unzipDir -Force
            $foundExe = Get-ChildItem -LiteralPath $unzipDir -Recurse -Filter 'pluginval.exe' -File | Select-Object -First 1
            if ($foundExe) {
                Copy-Item -LiteralPath $foundExe.FullName -Destination $target -Force
                Write-Host "[build-validators] Installed prebuilt pluginval -> $target"
                return
            }
        }
        catch {
            Write-Warning "[build-validators] Prebuilt download/extract unavailable ($($_.Exception.Message)); building pluginval $PluginvalTag from source..."
        }

        Build-PluginvalFromSource
    }
    finally {
        if (Test-Path -LiteralPath $tmpDir) {
            Remove-Item -LiteralPath $tmpDir -Recurse -Force -ErrorAction SilentlyContinue
        }
    }
}

function Build-Vst3Validator {
    $sdkSrc = Join-Path $ToolsDir 'vst3sdk-src'
    $sdkBuild = Join-Path $ToolsDir 'vst3sdk-build'
    $validatorCmake = Join-Path $ToolsDir 'validator-cmake'
    $targetValidator = Join-Path $ToolsDir 'validator.exe'

    if ((-not $Force) -and (Test-Path -LiteralPath $targetValidator -PathType Leaf)) {
        Write-Host "[build-validators] Steinberg validator already present at $targetValidator, skipping."
        return
    }

    Assert-Tool 'cmake' | Out-Null
    Assert-Tool 'ninja' | Out-Null

    $cCompiler = $null
    if (Get-Command 'cl' -ErrorAction SilentlyContinue) {
        $cCompiler = 'cl'
    }
    elseif (Get-Command 'clang-cl' -ErrorAction SilentlyContinue) {
        $cCompiler = 'clang-cl'
    }
    else {
        throw "Neither 'cl' nor 'clang-cl' found in PATH. Run '. .\scripts\windows\enter-dev-env.ps1' first."
    }

    $hasLocalSdk = (
        (Test-Path -LiteralPath (Join-Path (Join-Path (Join-Path $sdkSrc 'cmake') 'modules') 'SMTG_VST3_SDK.cmake') -PathType Leaf) -and
        (Test-Path -LiteralPath (Join-Path (Join-Path $sdkSrc 'base') 'source') -PathType Container) -and
        (Test-Path -LiteralPath (Join-Path (Join-Path $sdkSrc 'pluginterfaces') 'base') -PathType Container) -and
        (Test-Path -LiteralPath (Join-Path (Join-Path (Join-Path (Join-Path (Join-Path $sdkSrc 'public.sdk') 'samples') 'vst-hosting') 'validator') 'CMakeLists.txt') -PathType Leaf)
    )

    if ((-not $Force) -and $hasLocalSdk) {
        Write-Host "[build-validators] Using existing VST3 SDK source tree at $sdkSrc"
    }
    elseif (Get-Command 'git' -ErrorAction SilentlyContinue) {
        if (-not (Test-Path -LiteralPath (Join-Path $sdkSrc '.git') -PathType Container)) {
            if ($Force -and (Test-Path -LiteralPath $sdkSrc)) {
                Remove-Item -LiteralPath $sdkSrc -Recurse -Force
            }
            Write-Host "[build-validators] Cloning steinbergmedia/vst3sdk ($Vst3SdkTag)..."
            Invoke-Checked 'git' @('clone', '--depth', '1', '--branch', $Vst3SdkTag, '--recursive', '--shallow-submodules', 'https://github.com/steinbergmedia/vst3sdk.git', $sdkSrc)
        }
        elseif ($Force) {
            Write-Host "[build-validators] Refreshing steinbergmedia/vst3sdk ($Vst3SdkTag)..."
            $prevEap = $ErrorActionPreference
            $ErrorActionPreference = 'Continue'
            try { & git -C $sdkSrc fetch --depth 1 origin "refs/tags/${Vst3SdkTag}:refs/tags/${Vst3SdkTag}" } finally { $ErrorActionPreference = $prevEap }
            Invoke-Checked 'git' @('-C', $sdkSrc, 'checkout', $Vst3SdkTag)
            Invoke-Checked 'git' @('-C', $sdkSrc, 'submodule', 'update', '--init', '--recursive', '--depth', '1')
        }
    }
    elseif ($hasLocalSdk) {
        Write-Warning "[build-validators] 'git' not found in PATH; using existing VST3 SDK source tree at $sdkSrc."
    }
    else {
        throw "VST3 SDK source not found at '$sdkSrc' and 'git' is not installed in PATH. Install Git ('winget install Git.Git') or pre-populate '$sdkSrc' with submodules (base, pluginterfaces, public.sdk)."
    }

    # Minimal standalone CMake wrapper for Steinberg validator (matches scripts/build-validators.sh:179-200)
    New-Item -ItemType Directory -Force -Path $validatorCmake | Out-Null
    $cmakeContent = @'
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
'@
    Set-Content -LiteralPath (Join-Path $validatorCmake 'CMakeLists.txt') -Value $cmakeContent -Encoding ASCII

    if ($Force -and (Test-Path -LiteralPath $sdkBuild)) {
        Remove-Item -LiteralPath $sdkBuild -Recurse -Force
    }

    Write-Host "[build-validators] Configuring Steinberg VST3 SDK validator (compiler=$cCompiler)..."
    Invoke-Checked 'cmake' @(
        '-S', $validatorCmake,
        '-B', $sdkBuild,
        '-G', 'Ninja',
        '-DCMAKE_BUILD_TYPE=Release',
        "-DCMAKE_C_COMPILER=$cCompiler",
        "-DCMAKE_CXX_COMPILER=$cCompiler"
    )

    Write-Host '[build-validators] Building validator target...'
    Invoke-Checked 'cmake' @('--build', $sdkBuild, '--target', 'validator', '-j', "$(Get-CpuJobs)")

    $builtValidator = Join-Path (Join-Path (Join-Path $sdkBuild 'bin') 'Release') 'validator.exe'
    if (-not (Test-Path -LiteralPath $builtValidator -PathType Leaf)) {
        $found = Get-ChildItem -LiteralPath $sdkBuild -Recurse -Filter 'validator.exe' -File -ErrorAction SilentlyContinue | Select-Object -First 1
        if ($found) {
            $builtValidator = $found.FullName
        }
    }
    if (-not (Test-Path -LiteralPath $builtValidator -PathType Leaf)) {
        throw "validator.exe missing after build under '$sdkBuild'."
    }

    Copy-Item -LiteralPath $builtValidator -Destination $targetValidator -Force
    Write-Host "[build-validators] Built validator -> $targetValidator"
}

function Build-AudioPluginHost {
    $hostBuild = Join-Path (Join-Path $RepoRoot 'build') 'host-tools'
    $existingHost = $null
    if (Test-Path -LiteralPath $hostBuild -PathType Container) {
        $existingHost = Get-ChildItem -LiteralPath $hostBuild -Recurse -Filter 'AudioPluginHost.exe' -File -ErrorAction SilentlyContinue | Select-Object -First 1
    }
    if ((-not $Force) -and $existingHost) {
        Write-Host "[build-validators] AudioPluginHost.exe already built at $($existingHost.FullName), skipping."
        return
    }

    Assert-Tool 'cmake' | Out-Null
    Assert-Tool 'ninja' | Out-Null
    Assert-Tool 'clang-cl' | Out-Null

    # Reuse fetched JUCE/deps from build\windows-clangcl-release\_deps if available
    $extraArgs = New-Object System.Collections.Generic.List[string]
    $releaseDeps = Join-Path (Join-Path (Join-Path $RepoRoot 'build') 'windows-clangcl-release') '_deps'
    $depMap = @{
        'juce-src'              = 'FETCHCONTENT_SOURCE_DIR_JUCE'
        'argon-src'             = 'FETCHCONTENT_SOURCE_DIR_ARGON'
        'simde-src'             = 'FETCHCONTENT_SOURCE_DIR_SIMDE'
        'etl-src'               = 'FETCHCONTENT_SOURCE_DIR_ETL'
        'microsoft.gsl-src'     = 'FETCHCONTENT_SOURCE_DIR_MICROSOFT.GSL'
        'r8brain-free-src-src'  = 'FETCHCONTENT_SOURCE_DIR_R8BRAIN-FREE-SRC'
    }
    foreach ($entry in $depMap.GetEnumerator()) {
        $depDir = Join-Path $releaseDeps $entry.Key
        if (Test-Path -LiteralPath $depDir -PathType Container) {
            $extraArgs.Add("-D$($entry.Value)=$depDir")
        }
    }

    if ($Force -and (Test-Path -LiteralPath $hostBuild)) {
        Remove-Item -LiteralPath $hostBuild -Recurse -Force
    }

    Write-Host "[build-validators] Configuring AudioPluginHost in $hostBuild..."
    $cmakeArgs = @(
        '-S', $RepoRoot,
        '-B', $hostBuild,
        '-G', 'Ninja',
        '-DCMAKE_BUILD_TYPE=Release',
        '-DCMAKE_C_COMPILER=clang-cl',
        '-DCMAKE_CXX_COMPILER=clang-cl',
        '-DBUILD_TESTING=OFF',
        '-DDELUGE_VST_BUILD_HOST=ON'
    ) + $extraArgs.ToArray()
    Invoke-Checked 'cmake' $cmakeArgs

    Write-Host '[build-validators] Building AudioPluginHost...'
    Invoke-Checked 'cmake' @('--build', $hostBuild, '--target', 'AudioPluginHost', '-j', "$(Get-CpuJobs)")

    $builtHost = Get-ChildItem -LiteralPath $hostBuild -Recurse -Filter 'AudioPluginHost.exe' -File -ErrorAction SilentlyContinue | Select-Object -First 1
    if (-not $builtHost) {
        throw "AudioPluginHost.exe not found under '$hostBuild'."
    }
    Write-Host "[build-validators] Built AudioPluginHost -> $($builtHost.FullName)"
}

Install-Pluginval
Build-Vst3Validator

if ($WithHost) {
    Build-AudioPluginHost
}

Write-Host '[build-validators] Done.'
