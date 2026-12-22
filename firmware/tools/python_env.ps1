# Returns the Python in firmware/.venv, creating it with the packages in requirements.txt the first time.
$ErrorActionPreference = 'Stop'
$venv = Join-Path (Split-Path -Parent $PSScriptRoot) '.venv'
$python = Join-Path $venv 'Scripts/python.exe'
$ready = Join-Path $venv 'ready'
if (-not (Test-Path -LiteralPath $ready)) {
    if (-not (Get-Command python -ErrorAction SilentlyContinue)) { throw 'Python was not found on PATH.' }
    Write-Host 'Setting up firmware/.venv'
    & python -m venv $venv | Out-Host
    if ($LASTEXITCODE -eq 0) {
        & $python -m pip install --quiet --disable-pip-version-check -r (Join-Path $PSScriptRoot 'requirements.txt') | Out-Host
    }
    if ($LASTEXITCODE -ne 0) { throw 'Could not set up the Python environment.' }
    New-Item -ItemType File -Path $ready | Out-Null
}
$python
