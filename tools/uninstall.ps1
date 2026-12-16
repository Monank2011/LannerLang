<#
.SYNOPSIS
Removes a Lanner install made by tools/install.ps1: the install root and its user PATH entry.
#>
[CmdletBinding()]
param(
    [switch]$Yes,
    [string]$InstallRoot = ''
)

$ErrorActionPreference = 'Stop'
if ([string]::IsNullOrEmpty($InstallRoot)) {
    $InstallRoot = Join-Path $env:USERPROFILE '.lanner'
}
$BinDir = Join-Path $InstallRoot 'bin'

if (-not $Yes) {
    $answer = Read-Host "Remove Lanner from $InstallRoot and your user PATH? [y/N]"
    if ($answer -notmatch '^(y|yes)$') { Write-Host 'cancelled'; exit 0 }
}

$userPath = [Environment]::GetEnvironmentVariable('Path', 'User')
if ($userPath) {
    $kept = @($userPath -split ';' | Where-Object { $_ -ne '' -and $_ -ne $BinDir })
    [Environment]::SetEnvironmentVariable('Path', ($kept -join ';'), 'User')
}
if (Test-Path $InstallRoot) {
    Remove-Item -Recurse -Force $InstallRoot
    Write-Host "removed $InstallRoot"
}
Write-Host 'Lanner has been uninstalled. Open a new terminal to refresh PATH.'
