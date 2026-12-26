# starts spelunkr ps3 local server on 0.0.0.0:8787 with auto-bootstrap and udp discovery
param(
    [string]$HostAddress = "0.0.0.0",
    [int]$Port = 8787,
    [switch]$NoElevate
)

$ErrorActionPreference = "Stop"
$script_dir = Split-Path -Parent $MyInvocation.MyCommand.Path
$repo_root = Split-Path -Parent $script_dir

$env:Path = [System.Environment]::GetEnvironmentVariable("Path", "Machine") + ";" + [System.Environment]::GetEnvironmentVariable("Path", "User")

$vpy = Join-Path $repo_root "server\.venv\Scripts\python.exe"
$py_bin = if (Test-Path $vpy) { $vpy } else { "python" }

$extra_args = @("--host", $HostAddress, "--port", "$Port")
if ($NoElevate) {
    $extra_args += "--no-elevate"
}

& $py_bin (Join-Path $repo_root "run_spelunkr.py") @extra_args
exit $LASTEXITCODE
