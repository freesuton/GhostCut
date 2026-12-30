"""Static verification of Windows packaging, code-signing hooks, installer manifest and version sync."""
import hashlib
import re
import sys
from pathlib import Path

sys.dont_write_bytecode = True

root = Path(__file__).resolve().parents[2]
windows = root / "Windows"

cmake = (windows / "CMakeLists.txt").read_text(encoding="utf-8")
version_match = re.search(r"project\(GhostCutWindows VERSION (\d+\.\d+\.\d+) LANGUAGES CXX\)", cmake)
assert version_match, "Missing numeric 3-part SemVer in Windows/CMakeLists.txt"
version = version_match.group(1)

xcode = (root / "GhostCut.xcodeproj/project.pbxproj").read_text(encoding="utf-8")
mac_versions = set(re.findall(r"^\s*MARKETING_VERSION\s*=\s*([^;]+);", xcode, re.MULTILINE))
assert mac_versions == {version}, f"Windows {version} must match the Mac marketing version(s) {mac_versions}"

readme = (windows / "README.md").read_text(encoding="utf-8")
assert readme.startswith(f"# GhostCut Windows {version}\n"), f"README heading out of sync with CMake version {version}"

mcp_doc = (windows / "MCP_COVERAGE.md").read_text(encoding="utf-8")
assert mcp_doc.startswith(f"# GhostCut Windows {version} "), f"MCP_COVERAGE heading out of sync with CMake version {version}"

build_ps1 = (windows / "Packaging/build.ps1").read_text(encoding="utf-8")
setup_nsi = (windows / "Packaging/Setup.nsi").read_text(encoding="utf-8")
installer_ps1 = (windows / "Tests/installer.ps1").read_text(encoding="utf-8")
notice = (windows / "Packaging/NOTICE.txt").read_text(encoding="utf-8")
workflow = (root / ".github/workflows/windows-dev.yml").read_text(encoding="utf-8")

# Packaging must remain opt-in by default.
assert "param([switch]$Package)" in build_ps1
assert "if (!$Package) { return }" in build_ps1
assert "workflow_dispatch:" in workflow and "contents: read" in workflow
assert "persist-credentials: false" in workflow
assert "Windows/Tests/release_installer.py" in workflow and "Windows/Tests/installer.ps1" in workflow
for forbidden in ("contents: write", "build.ps1", "install-qt", "cmake ", "pip install", "gh release upload", "  push:"):
    assert forbidden not in workflow, f"Unexpected build or publishing step in installer verification: {forbidden}"
assert "--smoke" in installer_ps1 and "ExpectedVersion" in installer_ps1

# Runtime binary audit and optional Authenticode signing hooks must cover all 3 first-party executables + installer.
assert "windows_runtime.py" in build_ps1
assert "function Invoke-CodeSign" in build_ps1
for target in ("GhostCut.exe", "ghostcut-mcp.exe", "gc-separate.exe"):
    assert target in build_ps1, f"Missing {target} in build.ps1"
assert "Invoke-CodeSign $installer" in build_ps1
assert "Get-AuthenticodeSignature" in build_ps1

# Every staged binary, model, and license checked by installer.ps1 must be staged by build.ps1.
required_assets = [
    "GhostCut.exe",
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
    if asset != "GhostCut.exe":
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
import importlib.util
import tempfile
import xml.etree.ElementTree as ET
appcast = root / "windows-appcast.xml"
assert appcast.is_file(), "Missing windows-appcast.xml at repository root"
rss = ET.fromstring(appcast.read_text(encoding="utf-8"))
assert rss.tag == "rss" and rss.find("channel") is not None, "Invalid windows-appcast.xml structure"

# Verify update_appcast.py round-trip generation and strict HTTPS/CDATA validation.
spec = importlib.util.spec_from_file_location("update_appcast", windows / "Packaging/update_appcast.py")
mod = importlib.util.module_from_spec(spec)
spec.loader.exec_module(mod)
with tempfile.TemporaryDirectory() as tmp:
    fake_exe = Path(tmp) / "GhostCut-0.8.0-x64-Setup.exe"
    fake_exe.write_bytes(b"MZ" + b"\x00" * 1024)
    out_xml = Path(tmp) / "windows-appcast.xml"
    assert mod.main([
        "--version", version,
        "--installer", str(fake_exe),
        "--url", f"https://github.com/freesuton/GhostCut/releases/download/win-v{version}/GhostCut-{version}-x64-Setup.exe",
        "--link", f"https://github.com/freesuton/GhostCut/releases/tag/win-v{version}",
        "--notes", "Line one\nLine two",
        "--output", str(out_xml),
    ]) == 0
    gen = ET.fromstring(out_xml.read_text(encoding="utf-8"))
    enc = gen.find("channel/item/enclosure")
    assert enc is not None and enc.attrib.get("{http://www.andymatuschak.org/xml-namespaces/sparkle}os") == "windows"
    assert len(enc.attrib.get("{http://www.andymatuschak.org/xml-namespaces/sparkle}sha256", "")) == 64
    for bad_url in ("http://example.com/a.exe", "https://user:pass@example.com/a.exe"):
        try:
            mod.validate_https(bad_url)
            raise AssertionError(f"Expected rejection for {bad_url}")
        except ValueError:
            pass
    try:
        mod.build_appcast(version, "https://example.com/a.exe", "https://example.com/r", 10, "a" * 64, "bad ]]> note")
        raise AssertionError("Expected rejection for CDATA terminator")
    except ValueError:
        pass

    # Verify incremental Patch ZIP generation, application, and <sparkle:patch> appcast generation.
    pspec = importlib.util.spec_from_file_location("make_patch", windows / "Packaging/make_patch.py")
    pmod = importlib.util.module_from_spec(pspec)
    pspec.loader.exec_module(pmod)
    old_stage = Path(tmp) / "old_stage"
    new_stage = Path(tmp) / "new_stage"
    (old_stage / "vision").mkdir(parents=True)
    (new_stage / "vision").mkdir(parents=True)
    (old_stage / "GhostCut.exe").write_bytes(b"MZold-binary")
    (new_stage / "GhostCut.exe").write_bytes(b"MZnew-binary-updated")
    (old_stage / "BandIt-v2.onnx").write_bytes(b"BIG-UNCHANGED-MODEL" * 100)
    (new_stage / "BandIt-v2.onnx").write_bytes(b"BIG-UNCHANGED-MODEL" * 100)
    (old_stage / "vision/old.txt").write_text("obsolete", encoding="utf-8")
    (new_stage / "vision/new.txt").write_text("added", encoding="utf-8")
    patch_zip = Path(tmp) / f"GhostCut-{version}-from-1.0.0-win-x64-patch.zip"
    psize, psha, changed, removed = pmod.build_patch(old_stage, new_stage, "1.0.0", version, patch_zip, verify=True)
    assert psize > 0 and len(psha) == 64
    assert changed == ["GhostCut.exe", "vision/new.txt"] and removed == ["vision/old.txt"]
    assert mod.main([
        "--version", version,
        "--installer", str(fake_exe),
        "--url", f"https://github.com/freesuton/GhostCut/releases/download/v{version}/GhostCut-{version}-win-x64.zip",
        "--link", f"https://github.com/freesuton/GhostCut/releases/tag/v{version}",
        "--patch", f"1.0.0|https://github.com/freesuton/GhostCut/releases/download/v{version}/{patch_zip.name}|{patch_zip}",
        "--notes", "Incremental update support",
        "--output", str(out_xml),
    ]) == 0
    gen_delta = ET.fromstring(out_xml.read_text(encoding="utf-8"))
    ns = {"sparkle": "http://www.andymatuschak.org/xml-namespaces/sparkle"}
    patch_el = gen_delta.find("channel/item/sparkle:deltas/sparkle:patch", ns)
    assert patch_el is not None
    assert patch_el.attrib.get("{http://www.andymatuschak.org/xml-namespaces/sparkle}deltaFrom") == "1.0.0"
    assert patch_el.attrib.get("{http://www.andymatuschak.org/xml-namespaces/sparkle}sha256") == psha

# Check asset selection and integrity without downloading or executing an installer.
import release_installer as installer

with tempfile.TemporaryDirectory() as tmp:
    local = Path(tmp) / f"GhostCut-{version}-x64-Setup.exe"
    local.write_bytes(b"MZtest")
    digest = hashlib.sha256(local.read_bytes()).hexdigest()
    asset = {"name": local.name, "state": "uploaded", "digest": "sha256:" + digest, "size": local.stat().st_size}
    dev = dict(asset, name=f"GhostCut-Dev-{version}-x64-Setup.exe")
    tag = "v" + version
    for candidate in (asset, dev):
        release = {"tag_name": tag, "assets": [{"name": "GhostCut.dmg"}, candidate]}
        assert installer.select_installer(release, tag, digest.upper()) == (version, candidate)
    assert installer.verify_file(local, asset) == digest
    for assets, expected in (([], ""), ([dev, asset], ""), ([asset], "0" * 64),
                             ([dict(asset, state="starter")], ""), ([dict(asset, digest=None)], "")):
        try:
            installer.select_installer({"tag_name": tag, "assets": assets}, tag, expected)
            raise AssertionError("Accepted an incomplete, ambiguous or mismatched release")
        except ValueError:
            pass
    for payload in (b"MZ", b"MZedit"):
        local.write_bytes(payload)
        try:
            installer.verify_file(local, asset)
            raise AssertionError("Accepted a truncated or changed installer")
        except ValueError:
            pass

# Verify Phase 8 release & acceptance tooling presence.
assert (windows / "Packaging/publish.ps1").is_file()
assert (windows / "Tests/phase8_acceptance.ps1").is_file()
assert (windows / "PHASE8_QA.md").is_file()

print(f"Packaging, signing hooks, installer manifest, update feed, and version {version} verified.")
