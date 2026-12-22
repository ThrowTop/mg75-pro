<#
.SYNOPSIS
mg75-pro: configure, build, run and probe with minimal output.

.DESCRIPTION
Successful steps print one line; tool output goes to build/logs and is kept only on failure (or with
-KeepLog). Failures print the first error lines and the log's path (-Task last-failure prints the whole
log).

build, rebuild and launch first stop mg75-pro.exe and mg75-probe.exe started from this repository,
because a running program locks its executable.

.EXAMPLE
./dev.ps1                                        # build the app and the probe (release)
./dev.ps1 -Task launch                           # build, then start the app detached
./dev.ps1 -Task probe                            # read version, global config, calibration & A/D status
./dev.ps1 -Task probe -ProbeArgs --all           # include every calibrated key status
./dev.ps1 -Task icon                             # render assets/mg75-pro.ico with AppleUIKit
./dev.ps1 -Task firmware                         # build the custom firmware and check it (never flashes)
#>
[CmdletBinding()]
param(
    [ValidateSet('configure', 'build', 'rebuild', 'launch', 'stop', 'probe', 'icon', 'firmware', 'last-failure', 'doctor')]
    [string]$Task = 'build',
    [ValidateSet('release')]
    [string]$Preset = 'release',
    [string[]]$ProbeArgs = @(),
    [string[]]$CMakeArgument = @(),
    [switch]$KeepLog
)

$ErrorActionPreference = 'Stop'
$workspace = $PSScriptRoot
$logDirectory = Join-Path $workspace 'build/logs'
$buildDirectory = Join-Path $workspace "build/$Preset"
$cmakeDirectory = Join-Path $buildDirectory '.work'
$appExecutable = Join-Path $buildDirectory 'mg75-pro.exe'
$probeExecutable = Join-Path $buildDirectory 'mg75-probe.exe'
$errorPattern = 'error:|error X\d+|FAILED:|fatal error|undefined symbol|CMake Error'

function New-LogPath([string]$Name) {
    New-Item -ItemType Directory -Force -Path $logDirectory | Out-Null
    Get-ChildItem -LiteralPath $logDirectory -Filter 'dev-*.log' -ErrorAction SilentlyContinue |
        Sort-Object LastWriteTime -Descending | Select-Object -Skip 32 | Remove-Item -Force -ErrorAction SilentlyContinue
    return Join-Path $logDirectory ("dev-{0:yyyyMMdd-HHmmssfff}-{1}.log" -f (Get-Date), $Name)
}

function Invoke-Native([string]$Executable, [string[]]$Arguments, [string]$Label) {
    $command = Get-Command $Executable -ErrorAction SilentlyContinue
    if (-not $command) { throw "$Executable was not found on PATH." }
    $watch = [Diagnostics.Stopwatch]::StartNew()
    $log = New-LogPath (($Label -replace '[^A-Za-z0-9]+', '-').Trim('-').ToLowerInvariant())
    Push-Location $workspace
    try { & $command.Source @Arguments *> $log; $code = $LASTEXITCODE }
    finally { Pop-Location }
    $elapsed = $watch.Elapsed.ToString('m\:ss')
    if ($code -ne 0) {
        Write-Host "$Label failed in $elapsed (exit $code)." -ForegroundColor Red
        Select-String -LiteralPath $log -Pattern $errorPattern | Select-Object -First 15 |
            ForEach-Object { Write-Host "  $($_.Line.Trim())" }
        Write-Host "Failure log: $log" -ForegroundColor Yellow
        exit $code
    }
    $warnings = @(Select-String -LiteralPath $log -Pattern 'warning:').Count
    if ($warnings) {
        Write-Host "$Label succeeded in $elapsed with $warnings warnings. Log: $log" -ForegroundColor Yellow
    } else {
        Write-Host "$Label succeeded in $elapsed."
        if (-not $KeepLog) { Remove-Item -LiteralPath $log -Force }
    }
}

function Stop-App([switch]$Quiet) {
    $root = [IO.Path]::GetFullPath($workspace) + [IO.Path]::DirectorySeparatorChar
    $stopped = 0
    foreach ($process in @(Get-Process -Name 'mg75-pro', 'mg75-probe' -ErrorAction SilentlyContinue)) {
        $path = $null
        try { $path = $process.Path } catch { }
        if (-not $path -or -not $path.StartsWith($root, [StringComparison]::OrdinalIgnoreCase)) { continue }
        Stop-Process -Id $process.Id -Force -ErrorAction SilentlyContinue
        $process.WaitForExit(5000) | Out-Null
        ++$stopped
    }
    if ($stopped -and -not $Quiet) { Write-Host "Stopped $stopped running mg75-pro/probe process(es)." }
}

function Invoke-Configure {
    Invoke-Native 'cmake' (@('--preset', $Preset) + $CMakeArgument) "Configure ($Preset)"
}

function Invoke-Build([string[]]$Targets = @('mg75-pro', 'mg75-probe')) {
    Stop-App
    if (-not (Test-Path -LiteralPath (Join-Path $cmakeDirectory 'CMakeCache.txt'))) { Invoke-Configure }
    Invoke-Native 'cmake' (@('--build', '--preset', $Preset, '--target') + $Targets) "Build $($Targets -join ', ') ($Preset)"
}

function Invoke-Probe {
    Invoke-Build @('mg75-probe')
    $output = & $probeExecutable @ProbeArgs 2>&1
    $code = $LASTEXITCODE
    foreach ($line in $output) { Write-Host "$line" }
    if ($code -ne 0) { Write-Host "Probe exited with code $code." -ForegroundColor Red; exit $code }
}

# Renders the icon passes with tools/icon_composer.cpp (it captures its own
# window and exits) and packages them as assets/mg75-pro.ico and assets/icon.png.
function Invoke-Icon {
    Invoke-Build @('mg75-icon-composer')
    $capture = Join-Path $buildDirectory 'mg75-pro-icon-capture.png'
    Remove-Item -LiteralPath $capture -ErrorAction SilentlyContinue
    Start-Process -FilePath (Join-Path $buildDirectory 'mg75-icon-composer.exe') -WorkingDirectory $buildDirectory -Wait
    if (-not (Test-Path -LiteralPath $capture)) { Write-Host 'The icon composer wrote no capture.' -ForegroundColor Red; exit 1 }
    & (Join-Path $workspace 'tools/export_icon.ps1') -Capture $capture -Output (Join-Path $workspace 'assets/mg75-pro.ico') -Png (Join-Path $workspace 'assets/icon.png')
    Write-Host 'Wrote assets/mg75-pro.ico; rebuild to embed it.'
}

# Builds firmware/build/MG75_PRO_custom.bin and runs the offline check on it.
function Invoke-Firmware {
    $tools = Join-Path $workspace 'firmware/tools'
    $python = & (Join-Path $tools 'python_env.ps1')
    Invoke-Native $python @((Join-Path $tools 'build_patch.py')) 'Build firmware'
    & $python (Join-Path $tools 'verify_fw.py')
    if ($LASTEXITCODE -ne 0) { Write-Host 'The firmware check failed.' -ForegroundColor Red; exit 1 }
}

switch ($Task) {
    'doctor' {
        Write-Host "AppleUIKit: $(if (Test-Path 'C:\custom\code\AppleUIKit') { 'C:\custom\code\AppleUIKit' } else { '<missing: only the probe and firmware can be built>' })"
        foreach ($tool in @('cmake', 'ninja', 'clang', 'clang++', 'python')) {
            $command = Get-Command $tool -ErrorAction SilentlyContinue
            Write-Host "${tool}: $(if ($command) { $command.Source } else { '<not found>' })"
        }
    }
    'configure' { Invoke-Configure }
    'build' { Invoke-Build }
    'rebuild' {
        Stop-App
        if (Test-Path -LiteralPath $cmakeDirectory) { Remove-Item -LiteralPath $cmakeDirectory -Recurse -Force }
        Invoke-Build
    }
    'launch' {
        Invoke-Build @('mg75-pro')
        $process = Start-Process -FilePath $appExecutable -WorkingDirectory $buildDirectory -PassThru
        Write-Host "Launched mg75-pro (PID $($process.Id))."
    }
    'stop' { Stop-App }
    'probe' { Invoke-Probe }
    'icon' { Invoke-Icon }
    'firmware' { Invoke-Firmware }
    'last-failure' {
        $last = Get-ChildItem -LiteralPath $logDirectory -Filter 'dev-*.log' -ErrorAction SilentlyContinue |
            Sort-Object LastWriteTime -Descending | Select-Object -First 1
        if ($last) { Get-Content -LiteralPath $last.FullName } else { Write-Host 'No failure log.' }
    }
}
