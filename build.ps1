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

$staticFlags = @("-static", "-static-libgcc", "-static-libstdc++")
$exe = Join-Path $bin "LST.exe"
Write-Host "Building LST.exe..."
$args = @("-O2", "-std=c++17", "-DUNICODE", "-D_UNICODE", "-Wall", "-Wextra", "-Wno-unused-parameter", "-mwindows", "-I$root\src") + $sources + @("-o", $exe) + $libs + $staticFlags
& $gpp @args
if ($LASTEXITCODE -ne 0) { throw "LST build failed: $LASTEXITCODE" }

# verify only allowlisted windows system dlls are imported (fail closed)
$objdump = Join-Path (Split-Path $gpp -Parent) "objdump.exe"
if (-not (Test-Path $objdump)) {
    throw "Release/build blocked: objdump.exe is required at $objdump"
}
$imports = & $objdump -p $exe
if ($LASTEXITCODE -ne 0) {
    throw "PE import inspection failed (objdump exit $LASTEXITCODE)"
}
$allowedExact = @(
    "COMCTL32.dll", "CRYPT32.dll", "d2d1.dll", "d3d11.dll", "D3DCOMPILER_47.dll",
    "dcomp.dll", "DWrite.dll", "GDI32.dll", "KERNEL32.dll", "SHELL32.dll",
    "USER32.dll", "WINHTTP.dll", "ADVAPI32.dll", "OLE32.dll", "dwmapi.dll",
    "dxgi.dll", "PSAPI.DLL", "msvcrt.dll"
)
$dllNames = $imports | ForEach-Object {
    if ($_ -match "DLL Name:\s*(.+)$") { $Matches[1].Trim() }
} | Sort-Object -Unique
if (-not $dllNames -or $dllNames.Count -eq 0) {
    throw "PE import inspection returned zero DLL entries."
}
$unexpected = $dllNames | Where-Object {
    $d = $_
    ($allowedExact -notcontains $d) -and ($d -notmatch '^api-ms-win-crt-[a-z0-9-]+-l1-1-0\.dll$')
}
if ($unexpected) {
    throw "Standalone allowlist check failed — unexpected DLL import(s): $($unexpected -join ', ')"
}

# copy ocr worker alongside executable
Copy-Item -Force (Join-Path $root "src\ocr_worker.ps1") (Join-Path $bin "ocr_worker.ps1")
Write-Host "Built: $exe ($('{0:N1}' -f ((Get-Item $exe).Length / 1KB)) KB)"

if ($Tests) {
    $tExe = Join-Path $bin "clickthrough_target.exe"
    Write-Host "Building clickthrough_target.exe..."
    & $gpp -O2 -std=c++17 (Join-Path $root "tests\clickthrough_target.cpp") -o $tExe -luser32 -lgdi32
    if ($LASTEXITCODE -ne 0) { throw "test target build failed: $LASTEXITCODE" }
    Write-Host "Built: $tExe"

    $uExe = Join-Path $bin "unit_tests.exe"
    Write-Host "Building unit_tests.exe..."
    & $gpp -O2 -std=c++17 -DUNICODE -D_UNICODE -Wall -Wextra -Wno-unused-parameter -I"$root\src" `
        (Join-Path $root "tests\unit_tests.cpp") `
        (Join-Path $root "src\settings.cpp") `
        (Join-Path $root "src\translator.cpp") `
        (Join-Path $root "src\ocr_engine.cpp") `
        -o $uExe -lcrypt32 -lwinhttp -lshell32 -lole32 -ladvapi32 @staticFlags
    if ($LASTEXITCODE -ne 0) { throw "unit tests build failed: $LASTEXITCODE" }
    Write-Host "Built: $uExe"
}
