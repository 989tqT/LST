param(
    [Parameter(Mandatory = $true)]
    [ValidatePattern('^v\d+\.\d+\.\d+(-[0-9A-Za-z.-]+)?$')]
    [string]$Version
)
$ErrorActionPreference = "Stop"
$root = Split-Path -Parent (Split-Path -Parent $MyInvocation.MyCommand.Path)
Set-Location $root

# 1. branch must be main
$branch = (git rev-parse --abbrev-ref HEAD).Trim()
if ($branch -ne "main") {
    throw "Release blocked: current branch is '$branch' (expected 'main')."
}

# 2. working tree must be clean (fail closed)
$status = git status --porcelain
if ($status) {
    throw "Release blocked: working tree is not clean.`n$status"
}

# 3. fetch and verify HEAD matches origin/main
git fetch origin main --tags --quiet
$headSha = (git rev-parse HEAD).Trim()
$remoteSha = (git rev-parse origin/main).Trim()
if ($headSha -ne $remoteSha) {
    throw "Release blocked: local HEAD ($headSha) != origin/main ($remoteSha)."
}

# 4. ensure tag does not already exist locally or on origin
if (git tag -l $Version) {
    throw "Release blocked: tag '$Version' already exists locally."
}
if (git ls-remote --tags origin "refs/tags/$Version") {
    throw "Release blocked: tag '$Version' already exists on origin."
}

# 5. require finalized CHANGELOG entry (reject Unreleased)
$verBare = $Version.TrimStart('v')
$changelog = Get-Content (Join-Path $root "CHANGELOG.md") -Raw -Encoding UTF8
$escaped = [Regex]::Escape($verBare)
if ($changelog -notmatch "(?m)^##\s+v?$escaped\b(?!.*Unreleased)") {
    throw "Release blocked: CHANGELOG.md lacks a finalized heading for $Version (remove 'Unreleased')."
}

# 6. clean rebuild + standalone PE import check + unit tests
& (Join-Path $root "build.ps1") -Tests -Clean
& (Join-Path $root "bin\unit_tests.exe")
if ($LASTEXITCODE -ne 0) { throw "Release blocked: unit_tests.exe failed." }

# 7. package release zip + sha256
$dist = Join-Path $root "dist"
New-Item -ItemType Directory -Force -Path $dist | Out-Null
$zip = Join-Path $dist "LST-$Version-win64.zip"
if (Test-Path $zip) { Remove-Item $zip -Force }
$items = @(
    (Join-Path $root "bin\LST.exe"),
    (Join-Path $root "bin\ocr_worker.ps1"),
    (Join-Path $root "README.md"),
    (Join-Path $root "CHANGELOG.md")
)
$lic = Join-Path $root "LICENSE"
if (Test-Path $lic) { $items += $lic }
Compress-Archive -Path $items -DestinationPath $zip
$sha = (Get-FileHash -Algorithm SHA256 -LiteralPath $zip).Hash.ToLower()

Write-Host ""
Write-Host "Release artifact ready: $zip"
Write-Host "Commit: $headSha"
Write-Host "SHA256: $sha"
Write-Host ""
Write-Host "Manual commands to publish (review and execute yourself):"
Write-Host "  git tag -a $Version -m `"LST $Version`""
Write-Host "  git push origin $Version"
Write-Host "  gh release create $Version `"$zip`" --title `"LST $Version`" --notes-file CHANGELOG.md"
