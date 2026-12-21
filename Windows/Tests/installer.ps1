# Exercise HKCU registration only on a clean, disposable Windows runner.
param(
    [Parameter(Mandatory)][string]$Installer,
    [string]$ExpectedVersion
)
$ErrorActionPreference = 'Stop'
$Installer = (Resolve-Path -LiteralPath $Installer).Path
$productVersion = (Get-Item -LiteralPath $Installer).VersionInfo.ProductVersion
if ($ExpectedVersion -and $productVersion -ne $ExpectedVersion) {
    throw "Release version $ExpectedVersion differs from setup version $productVersion"
}
$key = 'HKCU:\Software\Microsoft\Windows\CurrentVersion\Uninstall\GhostCutDev'
$shortcut = Join-Path ([Environment]::GetFolderPath('Programs')) 'GhostCut.lnk'
if ((Test-Path $key) -or (Test-Path $shortcut)) { throw 'Runner already has an installed GhostCut' }
$root = Join-Path $env:TEMP "GhostCut 安装 test $([guid]::NewGuid())"
$target = Join-Path $root 'GhostCut App'
$occupied = Join-Path $root 'Media'
$sample = Join-Path $occupied 'sample.txt'
$owned = Join-Path $target 'qml\user-export.txt'
$exe = Join-Path $target 'GhostCut.exe'
$uninstaller = Join-Path $target 'Uninstall.exe'

function Invoke-TestSetup([string]$Arguments, [bool]$ShouldSucceed) {
    $p = Start-Process -FilePath $Installer -ArgumentList $Arguments -PassThru -Wait
    if (($p.ExitCode -eq 0) -ne $ShouldSucceed) {
        throw "Unexpected setup exit $($p.ExitCode) for $Arguments"
    }
}

function Test-InstalledApp {
    # Do not let SDKs or media tools on the runner hide a missing dependency.
    $oldPath = $env:PATH
    $oldBackend = $env:QT_QUICK_BACKEND
    try {
        $env:PATH = "$env:SystemRoot\System32;$env:SystemRoot"
        $env:QT_QUICK_BACKEND = 'software'
        $process = Start-Process -FilePath $exe -ArgumentList '--smoke' -WorkingDirectory $target -PassThru
        if (!$process.WaitForExit(60000)) {
            $process.Kill()
            throw 'Installed application did not complete its startup check'
        }
        if ($process.ExitCode -ne 0) { throw "Installed application startup failed with exit code $($process.ExitCode)" }
    } finally {
        $env:PATH = $oldPath
        $env:QT_QUICK_BACKEND = $oldBackend
    }
}

Write-Host 'Checking non-empty folder protection and custom installation path'
New-Item -ItemType Directory -Path $occupied -Force | Out-Null
Set-Content -LiteralPath $sample -Value 'keep'
# NSIS requires the unquoted /D argument last, even when the path contains spaces.
Invoke-TestSetup "/S /D=$occupied" $false
if ((Test-Path $key) -or (Get-Content $sample) -ne 'keep') { throw 'Non-empty target not protected' }

Invoke-TestSetup "/S /D=$target" $true
foreach ($file in @('ghostcut-mcp.exe','gc-separate.exe','BandIt-v2.onnx','onnxruntime.dll','onnxruntime_providers_shared.dll',
                    'ffmpeg.exe','ffprobe.exe','vision/vision.onnx','vision/face.onnx','vision/labels.json',
                    'Licenses/OpenCV.txt','Licenses/zlib.txt','Licenses/CLIP.txt','Licenses/YuNet.txt',
                    'Licenses/AudioSeparation/NOTICE.txt','Licenses/AudioSeparation/ONNXRuntime.txt',
                    'Licenses/AudioSeparation/CC-BY-SA-4.0.txt','speech.bin','whisper-cli.exe',
                    'Whisper-LICENSE.txt','whisper.cpp-LICENSE.txt','NOTICE.txt','LGPL.txt','LICENSE.txt')) {
    if (!(Test-Path -LiteralPath (Join-Path $target $file))) { throw "Missing installed dependency $file" }
}
if ((Get-FileHash "$target/speech.bin").Hash -ne '422f1ae452ade6f30a004d7e5c6a43195e4433bc370bf23fac9cc591f01a8898') { throw 'Installed speech model is damaged' }
$entry = Get-ItemProperty $key
if ($entry.DisplayName -ne 'GhostCut' -or $entry.DisplayVersion -ne $productVersion) {
    throw 'Installed and installer versions differ'
}
if ($entry.InstallLocation -ne $target -or $entry.EstimatedSize -le 0 -or
    $entry.UninstallString -ne ('"' + $uninstaller + '"') -or
    !(Test-Path $exe) -or !(Test-Path $uninstaller) -or !(Test-Path $shortcut)) {
    throw 'Registration or install incomplete'
}
$openCommand = 'HKCU:\Software\Classes\GhostCutDev.Project\shell\open\command'
if ((Get-Item $openCommand).GetValue('') -ne ('"' + $exe + '" "%1"')) { throw 'Incorrect project command' }
foreach ($extension in 'ghostcut','room','cutplay') {
    $formats = Get-Item "HKCU:\Software\Classes\.$extension\OpenWithProgids"
    if ($formats.GetValueNames() -notcontains 'GhostCutDev.Project') { throw "Missing $extension registration" }
}
Write-Host "Checking installed GhostCut $productVersion startup and file locks"
Test-InstalledApp
Set-Content $owned 'keep'
foreach ($binary in @($exe, "$target/ghostcut-mcp.exe", "$target/gc-separate.exe")) {
    $lock = [IO.File]::Open($binary, 'Open', 'Read', 'Read')
    try { Invoke-TestSetup '/S' $false } finally { $lock.Dispose() }
}
$profileDir = Join-Path $env:LOCALAPPDATA 'GhostCut\GhostCut Windows Dev'
$profileMarker = Join-Path $profileDir 'installer-preserve-check.tmp'
$createdProfileDir = !(Test-Path $profileDir)
New-Item -ItemType Directory -Path $profileDir -Force | Out-Null
Set-Content -LiteralPath $profileMarker -Value 'preserve-user-settings'
try {
    Write-Host 'Checking reinstall over the existing installation'
    Invoke-TestSetup '/S' $true
    if ((Get-ItemProperty $key).InstallLocation -ne $target) { throw 'Upgrade lost custom path' }
    if ((Get-Content -LiteralPath $profileMarker) -ne 'preserve-user-settings') { throw 'Upgrade touched user profile data' }

    Test-InstalledApp
    Write-Host 'Checking removal of packaged files and preservation of user data'
    $uninstall = Start-Process $uninstaller -ArgumentList '/S' -PassThru -Wait
    if ($uninstall.ExitCode -ne 0 -or (Test-Path $key) -or (Test-Path $shortcut) -or
        (Test-Path $exe) -or (Test-Path $uninstaller) -or (Get-Content $owned) -ne 'keep') {
        throw 'Uninstall failed or removed user data'
    }
    if ((Get-Content -LiteralPath $profileMarker) -ne 'preserve-user-settings') { throw 'Uninstall removed user profile data' }
} finally {
    if (Test-Path $profileMarker) { Remove-Item -LiteralPath $profileMarker -Force }
    if ($createdProfileDir -and (Test-Path $profileDir) -and @(Get-ChildItem -LiteralPath $profileDir -Force).Count -eq 0) {
        [IO.Directory]::Delete($profileDir, $false)
    }
}
if (Test-Path $openCommand) { throw "GhostCut project handler still registered" }
$leftovers = @(Get-ChildItem -LiteralPath $target -Recurse -File -Force)
if ($leftovers.Count -ne 1) { throw "Unexpected leftovers in $target" }
Remove-Item -LiteralPath $owned, $sample
foreach ($dir in @((Join-Path $target 'qml'), $target, $occupied, $root)) {
    [IO.Directory]::Delete($dir, $false)
}
