param(
    [Parameter(Mandatory = $true)]
    [ValidatePattern('^v\d+\.\d+\.\d+(-[0-9A-Za-z.-]+)?$')]
    [string]$Version
)
$ErrorActionPreference = "Stop"
$root = Split-Path -Parent (Split-Path -Parent $MyInvocation.MyCommand.Path)
Set-Location $root

function Invoke-GitChecked {
    param([Parameter(Mandatory = $true)][string[]]$GitArgs)
    $out = & git @GitArgs
    if ($LASTEXITCODE -ne 0) {
        throw "Release blocked: git $($GitArgs -join ' ') failed (exit $LASTEXITCODE)"
    }
    return $out
}

# 1. branch must be main
$branch = ((Invoke-GitChecked @("rev-parse", "--abbrev-ref", "HEAD")) | Out-String).Trim()
if ($branch -ne "main") {
    throw "Release blocked: current branch is '$branch' (expected 'main')."
}

# 2. working tree must be clean (fail closed)
$status = (Invoke-GitChecked @("status", "--porcelain")) | Out-String
if ($status.Trim()) {
    throw "Release blocked: working tree is not clean.`n$status"
}

# 3. fetch and verify HEAD matches origin/main
Invoke-GitChecked @("fetch", "origin", "main", "--tags", "--quiet") | Out-Null
$headSha = ((Invoke-GitChecked @("rev-parse", "HEAD")) | Out-String).Trim()
$remoteSha = ((Invoke-GitChecked @("rev-parse", "origin/main")) | Out-String).Trim()
if ($headSha -ne $remoteSha) {
    throw "Release blocked: local HEAD ($headSha) != origin/main ($remoteSha)."
}

# 4. ensure tag does not already exist locally or on origin
$localTag = (Invoke-GitChecked @("tag", "-l", $Version)) | Out-String
if ($localTag.Trim()) {
    throw "Release blocked: tag '$Version' already exists locally."
}
$remoteTag = (Invoke-GitChecked @("ls-remote", "--tags", "origin", "refs/tags/$Version")) | Out-String
if ($remoteTag.Trim()) {
    throw "Release blocked: tag '$Version' already exists on origin."
}

# 5. require LICENSE, THIRD_PARTY_NOTICES.md, and finalized CHANGELOG entry
$lic = Join-Path $root "LICENSE"
if (-not (Test-Path $lic)) {
    throw "Release blocked: LICENSE file is required before public distribution."
}
$notices = Join-Path $root "THIRD_PARTY_NOTICES.md"
if (-not (Test-Path $notices)) {
    throw "Release blocked: THIRD_PARTY_NOTICES.md is required for statically linked MinGW runtimes."
}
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
    (Join-Path $root "CHANGELOG.md"),
    $lic,
    $notices
)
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
