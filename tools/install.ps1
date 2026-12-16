<#
.SYNOPSIS
Installs Lanner for Windows (x64) under %USERPROFILE%\.lanner, like tools/lanner-init.sh does on Linux.

.DESCRIPTION
Once the Windows package is hosted:
    irm "$env:LANNER_DIST_URL/install.ps1" | iex

It installs the compiler from the Windows package, uses a system Clang 15+ if one is found, and otherwise
downloads the pinned official LLVM/Clang 23.1.2 (about 900 MB), checked against its SHA-256. It needs the
Visual Studio C++ build tools for linking, adds the bin folder to your user PATH, and runs a hello-world check.

.PARAMETER Yes
Answer yes to the LLVM download prompt.
.PARAMETER NoModifyPath
Do not change the user PATH.
.PARAMETER NoLlvm
Never download LLVM; require a system Clang 15+.
.PARAMETER Archive
Install from a local Lanner Windows package (the matching .sha256 must sit next to it).
.PARAMETER LlvmArchive
Use a local LLVM 23.1.2 Windows tarball (checked against the pinned SHA-256).
.PARAMETER InstallRoot
Install root. Default: %USERPROFILE%\.lanner
#>
[CmdletBinding()]
param(
    [switch]$Yes,
    [switch]$NoModifyPath,
    [switch]$NoLlvm,
    [string]$Archive = '',
    [string]$LlvmArchive = '',
    [string]$InstallRoot = ''
)

$ErrorActionPreference = 'Stop'

$LannerVersion = '4.0.0'
$LlvmVersion = '23.1.2'
$LlvmDirName = "clang+llvm-$LlvmVersion-x86_64-pc-windows-msvc"
$LlvmUrl = "https://github.com/llvm/llvm-project/releases/download/llvmorg-$LlvmVersion/clang%2Bllvm-$LlvmVersion-x86_64-pc-windows-msvc.tar.xz"
$LlvmSha256 = '8fb91cdc44fcbbdcf6b3ffd0a1f9859abd14a3c3aae4423c2b6d4a4f90bf0095'
$PackageName = "lanner-$LannerVersion-windows-x86_64.zip"

if ([string]::IsNullOrEmpty($InstallRoot)) {
    # The pip bootstrapper (packaging/python/lanner_installer.py) passes the prefix
    # through the LANNER_PREFIX environment variable; keep it authoritative.
    if (-not [string]::IsNullOrEmpty($env:LANNER_PREFIX)) {
        $InstallRoot = $env:LANNER_PREFIX
    }
    else {
        $InstallRoot = Join-Path $env:USERPROFILE '.lanner'
    }
}

function Say([string]$message) { Write-Host $message }
function Fail([string]$message) { throw "lanner-install: $message" }

function Get-FileSha256([string]$path) {
    return (Get-FileHash -Algorithm SHA256 -LiteralPath $path).Hash.ToLowerInvariant()
}

function Get-ClangMajor([string]$exe) {
    $first = & $exe --version 2>$null | Select-Object -First 1
    if ($first -match 'version (\d+)') { return [int]$matches[1] }
    return 0
}

# ---- platform ---------------------------------------------------------------
if (-not [Environment]::Is64BitOperatingSystem) {
    Fail 'Lanner for Windows needs a 64-bit (x64) system.'
}
if (-not (Get-Command tar.exe -ErrorAction SilentlyContinue)) {
    Fail 'tar.exe is required (Windows 10 version 1803 or newer).'
}

$Temp = Join-Path ([System.IO.Path]::GetTempPath()) ('lanner-install-' + [guid]::NewGuid().ToString())
New-Item -ItemType Directory -Force -Path $Temp | Out-Null

try {
    # ---- the Lanner package -----------------------------------------------
    Say "Fetching Lanner $LannerVersion..."
    $PackagePath = Join-Path $Temp $PackageName
    $ShaPath = "$PackagePath.sha256"
    if (-not [string]::IsNullOrEmpty($Archive)) {
        if (-not (Test-Path -LiteralPath $Archive)) { Fail "no such file: $Archive" }
        if (-not (Test-Path -LiteralPath "$Archive.sha256")) { Fail "missing $Archive.sha256 next to the package" }
        Copy-Item -LiteralPath $Archive -Destination $PackagePath
        Copy-Item -LiteralPath "$Archive.sha256" -Destination $ShaPath
    }
    else {
        if ([string]::IsNullOrEmpty($env:LANNER_DIST_URL)) {
            Fail 'set LANNER_DIST_URL to the release location, or pass -Archive <zip>'
        }
        $base = $env:LANNER_DIST_URL.TrimEnd('/')
        Invoke-WebRequest -UseBasicParsing -Uri "$base/$PackageName" -OutFile $PackagePath
        Invoke-WebRequest -UseBasicParsing -Uri "$base/$PackageName.sha256" -OutFile $ShaPath
    }
    $expected = ((Get-Content -Raw -LiteralPath $ShaPath).Trim() -split '\s+')[0].ToLowerInvariant()
    $actual = Get-FileSha256 $PackagePath
    if ($actual -ne $expected) { Fail "checksum mismatch for $PackageName (expected $expected, got $actual)" }

    $Extract = Join-Path $Temp 'package'
    Expand-Archive -LiteralPath $PackagePath -DestinationPath $Extract -Force
    $PackageRoot = Join-Path $Extract "lanner-$LannerVersion-windows-x86_64"
    if (-not (Test-Path (Join-Path $PackageRoot 'bin\lanner.exe'))) {
        Fail 'this Lanner package has no Windows build of the compiler (bin\lanner.exe is missing).'
    }

    $CompilerDir = Join-Path $InstallRoot $LannerVersion
    if (Test-Path $CompilerDir) { Remove-Item -Recurse -Force $CompilerDir }
    New-Item -ItemType Directory -Force -Path $CompilerDir | Out-Null
    Copy-Item -Recurse -Force (Join-Path $PackageRoot 'bin') (Join-Path $CompilerDir 'bin')
    if (Test-Path (Join-Path $PackageRoot 'share')) {
        Copy-Item -Recurse -Force (Join-Path $PackageRoot 'share') (Join-Path $CompilerDir 'share')
    }
    if (Test-Path (Join-Path $PackageRoot 'examples')) {
        Copy-Item -Recurse -Force (Join-Path $PackageRoot 'examples') (Join-Path $CompilerDir 'examples')
    }
    Say "  installed compiler to $CompilerDir"

    # ---- Clang/LLVM ---------------------------------------------------------
    $clangPath = ''
    $systemClang = Get-Command clang.exe -ErrorAction SilentlyContinue
    if ($systemClang -and ((Get-ClangMajor $systemClang.Source) -ge 15)) {
        $clangPath = $systemClang.Source
        Say "  using system Clang: $clangPath"
    }
    else {
        if ($NoLlvm) { Fail 'no Clang/LLVM 15 or newer found, and -NoLlvm was given.' }
        if (-not $Yes) {
            $answer = Read-Host "No Clang/LLVM 15+ found. Download LLVM $LlvmVersion (about 900 MB) into $InstallRoot? [y/N]"
            if ($answer -notmatch '^(y|yes)$') { Fail 'LLVM download declined. Install Clang 15+ and rerun.' }
        }
        $LlvmDir = Join-Path $InstallRoot "llvm\$LlvmVersion"
        if (-not (Test-Path (Join-Path $LlvmDir 'bin\clang.exe'))) {
            $LlvmPackage = Join-Path $Temp 'llvm.tar.xz'
            if (-not [string]::IsNullOrEmpty($LlvmArchive)) {
                if (-not (Test-Path -LiteralPath $LlvmArchive)) { Fail "no such file: $LlvmArchive" }
                Copy-Item -LiteralPath $LlvmArchive -Destination $LlvmPackage
            }
            else {
                Say "Downloading LLVM $LlvmVersion..."
                Invoke-WebRequest -UseBasicParsing -Uri $LlvmUrl -OutFile $LlvmPackage
            }
            $llvmActual = Get-FileSha256 $LlvmPackage
            if ($llvmActual -ne $LlvmSha256) { Fail "LLVM checksum mismatch (expected $LlvmSha256, got $llvmActual)" }

            # The archive is large; extract it once, then keep only the compiler, the linker and the clang headers.
            $LlvmExtract = Join-Path $Temp 'llvm'
            New-Item -ItemType Directory -Force -Path $LlvmExtract | Out-Null
            tar.exe -xf $LlvmPackage -C $LlvmExtract
            $LlvmSource = Join-Path $LlvmExtract $LlvmDirName
            if (-not (Test-Path (Join-Path $LlvmSource 'bin\clang.exe'))) { Fail 'the LLVM archive has an unexpected layout.' }
            New-Item -ItemType Directory -Force -Path (Join-Path $LlvmDir 'bin') | Out-Null
            Copy-Item -LiteralPath (Join-Path $LlvmSource 'bin\clang.exe') -Destination (Join-Path $LlvmDir 'bin\clang.exe') -Force
            Copy-Item -LiteralPath (Join-Path $LlvmSource 'bin\lld-link.exe') -Destination (Join-Path $LlvmDir 'bin\lld-link.exe') -Force
            Copy-Item -Recurse -Force (Join-Path $LlvmSource 'lib\clang') (Join-Path $LlvmDir 'lib\clang')
            Say "  installed LLVM $LlvmVersion to $LlvmDir"
        }
        $clangPath = Join-Path $LlvmDir 'bin\clang.exe'
    }

    # ---- linker prerequisite ------------------------------------------------
    $vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\vswhere.exe'
    $hasMsvc = (Test-Path $vswhere) -or (Get-Command link.exe -ErrorAction SilentlyContinue)
    if (-not $hasMsvc) {
        Fail "the Visual Studio C++ build tools are required for linking. Install 'Build Tools for Visual Studio' with the 'Desktop development with C++' workload, then rerun."
    }

    # ---- the lanner command -----------------------------------------------
    $BinDir = Join-Path $InstallRoot 'bin'
    New-Item -ItemType Directory -Force -Path $BinDir | Out-Null
    $wrapper = @"
@echo off
set "LANNER_CLANG=$clangPath"
"$CompilerDir\bin\lanner.exe" %*
"@
    Set-Content -LiteralPath (Join-Path $BinDir 'lanner.cmd') -Value $wrapper -Encoding ASCII
    $scriptDir = Split-Path -Parent $MyInvocation.MyCommand.Path
    if ($scriptDir -and (Test-Path (Join-Path $scriptDir 'uninstall.ps1'))) {
        Copy-Item -LiteralPath (Join-Path $scriptDir 'uninstall.ps1') -Destination (Join-Path $BinDir 'lanner-uninstall.ps1') -Force
    }
    Say "  wrote $(Join-Path $BinDir 'lanner.cmd')"

    # ---- user PATH ------------------------------------------------------------
    if (-not $NoModifyPath) {
        $userPath = [Environment]::GetEnvironmentVariable('Path', 'User')
        $entries = @()
        if ($userPath) { $entries = @($userPath -split ';' | Where-Object { $_ -ne '' }) }
        if ($entries -notcontains $BinDir) {
            $newPath = (@($BinDir) + $entries) -join ';'
            [Environment]::SetEnvironmentVariable('Path', $newPath, 'User')
            Say "  added $BinDir to your user PATH"
        }
    }
    else {
        Say "  PATH not changed (-NoModifyPath). Add $BinDir to your PATH."
    }

    # ---- smoke test -----------------------------------------------------------
    $hello = Join-Path $CompilerDir 'examples\hello.lan'
    if (Test-Path $hello) {
        Say 'Checking the install...'
        $out = (& (Join-Path $BinDir 'lanner.cmd') $hello --run 2>&1 | Out-String)
        if ($out -notmatch 'Hello, LANNER!') { Fail "smoke test failed: $out" }
    }

    Say ''
    Say "Lanner $LannerVersion is installed."
    Say 'Open a new terminal, then run:  lanner hello.lan --run'
    Say 'To remove Lanner later, run:    lanner-uninstall.ps1'
}
finally {
    Remove-Item -Recurse -Force $Temp -ErrorAction SilentlyContinue
}
