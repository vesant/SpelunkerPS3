# idempotent windows setup wrapper for spelunkr ps3 local environment
$ErrorActionPreference = "Stop"

$script_dir = Split-Path -Parent $MyInvocation.MyCommand.Path
$repo_root = Split-Path -Parent $script_dir

$env:Path = [System.Environment]::GetEnvironmentVariable("Path", "Machine") + ";" + [System.Environment]::GetEnvironmentVariable("Path", "User")

if (-not (Get-Command python -ErrorAction SilentlyContinue)) {
    throw "python 3.11+ was not found in path. install python via winget install Python.Python.3.12"
}

if (Get-Command docker -ErrorAction SilentlyContinue) {
    Write-Host "[setup] docker cli detected."
} else {
    Write-Host "[setup] note: docker cli not found (only required when compiling ps3 .pkg locally)."
}

& python (Join-Path $repo_root "run_spelunkr.py") --setup-only
exit $LASTEXITCODE
