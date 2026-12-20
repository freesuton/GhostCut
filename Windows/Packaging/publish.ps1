# Explicit publisher for GhostCut Windows releases (counterpart to Mac scripts/publish.sh).
# Publishes a signed GhostCut-Dev-<version>-x64-Setup.exe + .sha256 to GitHub Releases and updates windows-appcast.xml.
# Requires `gh` signed in with write access to freesuton/GhostCut.
param(
    [Parameter(Mandatory)][string]$Installer,
    [string]$Version = "",
    [string]$NotesFile = "",
    [string]$Repo = "freesuton/GhostCut",
    [switch]$Prerelease,
    [switch]$DryRun
)

$ErrorActionPreference = 'Stop'
$root = (Resolve-Path "$PSScriptRoot/../..").Path
$Installer = (Resolve-Path $Installer).Path
$leaf = Split-Path $Installer -Leaf

if ([string]::IsNullOrWhiteSpace($Version)) {
    $Version = (Get-Item $Installer).VersionInfo.ProductVersion
}
if ($Version -notmatch '^\d+\.\d+\.\d+(?:-[0-9A-Za-z.]+)?$') {
    throw "Invalid release version: $Version"
}

$sig = Get-AuthenticodeSignature -LiteralPath $Installer
if ($sig.Status -ne 'Valid' -and !$DryRun) {
    Write-Warning "Installer Authenticode signature status is '$($sig.Status)'. Sign before public release."
}

$shaFile = "$Installer.sha256"
$sha = (Get-FileHash -LiteralPath $Installer -Algorithm SHA256).Hash.ToLower()
Set-Content -LiteralPath $shaFile -Value "$sha  $leaf" -Encoding Ascii

$tag = "win-v$Version"
$releaseUrl = "https://github.com/$Repo/releases/tag/$tag"
$downloadUrl = "https://github.com/$Repo/releases/download/$tag/$leaf"
$appcast = Join-Path $root "windows-appcast.xml"

$pyArgs = @(
    (Join-Path $PSScriptRoot "update_appcast.py"),
    "--version", $Version,
    "--installer", $Installer,
    "--url", $downloadUrl,
    "--link", $releaseUrl,
    "--output", $appcast
)
if ($NotesFile) { $pyArgs += @("--notes-file", (Resolve-Path $NotesFile).Path) }

if ($DryRun) {
    $preview = Join-Path $env:TEMP "windows-appcast-preview-$Version.xml"
    $pyArgs[-1] = $preview
    python @pyArgs
    if ($LASTEXITCODE -ne 0) { throw "update_appcast.py failed" }
    Write-Host "Dry run complete. Preview appcast written to $preview"
    return
}

$gh = Get-Command gh -ErrorAction Stop
& $gh.Source release view $tag --repo $Repo *> $null
if ($LASTEXITCODE -eq 0) { throw "Release $tag already exists on $Repo." }

$ghArgs = @('release', 'create', $tag, $Installer, $shaFile, '--repo', $Repo, '--title', "GhostCut Windows $Version")
if ($Prerelease) { $ghArgs += '--prerelease' }
if ($NotesFile) { $ghArgs += @('--notes-file', (Resolve-Path $NotesFile).Path) }
else { $ghArgs += @('--notes', "GhostCut Windows $Version`n`nSHA-256: ``$sha``") }

& $gh.Source @ghArgs
if ($LASTEXITCODE -ne 0) { throw "gh release create failed" }

python @pyArgs
if ($LASTEXITCODE -ne 0) { throw "update_appcast.py failed" }

Write-Host "Published $releaseUrl and updated $appcast."
Write-Host "Review git diff windows-appcast.xml, then commit and push to activate auto-update."
