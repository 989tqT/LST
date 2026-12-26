param(
    [switch]$Tests,
    [switch]$Clean
)
$ErrorActionPreference = "Stop"
$root = Split-Path -Parent $MyInvocation.MyCommand.Path
$bin = Join-Path $root "bin"
if ($Clean -and (Test-Path $bin)) { Remove-Item -Recurse -Force $bin }
New-Item -ItemType Directory -Force -Path $bin | Out-Null

$gpp = "C:\mingw64\bin\g++.exe"
if (-not (Test-Path $gpp)) { throw "mingw g++ not found at $gpp" }

$sources = @(
    "src\settings.cpp",
    "src\translator.cpp",
    "src\ocr_engine.cpp",
    "src\capture.cpp",
    "src\renderer.cpp",
    "src\app.cpp",
    "src\main.cpp"
) | ForEach-Object { Join-Path $root $_ }

$libs = @(
    "-ld3d11", "-ldxgi", "-ldcomp", "-ld3dcompiler",
    "-ld2d1", "-ldwrite", "-ldwmapi",
    "-lwinhttp", "-lcrypt32", "-lshell32", "-lole32", "-lcomctl32",
    "-lpsapi", "-lgdi32", "-luser32", "-ladvapi32"
)

$exe = Join-Path $bin "LST.exe"
Write-Host "Building LST.exe..."
$args = @("-O2", "-std=c++17", "-DUNICODE", "-D_UNICODE", "-Wall", "-Wextra", "-Wno-unused-parameter", "-mwindows", "-I$root\src") + $sources + @("-o", $exe) + $libs
& $gpp @args
if ($LASTEXITCODE -ne 0) { throw "LST build failed: $LASTEXITCODE" }

# copy ocr worker alongside executable
Copy-Item -Force (Join-Path $root "src\ocr_worker.ps1") (Join-Path $bin "ocr_worker.ps1")
Write-Host "Built: $exe ($('{0:N1}' -f ((Get-Item $exe).Length / 1KB)) KB)"

if ($Tests) {
    $tExe = Join-Path $bin "clickthrough_target.exe"
    Write-Host "Building clickthrough_target.exe..."
    & $gpp -O2 -std=c++17 (Join-Path $root "tests\clickthrough_target.cpp") -o $tExe -luser32 -lgdi32
    if ($LASTEXITCODE -ne 0) { throw "test target build failed: $LASTEXITCODE" }
    Write-Host "Built: $tExe"
}
