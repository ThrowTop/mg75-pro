<#
.SYNOPSIS
Checks a firmware image, then flashes it to an IROK MG75 PRO with IROK's official updater.

.DESCRIPTION
Runs verify_fw.py on the image and stops if any check fails. Then it closes mg75-pro, asks for
confirmation, runs the updater and reads the version back from the keyboard.

Needs Python 3.10+. The first run makes a virtual environment in firmware/.venv.
Flashing needs an administrator PowerShell and IROK's updater in firmware/updater:
https://s.joyway.net/packages/irok/firmware/fw_upgrade_mg75_pro_v1.1.0.exe

.EXAMPLE
./firmware/tools/flash_fw.ps1 -CheckOnly                       # check the released image, do not flash
./firmware/tools/flash_fw.ps1                                  # check and flash the released image
./firmware/tools/flash_fw.ps1 -Firmware firmware/build/MG75_PRO_custom.bin   # your own build
./firmware/tools/flash_fw.ps1 -Stock                           # go back to stock
#>
[CmdletBinding()]
param(
    [string]$Firmware = '',
    [string]$Updater = '',
    [switch]$Stock,
    [switch]$CheckOnly,
    [switch]$SkipSuite,
    [switch]$Yes
)
$ErrorActionPreference = 'Stop'

$root = Split-Path -Parent $PSScriptRoot
$python = & (Join-Path $PSScriptRoot 'python_env.ps1')
if (-not $Updater) { $Updater = Join-Path $root 'updater/fw_upgrade_mg75_pro_v1.1.0.exe' }
$updaterHash = '13a734cc3dcc6a525d7257afbde9f2bb3a5b452c0fc6f5f7ee44528ff7950afb'

$arguments = @((Join-Path $PSScriptRoot 'verify_fw.py'))
if ($Stock) {
    $arguments += '--stock'
} else {
    if (-not $Firmware) {
        $Firmware = Get-ChildItem -LiteralPath $root -Filter 'MG75_PRO_custom_v*.bin' | Select-Object -First 1 -ExpandProperty FullName
    }
    $Firmware = (Resolve-Path -LiteralPath $Firmware).Path
    $arguments += $Firmware
}
if ($SkipSuite) { $arguments += '--skip-suite' }

Write-Host "`n[1/3] Checking the image" -ForegroundColor Cyan
& $python @arguments
if ($LASTEXITCODE -ne 0) { Write-Host "`nThe check failed. Nothing was flashed." -ForegroundColor Red; exit 1 }
if ($CheckOnly) { exit 0 }

$principal = [Security.Principal.WindowsPrincipal][Security.Principal.WindowsIdentity]::GetCurrent()
if (-not $principal.IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)) {
    Write-Host "`nFlashing needs an administrator PowerShell. Nothing was flashed." -ForegroundColor Red; exit 1
}
if (-not (Test-Path -LiteralPath $Updater)) {
    Write-Host "`nUpdater not found: $Updater`nDownload it from https://s.joyway.net/packages/irok/firmware/fw_upgrade_mg75_pro_v1.1.0.exe" -ForegroundColor Red; exit 1
}
if ((Get-FileHash -LiteralPath $Updater -Algorithm SHA256).Hash -ne $updaterHash) {
    Write-Host "`nThis is not the updater these tools were tested with. Nothing was flashed." -ForegroundColor Red; exit 1
}

Write-Host "`n[2/3] $(if ($Stock) { 'Going back to stock App V1.1.0' } else { "Flashing $Firmware" })" -ForegroundColor Cyan
Write-Host 'MG75 PRO only, at your own risk. Close any hid.irok.cc tab, and do not unplug the keyboard until it finishes.' -ForegroundColor Yellow
if (-not $Yes -and (Read-Host 'Flash now? (y/N)') -notin 'y', 'yes') { Write-Host 'Cancelled.'; exit 0 }
Get-Process -Name 'mg75-pro' -ErrorAction SilentlyContinue | Stop-Process -Force
Start-Sleep -Milliseconds 400

if ($Stock) { & $Updater } else { & $Updater $Firmware }
if ($LASTEXITCODE -ne 0) { Write-Host "`nThe updater failed (exit $LASTEXITCODE). See 'If a flash goes wrong' in the README." -ForegroundColor Red; exit 1 }

Write-Host "`n[3/3] Reading the version back" -ForegroundColor Cyan
Start-Sleep -Seconds 3
& $python (Join-Path $PSScriptRoot 'get_version.py')
