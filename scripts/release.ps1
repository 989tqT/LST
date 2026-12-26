param(
    [Parameter(Mandatory = $true)]
    [ValidatePattern('^v\d+\.\d+\.\d+(-[0-9A-Za-z.-]+)?$')]
    [string]$Version
)
$ErrorActionPreference = "Stop"
$root = Split-Path -Parent (Split-Path -Parent $MyInvocation.MyCommand.Path)
Set-Location $root

# 1. check clean working tree before printing release commands
$status = git status --porcelain
if ($status) {
    Write-Warning "Working tree has uncommitted changes. Commit or stash before tagging $Version."
}

# 2. rebuild cleanly and produce release zip under dist/ (gitignored if desired)
& (Join-Path $root "build.ps1") -Tests -Clean
$dist = Join-Path $root "dist"
New-Item -ItemType Directory -Force -Path $dist | Out-Null
$zip = Join-Path $dist "LST-$Version-win64.zip"
if (Test-Path $zip) { Remove-Item $zip -Force }
Compress-Archive -Path (Join-Path $root "bin\LST.exe"), (Join-Path $root "bin\ocr_worker.ps1"), (Join-Path $root "README.md") -DestinationPath $zip
$sha = (Get-FileHash -Algorithm SHA256 -LiteralPath $zip).Hash.ToLower()

Write-Host ""
Write-Host "Artifact ready: $zip"
Write-Host "SHA256: $sha"
Write-Host ""
Write-Host "Manual git/release commands (review and run yourself):"
Write-Host "  git tag -a $Version -m `"LST $Version`""
Write-Host "  git push origin main"
Write-Host "  git push origin $Version"
Write-Host "  gh release create $Version `"$zip`" --title `"LST $Version`" --notes-file CHANGELOG.md"
