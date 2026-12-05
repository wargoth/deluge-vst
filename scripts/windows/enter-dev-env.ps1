<#
.SYNOPSIS
    Enters the Visual Studio 2022 x64 Developer Shell and configures PATH for
    ClangCL (clang-cl, llvm-nm), MSVC host tools, CMake, Ninja, and ASan DLLs.
.DESCRIPTION
    Dot-source this script from PowerShell so environment variables (PATH,
    INCLUDE, LIB) persist in your active session:
        . .\scripts\windows\enter-dev-env.ps1
#>

$ErrorActionPreference = 'Stop'

if ($MyInvocation.InvocationName -ne '.') {
    Write-Warning "Dot-source this script ('. .\scripts\windows\enter-dev-env.ps1') so environment variables persist in your current shell."
}

function Add-PathFrontIfPresent {
    param(
        [Parameter(Mandatory = $true)]
        [string]$Directory
    )
    if (-not (Test-Path -LiteralPath $Directory -PathType Container)) {
        return
    }
    $normalized = $Directory.TrimEnd('\')
    $existing = @()
    if ($env:PATH) {
        $existing = $env:PATH -split ';' | Where-Object { $_ -and ($_.TrimEnd('\') -ine $normalized) }
    }
    $env:PATH = (@($normalized) + $existing) -join ';'
}

$programFilesX86 = ${env:ProgramFiles(x86)}
if (-not $programFilesX86) {
    throw "ProgramFiles(x86) environment variable is not set; cannot locate vswhere.exe."
}

$vswhere = Join-Path (Join-Path (Join-Path $programFilesX86 'Microsoft Visual Studio') 'Installer') 'vswhere.exe'
if (-not (Test-Path -LiteralPath $vswhere -PathType Leaf)) {
    throw "vswhere.exe not found at '$vswhere'. Install Visual Studio 2022 Build Tools or Community first."
}

$vsInstallLines = @(& $vswhere -latest -products * -version '[17.0,18.0)' -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath)
$vsExit = $LASTEXITCODE
$vsInstallPath = $vsInstallLines | Where-Object { -not [string]::IsNullOrWhiteSpace($_) } | Select-Object -First 1
if ($vsExit -ne 0 -or [string]::IsNullOrWhiteSpace($vsInstallPath)) {
    $vsInstallLines = @(& $vswhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath)
    $vsExit = $LASTEXITCODE
    $vsInstallPath = $vsInstallLines | Where-Object { -not [string]::IsNullOrWhiteSpace($_) } | Select-Object -First 1
}
if ($vsExit -ne 0 -or [string]::IsNullOrWhiteSpace($vsInstallPath)) {
    throw "No Visual Studio installation with Microsoft.VisualStudio.Component.VC.Tools.x86.x64 found via vswhere.exe."
}
$vsInstallPath = $vsInstallPath.Trim()

$devShellDll = Join-Path (Join-Path (Join-Path $vsInstallPath 'Common7') 'Tools') 'Microsoft.VisualStudio.DevShell.dll'
if (-not (Test-Path -LiteralPath $devShellDll -PathType Leaf)) {
    throw "Microsoft.VisualStudio.DevShell.dll not found at '$devShellDll'."
}

Import-Module $devShellDll
Enter-VsDevShell -VsInstallPath $vsInstallPath -Arch amd64 -HostArch amd64 -SkipAutomaticLocation

function Get-LatestToolsetVersionDir {
    param([Parameter(Mandatory = $true)][string]$RootPath)
    return Get-ChildItem -LiteralPath $RootPath -Directory |
        Sort-Object -Property @{
            Expression = {
                $raw = $_.Name -replace '[^0-9.].*$', ''
                if ($raw -match '^\d+$') {
                    $raw = "$raw.0"
                }
                $ver = [version]'0.0'
                if ([version]::TryParse($raw, [ref]$ver)) { $ver } else { [version]'0.0' }
            }
            Descending = $true
        }, @{ Expression = 'Name'; Descending = $true } |
        Select-Object -First 1
}

# 1. Clang ASan runtime DLL directory (lower priority fallback; MSVC Hostx64\x64 added after so MSVC's
#    Win11-24H2-compatible clang_rt.asan_dynamic-x86_64.dll takes precedence over LLVM 19's older DLL).
$clangAsanDir = $null
$clangClProbe = Get-Command 'clang-cl' -ErrorAction SilentlyContinue | Select-Object -First 1
if (-not $clangClProbe) {
    $llvmBinCandidate = Join-Path (Join-Path (Join-Path (Join-Path $vsInstallPath 'VC') 'Tools') 'Llvm') (Join-Path 'x64' 'bin')
    $clangClExe = Join-Path $llvmBinCandidate 'clang-cl.exe'
    if (Test-Path -LiteralPath $clangClExe -PathType Leaf) {
        $clangClProbe = Get-Command $clangClExe -ErrorAction SilentlyContinue | Select-Object -First 1
    }
}
if ($clangClProbe) {
    $prevEap = $ErrorActionPreference
    $ErrorActionPreference = 'Continue'
    try {
        $resourceDir = & $clangClProbe.Source -print-resource-dir 2>$null | Select-Object -First 1
        if ($LASTEXITCODE -eq 0 -and -not [string]::IsNullOrWhiteSpace($resourceDir)) {
            $candidate = Join-Path (Join-Path $resourceDir.Trim() 'lib') 'windows'
            if (Test-Path -LiteralPath $candidate -PathType Container) {
                $clangAsanDir = $candidate
            }
        }
    }
    finally {
        $ErrorActionPreference = $prevEap
    }
}
if (-not $clangAsanDir) {
    $clangLibRoot = Join-Path (Join-Path (Join-Path (Join-Path (Join-Path $vsInstallPath 'VC') 'Tools') 'Llvm') 'x64') 'lib'
    $clangVerRoot = Join-Path $clangLibRoot 'clang'
    if (Test-Path -LiteralPath $clangVerRoot -PathType Container) {
        $latestClangVer = Get-LatestToolsetVersionDir -RootPath $clangVerRoot
        if ($latestClangVer) {
            $clangAsanDir = Join-Path (Join-Path $latestClangVer.FullName 'lib') 'windows'
        }
    }
}
if ($clangAsanDir) {
    Add-PathFrontIfPresent -Directory $clangAsanDir
}

# 2. VS bundled LLVM x64 bin (clang-cl.exe, lld-link.exe, llvm-nm.exe): <VS>\VC\Tools\Llvm\x64\bin
$llvmBin = Join-Path (Join-Path (Join-Path (Join-Path $vsInstallPath 'VC') 'Tools') 'Llvm') (Join-Path 'x64' 'bin')
Add-PathFrontIfPresent -Directory $llvmBin

# 3. MSVC host bin (cl.exe, link.exe, MSVC ASan DLLs): <VS>\VC\Tools\MSVC\<ver>\bin\Hostx64\x64
#    Must precede LLVM's lib\windows on PATH so the MSVC-updated clang_rt.asan_dynamic-x86_64.dll is loaded.
$msvcRoot = Join-Path (Join-Path (Join-Path $vsInstallPath 'VC') 'Tools') 'MSVC'
if (Test-Path -LiteralPath $msvcRoot -PathType Container) {
    $latestMsvcVer = Get-LatestToolsetVersionDir -RootPath $msvcRoot
    if ($latestMsvcVer) {
        $msvcHostBin = Join-Path (Join-Path $latestMsvcVer.FullName 'bin') (Join-Path 'Hostx64' 'x64')
        Add-PathFrontIfPresent -Directory $msvcHostBin
    }
}

if ([string]::IsNullOrWhiteSpace($env:INCLUDE)) {
    throw "INCLUDE environment variable is empty after Enter-VsDevShell."
}
if ([string]::IsNullOrWhiteSpace($env:LIB)) {
    throw "LIB environment variable is empty after Enter-VsDevShell."
}

$requiredTools = @('clang-cl', 'cmake', 'ninja', 'llvm-nm')
$missing = @()
$resolved = @{}
foreach ($tool in $requiredTools) {
    $cmd = Get-Command $tool -ErrorAction SilentlyContinue | Select-Object -First 1
    if (-not $cmd) {
        $missing += $tool
    }
    else {
        $resolved[$tool] = $cmd.Source
    }
}

if ($missing.Count -gt 0) {
    throw ("Required toolchain command(s) not found in PATH: {0}. Ensure VS ClangCL (Microsoft.VisualStudio.Component.VC.Llvm.Clang), CMake, and Ninja are installed." -f ($missing -join ', '))
}

Write-Host "[enter-dev-env] VS 2022 : $vsInstallPath"
foreach ($tool in $requiredTools) {
    Write-Host ("[enter-dev-env] {0,-8}: {1}" -f $tool, $resolved[$tool])
}
