"""Static verification of Windows packaging, code-signing hooks, installer manifest and version sync."""
import re
from pathlib import Path

root = Path(__file__).resolve().parents[2]
windows = root / "Windows"

cmake = (windows / "CMakeLists.txt").read_text(encoding="utf-8")
version_match = re.search(r"project\(GhostCutWindows VERSION (\d+\.\d+\.\d+) LANGUAGES CXX\)", cmake)
assert version_match, "Missing numeric 3-part SemVer in Windows/CMakeLists.txt"
version = version_match.group(1)

readme = (windows / "README.md").read_text(encoding="utf-8")
assert readme.startswith(f"# GhostCut Windows Dev {version}\n"), f"README heading out of sync with CMake version {version}"

mcp_doc = (windows / "MCP_COVERAGE.md").read_text(encoding="utf-8")
assert mcp_doc.startswith(f"# Windows Dev {version} "), f"MCP_COVERAGE heading out of sync with CMake version {version}"

build_ps1 = (windows / "Packaging/build.ps1").read_text(encoding="utf-8")
setup_nsi = (windows / "Packaging/Setup.nsi").read_text(encoding="utf-8")
installer_ps1 = (windows / "Tests/installer.ps1").read_text(encoding="utf-8")
notice = (windows / "Packaging/NOTICE.txt").read_text(encoding="utf-8")
workflow = (root / ".github/workflows/windows-dev.yml").read_text(encoding="utf-8")

# Packaging must remain opt-in by default.
assert "param([switch]$Package)" in build_ps1
assert "if (!$Package) { return }" in build_ps1
assert "default: false" in workflow

# Runtime binary audit and optional Authenticode signing hooks must cover all 3 first-party executables + installer.
assert "windows_runtime.py" in build_ps1
assert "function Invoke-CodeSign" in build_ps1
for target in ("GhostCutDev.exe", "ghostcut-mcp.exe", "gc-separate.exe"):
    assert target in build_ps1, f"Missing {target} in build.ps1"
assert "Invoke-CodeSign $installer" in build_ps1
assert "Get-AuthenticodeSignature" in build_ps1

# Every staged binary, model, and license checked by installer.ps1 must be staged by build.ps1.
required_assets = [
    "GhostCutDev.exe",
    "ghostcut-mcp.exe",
    "gc-separate.exe",
    "BandIt-v2.onnx",
    "onnxruntime.dll",
    "onnxruntime_providers_shared.dll",
    "ffmpeg.exe",
    "ffprobe.exe",
    "vision/vision.onnx",
    "vision/face.onnx",
    "vision/labels.json",
    "whisper-cli.exe",
    "speech.bin",
    "NOTICE.txt",
    "LGPL.txt",
    "LICENSE.txt",
    "Licenses/CLIP.txt",
    "Licenses/YuNet.txt",
]
for asset in required_assets:
    stem = asset.split("/")[-1]
    assert stem in build_ps1, f"build.ps1 does not stage {asset}"
    if asset != "GhostCutDev.exe":
        assert asset in installer_ps1, f"installer.ps1 does not verify {asset}"

# NSIS installer safety invariants: 64-bit guard, no recursive RMDir on $INSTDIR, file-in-use checks, extensions, ARP metadata.
assert "${RunningX64}" in setup_nsi
assert 'RMDir /r "$INSTDIR"' not in setup_nsi
assert '!include "${UNINSTALL_FILES}"' in setup_nsi
for ext in (".ghostcut", ".room", ".cutplay"):
    assert f'Software\\Classes\\{ext}\\OpenWithProgids' in setup_nsi
    assert f'DeleteRegValue HKCU "Software\\Classes\\{ext}\\OpenWithProgids"' in setup_nsi
for exe in ("${EXE}", "ffmpeg.exe", "whisper-cli.exe", "ffprobe.exe", "ghostcut-mcp.exe", "gc-separate.exe"):
    assert setup_nsi.count(f'!insertmacro CheckIdle "{exe}"') == 2, f"Expected install+uninstall CheckIdle for {exe}"
for field in ("DisplayName", "DisplayVersion", "Publisher", "InstallLocation", "UninstallString", "QuietUninstallString", "URLInfoAbout", "URLUpdateInfo"):
    assert f'"{field}"' in setup_nsi, f"Missing ARP metadata field {field}"

# Third-party notices must cover every bundled runtime/model.
for component in ("Qt 6.8.3", "FFmpeg", "whisper.cpp", "OpenCV", "BandIt", "ONNX Runtime", "CLIP", "YuNet"):
    assert component in notice, f"NOTICE.txt missing attribution for {component}"

# Windows update feed must exist and be valid Sparkle RSS XML.
import xml.etree.ElementTree as ET
appcast = root / "windows-appcast.xml"
assert appcast.is_file(), "Missing windows-appcast.xml at repository root"
rss = ET.fromstring(appcast.read_text(encoding="utf-8"))
assert rss.tag == "rss" and rss.find("channel") is not None, "Invalid windows-appcast.xml structure"

print(f"Packaging, signing hooks, installer manifest, update feed, and version {version} verified.")
