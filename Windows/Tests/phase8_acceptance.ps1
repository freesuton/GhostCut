# Phase 8 Windows 11 real-machine acceptance harness.
# Run in PowerShell 7 on a physical Windows 11 x64 machine against an installed GhostCut Dev
# folder or a built Windows x64 output directory. Never modifies real user AI client configs.
param(
    [string]$AppDir = "$env:LOCALAPPDATA\Programs\GhostCut Dev",
    [string]$OutputDir = (Join-Path (Get-Location) "phase8-output"),
    [string]$Installer = "",
    [switch]$RunInstallerTest
)

$ErrorActionPreference = 'Stop'
$AppDir = (Resolve-Path $AppDir).Path
New-Item -ItemType Directory -Path $OutputDir -Force | Out-Null
$shotsDir = Join-Path $OutputDir "screenshots"
$mediaDir = Join-Path $OutputDir "media"
New-Item -ItemType Directory -Path $shotsDir, $mediaDir -Force | Out-Null

$exe = Join-Path $AppDir "GhostCutDev.exe"
$mcp = Join-Path $AppDir "ghostcut-mcp.exe"
$sep = Join-Path $AppDir "gc-separate.exe"
$ffmpeg = Join-Path $AppDir "ffmpeg.exe"
$ffprobe = Join-Path $AppDir "ffprobe.exe"

foreach ($bin in @($exe, $mcp, $sep, $ffmpeg, $ffprobe)) {
    if (!(Test-Path -LiteralPath $bin)) { throw "Missing required binary: $bin" }
}

$report = [ordered]@{
    timestampUtc = (Get-Date).ToUniversalTime().ToString("o")
    appDir = $AppDir
    appVersion = (Get-Item $exe).VersionInfo.ProductVersion
    os = [ordered]@{}
    gpus = @()
    binaries = [ordered]@{}
    dpiCaptures = [ordered]@{}
    encoders = [ordered]@{}
    aiClients = [ordered]@{}
    updatesFeed = [ordered]@{}
    installerTest = "skipped"
    failures = @()
}

function Add-Failure([string]$Message) {
    $report.failures += $Message
    Write-Warning $Message
}

# 1. Host OS & GPU inventory
$osInfo = Get-CimInstance Win32_OperatingSystem
$cpuInfo = Get-CimInstance Win32_Processor | Select-Object -First 1
$report.os = [ordered]@{
    caption = $osInfo.Caption
    version = $osInfo.Version
    build = $osInfo.BuildNumber
    arch = $osInfo.OSArchitecture
    cpu = $cpuInfo.Name
    ramGB = [math]::Round($osInfo.TotalVisibleMemorySize / 1MB, 1)
}
$report.gpus = @(Get-CimInstance Win32_VideoController | ForEach-Object {
    [ordered]@{
        name = $_.Name
        driverVersion = $_.DriverVersion
        adapterRamGB = if ($_.AdapterRAM) { [math]::Round($_.AdapterRAM / 1GB, 1) } else { 0 }
    }
})

# 2. Binary presence & Authenticode status
foreach ($name in @('GhostCutDev.exe','ghostcut-mcp.exe','gc-separate.exe')) {
    $p = Join-Path $AppDir $name
    $sig = Get-AuthenticodeSignature -LiteralPath $p
    $report.binaries[$name] = [ordered]@{
        exists = $true
        sizeBytes = (Get-Item $p).Length
        signatureStatus = [string]$sig.Status
        signer = if ($sig.SignerCertificate) { $sig.SignerCertificate.Subject } else { "" }
    }
}

# 3. Real Windows GUI smoke capture across 100%, 125%, 150%, 200% DPI scales
foreach ($scale in @('1', '1.25', '1.5', '2')) {
    $png = Join-Path $shotsDir ("smoke-" + ($scale -replace '\.', '_') + ".png")
    $oldScale = $env:QT_SCALE_FACTOR
    try {
        $env:QT_SCALE_FACTOR = $scale
        $proc = Start-Process -FilePath $exe -ArgumentList @('--smoke', '--capture', $png) -PassThru -Wait
        $ok = ($proc.ExitCode -eq 0) -and (Test-Path -LiteralPath $png) -and ((Get-Item $png).Length -gt 0)
        $report.dpiCaptures[$scale] = [ordered]@{ exitCode = $proc.ExitCode; captured = $ok; file = $png }
        if (!$ok) { Add-Failure "Smoke capture failed at QT_SCALE_FACTOR=$scale (exit $($proc.ExitCode))" }
    } finally {
        if ($null -eq $oldScale) { Remove-Item Env:QT_SCALE_FACTOR -ErrorAction SilentlyContinue }
        else { $env:QT_SCALE_FACTOR = $oldScale }
    }
}

# 4. Real GPU encoder probe (SDR H.264 + 10-bit Rec.2020 HLG HEVC) & ffprobe color signaling check
$sdrEncoders = @('h264_nvenc', 'h264_qsv', 'h264_amf', 'libx264')
$hdrEncoders = @('hevc_nvenc', 'hevc_qsv', 'hevc_amf', 'libx265')

foreach ($enc in $sdrEncoders) {
    $out = Join-Path $mediaDir "sdr-$enc.mp4"
    $args = @('-y','-nostdin','-loglevel','error','-f','lavfi','-i','testsrc2=s=1280x720:r=30:d=1',
              '-c:v',$enc,'-pix_fmt','yuv420p','-colorspace','bt709','-color_primaries','bt709',
              '-color_trc','bt709','-color_range','tv','-movflags','+faststart',$out)
    $sw = [Diagnostics.Stopwatch]::StartNew()
    & $ffmpeg @args 2>$null
    $sw.Stop()
    if ($LASTEXITCODE -eq 0 -and (Test-Path $out)) {
        $probe = & $ffprobe -v error -select_streams v:0 -show_entries stream=codec_name,pix_fmt,color_space,color_primaries,color_transfer,color_range -of json $out | ConvertFrom-Json
        $s = $probe.streams[0]
        $signaled = ($s.color_primaries -eq 'bt709' -and $s.color_transfer -eq 'bt709' -and $s.color_space -eq 'bt709')
        $report.encoders[$enc] = [ordered]@{ available = $true; elapsedMs = $sw.ElapsedMilliseconds; pixFmt = $s.pix_fmt; colorSignaled = $signaled }
        if (!$signaled) { Add-Failure "SDR color signaling incomplete for $enc" }
    } else {
        $report.encoders[$enc] = [ordered]@{ available = $false }
        if ($enc -eq 'libx264') { Add-Failure "Baseline CPU encoder libx264 failed" }
    }
}

foreach ($enc in $hdrEncoders) {
    $out = Join-Path $mediaDir "hdr-$enc.mp4"
    $pixFmt = if ($enc -eq 'libx265') { 'yuv420p10le' } else { 'p010le' }
    $args = @('-y','-nostdin','-loglevel','error','-f','lavfi','-i','testsrc2=s=1280x720:r=30:d=1',
              '-c:v',$enc,'-pix_fmt',$pixFmt,'-colorspace','bt2020nc','-color_primaries','bt2020',
              '-color_trc','arib-std-b67','-color_range','tv','-tag:v','hvc1','-movflags','+faststart',$out)
    $sw = [Diagnostics.Stopwatch]::StartNew()
    & $ffmpeg @args 2>$null
    $sw.Stop()
    if ($LASTEXITCODE -eq 0 -and (Test-Path $out)) {
        $probe = & $ffprobe -v error -select_streams v:0 -show_entries stream=codec_name,pix_fmt,color_space,color_primaries,color_transfer,color_range -of json $out | ConvertFrom-Json
        $s = $probe.streams[0]
        $tenBit = ($s.pix_fmt -match '10')
        $signaled = ($s.color_primaries -eq 'bt2020' -and $s.color_transfer -eq 'arib-std-b67' -and $s.color_space -eq 'bt2020nc')
        $report.encoders[$enc] = [ordered]@{ available = $true; elapsedMs = $sw.ElapsedMilliseconds; pixFmt = $s.pix_fmt; tenBit = $tenBit; hlgSignaled = $signaled }
        if (!$tenBit -or !$signaled) { Add-Failure "10-bit HLG signaling incomplete for $enc (pix_fmt=$($s.pix_fmt))" }
    } else {
        $report.encoders[$enc] = [ordered]@{ available = $false }
        if ($enc -eq 'libx265') { Add-Failure "Baseline CPU 10-bit HLG encoder libx265 failed" }
    }
}

# 5. Read-only detection of installed AI clients & ghostcut-mcp guard check
$clientChecks = [ordered]@{
    claude = @("$env:APPDATA\Claude\claude_desktop_config.json", "$env:LOCALAPPDATA\Programs\Claude\Claude.exe")
    codex = @("$env:USERPROFILE\.codex\config.toml", "$env:APPDATA\npm\codex.cmd")
    gemini = @("$env:LOCALAPPDATA\Programs\Gemini\Gemini.exe")
    antigravity = @("$env:USERPROFILE\.gemini\config\mcp_config.json", "$env:LOCALAPPDATA\Programs\Antigravity\Antigravity.exe")
    deepseek = @("$env:USERPROFILE\.dsh\profiles\desktop\cordis.patch.yml", "$env:LOCALAPPDATA\Programs\DeepSeek Harness\DeepSeek Harness.exe")
}
foreach ($k in $clientChecks.Keys) {
    $hits = @($clientChecks[$k] | Where-Object { Test-Path -LiteralPath $_ })
    $report.aiClients[$k] = [ordered]@{ detected = ($hits.Count -gt 0); paths = $hits }
}
& $mcp "invalid-arg" 2>$null
if ($LASTEXITCODE -ne 2) { Add-Failure "ghostcut-mcp.exe argument guard returned unexpected exit code $LASTEXITCODE" }

# 6. Live HTTPS update feed check
try {
    $feedUrl = 'https://raw.githubusercontent.com/freesuton/GhostCut/main/windows-appcast.xml'
    $resp = Invoke-WebRequest -Uri $feedUrl -TimeoutSec 10
    [xml]$xml = $resp.Content
    $okXml = ($xml.rss.channel -ne $null)
    $report.updatesFeed = [ordered]@{ url = $feedUrl; statusCode = $resp.StatusCode; validRss = $okXml }
    if (!$okXml) { Add-Failure "Update feed did not parse as Sparkle RSS" }
} catch {
    $report.updatesFeed = [ordered]@{ reachable = $false; error = $_.Exception.Message }
    Add-Failure "Update feed check failed: $($_.Exception.Message)"
}

# 7. Optional clean-machine installer / upgrade / uninstall acceptance
if ($RunInstallerTest) {
    if ([string]::IsNullOrWhiteSpace($Installer)) { throw "Pass -Installer <path-to-Setup.exe> with -RunInstallerTest" }
    $script = Join-Path $PSScriptRoot "installer.ps1"
    & $script -Installer $Installer
    $report.installerTest = "passed"
}

# 8. Write JSON & Markdown reports
$jsonPath = Join-Path $OutputDir "phase8-report.json"
$mdPath = Join-Path $OutputDir "phase8-report.md"
$report | ConvertTo-Json -Depth 6 | Set-Content -LiteralPath $jsonPath -Encoding utf8

$md = @()
$md += "# GhostCut Windows Phase 8 Acceptance Report"
$md += ""
$md += "- **Timestamp (UTC)**: $($report.timestampUtc)"
$md += "- **App Version**: $($report.appVersion)"
$md += "- **OS**: $($report.os.caption) (Build $($report.os.build), $($report.os.arch))"
$md += "- **CPU / RAM**: $($report.os.cpu) / $($report.os.ramGB) GB"
$md += "- **GPUs**: $(($report.gpus | ForEach-Object { "$($_.name) ($($_.driverVersion))" }) -join '; ')"
$md += "- **Automated Failures**: $($report.failures.Count)"
$md += ""
$md += "## Encoder Matrix"
$md += "| Encoder | Available | Time (ms) | Pixel Format | Color Signaled |"
$md += "| --- | --- | --- | --- | --- |"
foreach ($k in $report.encoders.Keys) {
    $e = $report.encoders[$k]
    $sig = if ($e.Contains('hlgSignaled')) { $e.hlgSignaled } elseif ($e.Contains('colorSignaled')) { $e.colorSignaled } else { '-' }
    $md += "| $k | $($e.available) | $($e.elapsedMs) | $($e.pixFmt) | $sig |"
}
$md += ""
$md += "## DPI Smoke Captures"
foreach ($k in $report.dpiCaptures.Keys) {
    $c = $report.dpiCaptures[$k]
    $md += "- Scale ${k}x: captured=$($c.captured) (exit=$($c.exitCode)) — ``$($c.file)``"
}
$md += ""
$md += "## Detected AI Clients (Read-Only)"
foreach ($k in $report.aiClients.Keys) {
    $a = $report.aiClients[$k]
    $md += "- **$k**: detected=$($a.detected)"
}
if ($report.failures.Count -gt 0) {
    $md += ""
    $md += "## Failures"
    foreach ($f in $report.failures) { $md += "- $f" }
}
$md -join "`n" | Set-Content -LiteralPath $mdPath -Encoding utf8

Write-Host "Phase 8 report written to:"
Write-Host "  $jsonPath"
Write-Host "  $mdPath"
if ($report.failures.Count -gt 0) { exit 1 }
