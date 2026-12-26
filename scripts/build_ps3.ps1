# builds ps3 eboot.bin and installable .pkg inside existing ps3dev docker image
param(
    [switch]$Clean
)

$ErrorActionPreference = "Stop"
$script_dir = Split-Path -Parent $MyInvocation.MyCommand.Path
$repo_root = Split-Path -Parent $script_dir
$ps3_dir = Join-Path $repo_root "ps3"
$dist_dir = Join-Path $repo_root "dist"

$env:Path = [System.Environment]::GetEnvironmentVariable("Path", "Machine") + ";" + [System.Environment]::GetEnvironmentVariable("Path", "User")

$vpy = Join-Path $repo_root "server\.venv\Scripts\python.exe"
$py_bin = if (Test-Path $vpy) { $vpy } else { "python" }
if ((-not (Test-Path (Join-Path $ps3_dir "ICON0.PNG"))) -or (-not (Test-Path (Join-Path $ps3_dir "PIC1.PNG")))) {
    & $py_bin (Join-Path $script_dir "generate_assets.py")
}

$images_out = & docker images --format "{{.Repository}}:{{.Tag}}"
if ($LASTEXITCODE -ne 0) {
    throw "docker engine is not running. start docker desktop and retry."
}

$chosen_image = ""
foreach ($candidate in @("ps3dev-docker:latest", "hldtux/ps3dev:latest")) {
    if ($images_out -contains $candidate) {
        $chosen_image = $candidate
        break
    }
}
if (-not $chosen_image) {
    $chosen_image = "hldtux/ps3dev:latest"
    Write-Host "[build] pulling $chosen_image ..."
    & docker pull $chosen_image
    if ($LASTEXITCODE -ne 0) { throw "failed to pull $chosen_image" }
}

Write-Host "[build] using ps3dev image: $chosen_image"
$make_cmd = if ($Clean) { "make clean && make pkg" } else { "make pkg" }

& docker run --rm -v "${ps3_dir}:/build" -w /build $chosen_image sh -c $make_cmd
if ($LASTEXITCODE -ne 0) {
    throw "ps3 build failed inside container"
}

$pkg_src = Join-Path $ps3_dir "spelunkr_ps3.pkg"
$eboot_src = Join-Path $ps3_dir "build\EBOOT.BIN"
$elf_src = Join-Path $ps3_dir "spelunkr_ps3.elf"

if ((-not (Test-Path $pkg_src)) -or (-not (Test-Path $eboot_src))) {
    throw "expected build outputs spelunkr_ps3.pkg or build/EBOOT.BIN were not produced"
}

New-Item -ItemType Directory -Force -Path $dist_dir | Out-Null
Copy-Item -Force $pkg_src (Join-Path $dist_dir "spelunkr_ps3.pkg")
Copy-Item -Force $eboot_src (Join-Path $dist_dir "EBOOT.BIN")
if (Test-Path $elf_src) {
    Copy-Item -Force $elf_src (Join-Path $dist_dir "spelunkr_ps3.elf")
}
Copy-Item -Force (Join-Path $ps3_dir "config.ini.example") (Join-Path $dist_dir "config.ini.example")

$pkg_len = (Get-Item (Join-Path $dist_dir "spelunkr_ps3.pkg")).Length
$eb_len = (Get-Item (Join-Path $dist_dir "EBOOT.BIN")).Length
Write-Host "[build] success -> dist/spelunkr_ps3.pkg ($pkg_len bytes), dist/EBOOT.BIN ($eb_len bytes)"
