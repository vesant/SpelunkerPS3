# deploys .pkg or eboot.bin to ps3 over ftp with automatic lan ps3 ip discovery
param(
    [ValidateSet("Pkg", "Eboot", "pkg", "eboot")]
    [string]$Mode = "Pkg",
    [string]$Ps3Ip = "auto",
    [int]$FtpPort = 21
)

$ErrorActionPreference = "Stop"
$script_dir = Split-Path -Parent $MyInvocation.MyCommand.Path
$repo_root = Split-Path -Parent $script_dir
$server_dir = Join-Path $repo_root "server"
$dist_dir = Join-Path $repo_root "dist"

$env:Path = [System.Environment]::GetEnvironmentVariable("Path", "Machine") + ";" + [System.Environment]::GetEnvironmentVariable("Path", "User")

$vpy = Join-Path $server_dir ".venv\Scripts\python.exe"
$py_bin = if (Test-Path $vpy) { $vpy } else { "python" }

$target_ip = $Ps3Ip.Trim()
if ((-not $target_ip) -or ($target_ip.ToLower() -eq "auto")) {
    Write-Host "[deploy] scanning local network for active ps3 ftp server ..."
    Push-Location $server_dir
    try {
        $detected = (& $py_bin -m app.ps3_scanner --quiet-ip --require-ftp 2>$null)
    } finally {
        Pop-Location
    }
    if (-not $detected) {
        throw "no ps3 with active ftp (port 21) was found on lan. turn on ps3 with webman mod or pass -Ps3Ip <ip>"
    }
    $target_ip = "$detected".Trim()
    Write-Host "[deploy] auto-discovered ps3 at $target_ip"
}

$norm_mode = $Mode.ToLower()
if ($norm_mode -eq "pkg") {
    $local_file = Join-Path $dist_dir "spelunkr_ps3.pkg"
    $remote_dir = "/dev_hdd0/packages"
    $remote_name = "spelunkr_ps3.pkg"
} else {
    $local_file = Join-Path $dist_dir "EBOOT.BIN"
    $remote_dir = "/dev_hdd0/game/SPELK0001/USRDIR"
    $remote_name = "EBOOT.BIN"
}

if (-not (Test-Path $local_file)) {
    throw "build artifact not found: $local_file (run scripts/build_ps3.ps1 first)"
}

Write-Host "[deploy] uploading $local_file -> ftp://${target_ip}:${FtpPort}${remote_dir}/${remote_name} ..."

$py_upload = @"
import ftplib, pathlib, sys
host, port, src, rdir, rname = sys.argv[1], int(sys.argv[2]), pathlib.Path(sys.argv[3]), sys.argv[4], sys.argv[5]
ftp = ftplib.FTP()
ftp.connect(host, port, timeout=15)
ftp.login('anonymous', 'spelunkr@lan')
try:
    ftp.cwd(rdir)
except Exception:
    parts = [p for p in rdir.split('/') if p]
    cur = ''
    for p in parts:
        cur += '/' + p
        try:
            ftp.cwd(cur)
        except Exception:
            ftp.mkd(cur)
            ftp.cwd(cur)
with src.open('rb') as fh:
    ftp.storbinary('STOR ' + rname, fh, blocksize=65536)
ftp.quit()
print('[deploy] transfer complete.')
"@

& $py_bin -c $py_upload $target_ip "$FtpPort" $local_file $remote_dir $remote_name
exit $LASTEXITCODE
