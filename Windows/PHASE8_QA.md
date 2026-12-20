# GhostCut Windows Phase 8 · Windows 11 Real-Machine Acceptance & RC Sign-Off

Phase 7 (`Dev 0.7.10`) completed all cross-platform engineering, 51/51 Mac shortcut & menu parity, 10-bit HLG preview & color math, FCPXML 1.10, bidirectional Mac ↔ Windows project round-trip, 5 external AI client hardening, auto-update checker, About dialog, and code-signing/packaging readiness (**20/20 automated CTest**). Phase 8 (`0.8.0`) adds automated update-feed generation (`update_appcast.py`), explicit release publishing (`publish.ps1`), CI Authenticode signing secrets + `.sha256` artifact output, and this real-machine acceptance harness.

Phase 8 validates GhostCut on **physical Windows 11 x64 hardware** before cutting a public Release Candidate (`0.8.0-rc1` / `1.0.0`).

---

## 1. Automated Windows 11 Hardware Harness

Run on a physical Windows 11 x64 machine (PowerShell 7):

```powershell
# Against an installed GhostCut Dev directory:
./Windows/Tests/phase8_acceptance.ps1 -AppDir "$env:LOCALAPPDATA\Programs\GhostCut Dev"

# Or against a local MSVC build output directory:
./Windows/Tests/phase8_acceptance.ps1 -AppDir ".\build\windows-msvc\obj"

# On a clean disposable Windows 11 test machine, include installer/upgrade/uninstall tests:
./Windows/Tests/phase8_acceptance.ps1 -AppDir "$env:LOCALAPPDATA\Programs\GhostCut Dev" `
    -RunInstallerTest -Installer ".\build\windows-msvc\GhostCut-Dev-0.8.0-x64-Setup.exe"
```

Attach the generated `phase8-output/phase8-report.md`, `phase8-output/phase8-report.json`, and `phase8-output/screenshots/*.png` to the release sign-off record.

---

## 2. Six Real-Machine Acceptance Gates

### Gate A · GPU Drivers, 4K & 10-bit HLG HDR Display
- [ ] Run `phase8_acceptance.ps1` on at least one NVIDIA (NVENC), Intel (QSV), and/or AMD (AMF) Windows 11 PC.
- [ ] Verify H.264 SDR (`bt709`) and 10-bit HEVC HLG (`bt2020` / `arib-std-b67`) hardware encoding and automatic CPU fallback when hardware encoder fails.
- [ ] On a Windows 11 HDR-enabled display, compare 10-bit HLG preview & exported MP4 brightness/color against Mac GhostCut on the same footage.
- [ ] Scrub and export a ≥ 5-minute 4K multi-clip sequence (with reverse, transitions, titles, stabilization & audio separation); confirm peak RAM, temp disk cleanup, and zero audio/video drift.

### Gate B · Multi-DPI Display, Windows IME & Touchpad Parity
- [ ] Inspect `smoke-1.png`, `smoke-1_25.png`, `smoke-1_5.png`, and `smoke-2.png` on real Windows 11 displays (100% / 125% / 150% / 200% scaling): no clipped labels, misaligned icons, or blurry glyphs.
- [ ] Verify Chinese Pinyin IME composition candidate window inside Title & Caption text fields (cursor stays accurate; Enter commits composition without triggering playback).
- [ ] Verify precision touchpad pinch-to-zoom, horizontal scroll, and `Ctrl+Wheel` zoom anchor on the timeline.
- [ ] Compare side-by-side screenshots against Mac GhostCut for Empty, Library, Timeline, Inspector, Settings (all 4 tabs), Magic, Export, and About windows.

### Gate C · Five Real External AI Clients (Windows 11)
- [ ] **Claude** (Claude Desktop + Claude Code CLI): Connect, verify `claude_desktop_config.json` backup + live MCP tools, run a Magic draft (`Make it`), preview, Apply, and Undo.
- [ ] **ChatGPT** (Codex `~/.codex/config.toml`): Connect, verify `startup_timeout_sec = 30` & `tool_timeout_sec = 300`, run a Magic draft, preview, Apply, and Undo.
- [ ] **Gemini**: Connect, click **Show File** (`GhostCut-Dev.json`), import in Gemini Local MCP, edit draft, review, and Apply.
- [ ] **Antigravity**: Connect (`~/.gemini/config/mcp_config.json`), verify `antigravity://open?prompt=...` deep link or manual launch, run draft & review.
- [ ] **DeepSeek Harness**: Connect (`~/.dsh/profiles/desktop/cordis.patch.yml`), restart client, verify cursor attribution, draft isolation, and clean Disconnect.
- [ ] Confirm Windows **Magic** & **Settings → Magic** show strictly the 5 external clients (no Windows `Local` tab, no Gemini CLI).

### Gate D · Bidirectional Mac App ↔ Windows 11 & NLE Interchange
- [ ] Open a complex Mac GhostCut project (linked V+A, `reversedFrom`, HDR, `Hue/Saturation`, `Levels`, `Mask`, `Drop Shadow`, `Equalizer`, `duckUnder`, `magicHistory`, external `.cube` LUT, hidden media) on Windows 11: verify it opens **editable** (not protected mode), edits cleanly, saves, and reopens cleanly in Mac GhostCut.
- [ ] Relocate the project + media + `.cube` LUT folder across drives / OSes and verify automatic relative-path relink without resurrecting `hiddenMedia`.
- [ ] Export `.fcpxml` from Windows 11 (normal + speed ramp + linked V+A + transitions + title) and import into **Final Cut Pro** and **DaVinci Resolve** with zero structural errors or double audio.

### Gate E · Signed Installer, File Associations, Upgrade & Uninstall
- [ ] Build signed installer with Authenticode cert (`GHOSTCUT_SIGN_PFX` / `GHOSTCUT_SIGN_THUMBPRINT` / `GHOSTCUT_SIGN_CMD`) via `./Windows/Packaging/build.ps1 -Package` (outputs `GhostCut-Dev-<version>-x64-Setup.exe` and `.sha256`).
- [ ] Optional GitHub Actions signing: add secrets `WINDOWS_SIGN_PFX_BASE64`, `WINDOWS_SIGN_PASSWORD`, `WINDOWS_TIMESTAMP_URL` and decode the PFX to `$env:RUNNER_TEMP\ghostcut-codesign.pfx` in `.github/workflows/windows-dev.yml` (with an `if: always()` cleanup step) before invoking `build.ps1 -Package`.
- [ ] Verify SmartScreen / Authenticode signature on `GhostCutDev.exe`, `ghostcut-mcp.exe`, `gc-separate.exe`, and `GhostCut-Dev-<version>-x64-Setup.exe`.
- [ ] Run `./Windows/Tests/installer.ps1 -Installer <Setup.exe>` on a clean Windows 11 machine (Unicode path, occupied-folder guard, file-in-use guard, upgrade preserving custom path & user data, clean uninstall).
- [ ] Double-click `.ghostcut`, `.room`, and `.cutplay` via Explorer **Open With → GhostCut Dev** while GhostCut is closed and while already running (focuses existing tab strip).

### Gate F · Updates & Release Candidate Publish
- [ ] Open **Settings → Updates** and **File → Check for Updates…** on Windows 11; confirm live HTTPS check against `windows-appcast.xml` reports up-to-date cleanly.
- [ ] Test an update-available feed pointing to a newer signed Release Candidate installer and verify **Download …** opens the validated HTTPS link in the browser.
- [ ] When all gates pass, bump `Windows/CMakeLists.txt` to the release version, publish the signed installer + `.sha256` on GitHub Releases, and add the Windows `<item>` (`sparkle:os="windows"`) to `windows-appcast.xml`.
