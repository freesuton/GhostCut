# Run from an x64 MSVC developer shell with Qt 6.8.3 (Quick + Multimedia) on PATH.
param([switch]$Package)
$ErrorActionPreference = 'Stop'
function Assert-NativeSuccess {
    if ($LASTEXITCODE -ne 0) { throw "Command failed with exit code $LASTEXITCODE" }
}
function Invoke-CodeSign([string]$TargetPath) {
    $timestamp = if ($env:GHOSTCUT_TIMESTAMP_URL) { $env:GHOSTCUT_TIMESTAMP_URL } else { 'http://timestamp.digicert.com' }
    if ($env:GHOSTCUT_SIGN_CMD) {
        $cmd = $env:GHOSTCUT_SIGN_CMD.Replace('{file}', $TargetPath)
        Invoke-Expression $cmd
        Assert-NativeSuccess
    } elseif ($env:GHOSTCUT_SIGN_PFX -or $env:GHOSTCUT_SIGN_THUMBPRINT) {
        $signtool = Get-Command signtool.exe -ErrorAction Stop
        $signArgs = @('sign', '/fd', 'SHA256', '/tr', $timestamp, '/td', 'SHA256')
        if ($env:GHOSTCUT_SIGN_PFX) {
            $signArgs += @('/f', $env:GHOSTCUT_SIGN_PFX)
            if ($env:GHOSTCUT_SIGN_PASSWORD) { $signArgs += @('/p', $env:GHOSTCUT_SIGN_PASSWORD) }
        } else {
            $signArgs += @('/sha1', $env:GHOSTCUT_SIGN_THUMBPRINT)
        }
        $signArgs += $TargetPath
        & $signtool.Source @signArgs
        Assert-NativeSuccess
    } else {
        return
    }
    $sig = Get-AuthenticodeSignature -LiteralPath $TargetPath
    if ($sig.Status -ne 'Valid') { throw "Code signature verification failed for $TargetPath ($($sig.Status))" }
}
$root = (Resolve-Path "$PSScriptRoot/../..").Path
$build = "$root/build/windows-msvc"
$stage = "$build/package"
$qt = Split-Path (Split-Path (Get-Command windeployqt.exe).Source)
$env:Path = "$qt/bin;$env:Path"
New-Item -ItemType Directory -Path $build -Force | Out-Null
$zip = "$build/ffmpeg.zip"
$hash = 'b9bbbb3acece000cbeec994f856649354e52c773807841e78908374b24d658fd'
if (!(Test-Path $zip)) {
    Invoke-WebRequest 'https://www.gyan.dev/ffmpeg/builds/packages/ffmpeg-9.1-essentials_build.zip' -OutFile $zip
}
if ((Get-FileHash $zip -Algorithm SHA256).Hash -ne $hash) { throw 'FFmpeg checksum mismatch' }
Expand-Archive -LiteralPath $zip -DestinationPath $build -Force
$ff = "$build/ffmpeg-9.1-essentials_build"
$speech = "$build/speech"
& "$PSScriptRoot/speech.ps1" -Directory $speech
python "$root/Windows/prepare_analysis.py"
Assert-NativeSuccess
python "$root/Windows/prepare_vision.py"
Assert-NativeSuccess
cmake -S "$root/Windows" "-DGC_ACCEPTANCE=ON" "-DBUILD_TESTING=ON" "-DSPEECH_FIXTURE=$speech/whisper.cpp-1.7.6/samples/jfk.wav" -B "$build/obj" -G Ninja "-DCMAKE_PREFIX_PATH=$qt" "-DCMAKE_BUILD_TYPE=Release"
Assert-NativeSuccess
cmake --build "$build/obj" --parallel 4
Assert-NativeSuccess
Copy-Item "$ff/bin/ffmpeg.exe","$ff/bin/ffprobe.exe" "$build/obj/"
Copy-Item "$speech/win/bin/whisper-cli.exe","$speech/speech.bin" "$build/obj/"
python "$root/Windows/Tests/windows_runtime.py" "$build/obj"
Assert-NativeSuccess
if ($Package -and $env:GITHUB_ACTIONS -eq 'true') {
    ctest --test-dir "$build/obj" -R '^(timeline|window|windows_runtime|mac_reference|packaging_check)$' '--no-tests=error' --output-on-failure --output-junit "$build/acceptance.xml"
} else {
    ctest --test-dir "$build/obj" '--no-tests=error' --output-on-failure --output-junit "$build/acceptance.xml"
}
Assert-NativeSuccess
if (!$Package) { return }

$version = (Get-Content "$build/obj/version.txt" -Raw).Trim()
if ($version -notmatch '^\d+\.\d+\.\d+$') { throw 'Invalid application version' }
if (Test-Path $stage) { $stage = "$build/package-$([guid]::NewGuid())" }
New-Item -ItemType Directory -Path $stage | Out-Null
foreach ($file in @('GhostCut.exe','ghostcut-mcp.exe','gc-separate.exe','BandIt-v2.onnx',
                    'onnxruntime.dll','onnxruntime_providers_shared.dll','ffmpeg.exe','ffprobe.exe')) {
    Copy-Item -LiteralPath "$build/obj/$file" -Destination "$stage/"
}
python "$root/Windows/prepare_analysis.py" --notices "$stage/Licenses"
Assert-NativeSuccess
New-Item -ItemType Directory -Path "$stage/vision" -Force | Out-Null
Copy-Item "$build/obj/vision/vision.onnx","$build/obj/vision/face.onnx","$build/obj/vision/labels.json" "$stage/vision/"
Copy-Item "$root/build/windows/vision/CLIP.txt","$root/build/windows/vision/YuNet.txt" "$stage/Licenses/"
Copy-Item "$build/obj/whisper-cli.exe","$build/obj/speech.bin","$speech/Whisper-LICENSE.txt" "$stage/"
Copy-Item "$speech/whisper.cpp-1.7.6/LICENSE" "$stage/whisper.cpp-LICENSE.txt"
Copy-Item "$root/LICENSE" "$stage/LICENSE.txt"
Copy-Item "$ff/LICENSE" "$stage/FFmpeg-LICENSE.txt"
Copy-Item "$ff/README.txt" "$stage/FFmpeg-README.txt"
Copy-Item "$PSScriptRoot/NOTICE.txt","$PSScriptRoot/LGPL.txt" "$stage/"
$crt = Get-ChildItem "$env:VCToolsRedistDir/x64" -Directory -Filter 'Microsoft.VC*.CRT' | Select-Object -First 1
if (!$crt) { throw 'Missing MSVC x64 runtime DLLs' }
Copy-Item "$($crt.FullName)/*.dll" "$stage/"
windeployqt.exe --release --no-translations --no-compiler-runtime --qmldir "$root/Windows/UI" "$stage/GhostCut.exe"
Assert-NativeSuccess
foreach ($exe in @('GhostCut.exe','ghostcut-mcp.exe','gc-separate.exe')) {
    Invoke-CodeSign "$stage/$exe"
}
# Launch the staged bundle without the local Qt SDK or a system FFmpeg.
$oldPath = $env:Path
try {
    $env:Path = "$env:SystemRoot\System32;$env:SystemRoot"
    $env:QT_QPA_PLATFORM = 'offscreen'
    $env:QT_QUICK_BACKEND = 'software'
    $process = Start-Process "$stage/GhostCut.exe" -ArgumentList '--smoke' -PassThru -Wait
    if ($process.ExitCode -ne 0) { throw "Packaged UI smoke test failed" }
} finally {
    $env:Path = $oldPath
}
python "$PSScriptRoot/manifest.py" "$stage" "$build/uninstall.nsh"
Assert-NativeSuccess
$installer = "$build/GhostCut-$version-x64-Setup.exe"
& "${env:ProgramFiles(x86)}\NSIS\makensis.exe" /V3 "/DGC_VERSION=$version" "/DSTAGE=$stage" "/DOUTPUT=$installer" "/DUNINSTALL_FILES=$build/uninstall.nsh" "$PSScriptRoot/Setup.nsi"
Assert-NativeSuccess
Invoke-CodeSign $installer
$sha = (Get-FileHash $installer -Algorithm SHA256).Hash
Set-Content -LiteralPath "$installer.sha256" -Value "$sha  $(Split-Path $installer -Leaf)" -Encoding Ascii
Get-FileHash $installer -Algorithm SHA256
$portable = "$build/GhostCut-$version-win-x64.zip"
if (Test-Path $portable) { Remove-Item -LiteralPath $portable -Force }
python -c "import pathlib, sys, zipfile; src, out, root_name = pathlib.Path(sys.argv[1]), pathlib.Path(sys.argv[2]), sys.argv[3]; files = sorted(p for p in src.rglob('*') if p.is_file()); zf = zipfile.ZipFile(out, 'w', compression=zipfile.ZIP_DEFLATED, compresslevel=6); [zf.write(p, f'{root_name}/{p.relative_to(src).as_posix()}') for p in files]; zf.close(); bad = zipfile.ZipFile(out, 'r').testzip(); assert bad is None, f'Bad zip entry: {bad}'" "$stage" "$portable" "GhostCut-$version"
Assert-NativeSuccess
$portableSha = (Get-FileHash $portable -Algorithm SHA256).Hash.ToLower()
Set-Content -LiteralPath "$portable.sha256" -Value "$portableSha  $(Split-Path $portable -Leaf)" -Encoding Ascii
Get-FileHash $portable -Algorithm SHA256
