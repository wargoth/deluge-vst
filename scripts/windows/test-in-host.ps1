<#
.SYNOPSIS
    Tier 3 interactive Windows VST3 host & Standalone testing helper.
.DESCRIPTION
    Optionally installs DelugeSynth.vst3 and DelugeFX.vst3 into the Windows
    user VST3 folder (%LOCALAPPDATA%\Programs\Common\VST3\) or system VST3
    folder (C:\Program Files\Common Files\VST3\ with -SystemInstall), and
    launches AudioPluginHost.exe, REAPER, or a Standalone .exe.

    Examples:
      scripts/windows/test-in-host.ps1
      scripts/windows/test-in-host.ps1 -Install -Host audiopluginhost
      scripts/windows/test-in-host.ps1 -Install -UseJunction -Host reaper
      scripts/windows/test-in-host.ps1 -Host standalone-synth
#>

[CmdletBinding()]
param(
    [string]$BuildDir = 'build\windows-clangcl-release',

    [ValidateSet('audiopluginhost', 'reaper', 'standalone-synth', 'standalone-fx', 'none')]
    [Alias('Host')]
    [string]$TargetHost = 'audiopluginhost',

    [switch]$Install,

    [switch]$SystemInstall,

    [switch]$UseJunction,

    [switch]$NoLaunch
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

$ResolvedBuildDir = Resolve-BuildDirectory -InputArg $BuildDir

$SynthVst3 = Get-ChildItem -LiteralPath $ResolvedBuildDir -Recurse -Depth 6 -Directory -Filter 'DelugeSynth.vst3' -ErrorAction SilentlyContinue | Select-Object -First 1
$FxVst3 = Get-ChildItem -LiteralPath $ResolvedBuildDir -Recurse -Depth 6 -Directory -Filter 'DelugeFX.vst3' -ErrorAction SilentlyContinue | Select-Object -First 1

$requireVst3 = $Install -or $SystemInstall -or ($TargetHost -in @('audiopluginhost', 'reaper', 'none'))
if ($requireVst3 -and ((-not $SynthVst3) -or (-not $FxVst3))) {
    throw "DelugeSynth.vst3 and/or DelugeFX.vst3 not found under '$ResolvedBuildDir'."
}

if ($SystemInstall) {
    $Install = $true
    $commonFiles = ${env:ProgramW6432}
    if (-not $commonFiles) {
        $commonFiles = $env:ProgramFiles
    }
    $TargetVst3Dir = Join-Path (Join-Path $commonFiles 'Common Files') 'VST3'
}
else {
    $localAppData = $env:LOCALAPPDATA
    if (-not $localAppData) {
        $localAppData = Join-Path $env:USERPROFILE 'AppData\Local'
    }
    $TargetVst3Dir = Join-Path (Join-Path (Join-Path $localAppData 'Programs') 'Common') 'VST3'
}

if ($Install) {
    New-Item -ItemType Directory -Force -Path $TargetVst3Dir | Out-Null

    foreach ($bundle in @($SynthVst3, $FxVst3)) {
        $dest = Join-Path $TargetVst3Dir $bundle.Name
        $existingItem = Get-Item -LiteralPath $dest -Force -ErrorAction SilentlyContinue
        if ($existingItem) {
            if ($existingItem.Attributes -band [System.IO.FileAttributes]::ReparsePoint) {
                $existingItem.Delete()
            }
            else {
                Remove-Item -LiteralPath $dest -Recurse -Force
            }
        }

        if ($UseJunction) {
            New-Item -ItemType Junction -Path $dest -Target $bundle.FullName | Out-Null
            Write-Host "[test-in-host] Junctioned $dest -> $($bundle.FullName)"
        }
        else {
            Copy-Item -LiteralPath $bundle.FullName -Destination $dest -Recurse -Force
            Write-Host "[test-in-host] Copied $($bundle.FullName) -> $dest"
        }
    }
}

$vst3Dirs = New-Object System.Collections.Generic.List[string]
if ($SynthVst3) {
    $vst3Dirs.Add((Split-Path -Parent $SynthVst3.FullName))
}
if ($FxVst3) {
    $vst3Dirs.Add((Split-Path -Parent $FxVst3.FullName))
}
if ($vst3Dirs.Count -gt 0) {
    $joinedDirs = ($vst3Dirs | Select-Object -Unique) -join ';'
    $env:VST3_PATH = if ($env:VST3_PATH) { "$joinedDirs;$($env:VST3_PATH)" } else { $joinedDirs }
}

Write-Host "[test-in-host] Build dir : $ResolvedBuildDir"
Write-Host "[test-in-host] VST3_PATH : $($env:VST3_PATH)"
Write-Host "[test-in-host] VST3 dir  : $TargetVst3Dir"

if ($NoLaunch -or $TargetHost -eq 'none') {
    exit 0
}

switch ($TargetHost) {
    'audiopluginhost' {
        $hostToolsDir = Join-Path (Join-Path $RepoRoot 'build') 'host-tools'
        $searchRoots = @($hostToolsDir, $ResolvedBuildDir) | Where-Object { Test-Path -LiteralPath $_ -PathType Container }
        $hostBin = $null
        foreach ($root in $searchRoots) {
            $hostBin = Get-ChildItem -LiteralPath $root -Recurse -File -Filter 'AudioPluginHost.exe' -ErrorAction SilentlyContinue | Select-Object -First 1
            if ($hostBin) { break }
        }
        if (-not $hostBin) {
            throw "JUCE AudioPluginHost.exe not built. Run 'pwsh scripts/windows/build-validators.ps1 -WithHost' first."
        }
        Write-Host "[test-in-host] Launching AudioPluginHost: $($hostBin.FullName)"
        Start-Process -FilePath $hostBin.FullName
    }
    'reaper' {
        $reaperCmd = Get-Command 'reaper.exe' -ErrorAction SilentlyContinue | Select-Object -First 1
        $reaperCandidates = @()
        if ($reaperCmd) {
            $reaperCandidates += $reaperCmd.Source
        }
        if (${env:ProgramFiles}) {
            $reaperCandidates += (Join-Path (Join-Path ${env:ProgramFiles} 'REAPER (x64)') 'reaper.exe')
        }
        if (${env:ProgramFiles(x86)}) {
            $reaperCandidates += (Join-Path (Join-Path ${env:ProgramFiles(x86)} 'REAPER') 'reaper.exe')
        }
        $reaperPath = $reaperCandidates | Where-Object { $_ -and (Test-Path -LiteralPath $_ -PathType Leaf) } | Select-Object -First 1
        if (-not $reaperPath) {
            throw "reaper.exe not found (checked PATH and standard Program Files locations)."
        }
        Write-Host "[test-in-host] Launching REAPER: $reaperPath"
        Start-Process -FilePath $reaperPath
    }
    'standalone-synth' {
        $synthExe = Get-ChildItem -LiteralPath $ResolvedBuildDir -Recurse -Depth 6 -File -Filter 'DelugeSynth.exe' -ErrorAction SilentlyContinue | Select-Object -First 1
        if (-not $synthExe) {
            throw "DelugeSynth.exe not found under '$ResolvedBuildDir'."
        }
        Write-Host "[test-in-host] Launching Standalone DelugeSynth: $($synthExe.FullName)"
        Start-Process -FilePath $synthExe.FullName
    }
    'standalone-fx' {
        $fxExe = Get-ChildItem -LiteralPath $ResolvedBuildDir -Recurse -Depth 6 -File -Filter 'DelugeFX.exe' -ErrorAction SilentlyContinue | Select-Object -First 1
        if (-not $fxExe) {
            throw "DelugeFX.exe not found under '$ResolvedBuildDir'."
        }
        Write-Host "[test-in-host] Launching Standalone DelugeFX: $($fxExe.FullName)"
        Start-Process -FilePath $fxExe.FullName
    }
}
