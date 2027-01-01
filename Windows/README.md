# GhostCut Windows 1.4.4

Each Windows milestone implements a subset of the Mac editor. See [the parity checklist](MAC_PARITY.md) for the Swift references, required comparisons and outstanding differences.

GhostCut targets Windows 11 x64.

**Updating from 0.2.x** — export any work still open in that version before closing it. That version kept edits in memory. For the first test in 0.7.5, use a copy of your project and its media directory. Auto-save is enabled by default and can update an opened project in place.

## Window and panel layout

The editor remembers the main window for each combination of displays. Drag the dividers around the preview to change the library width, inspector width and timeline height. These preferences and inspector section toggles are local to the editor and shared across project tabs. The full-screen viewer leaves the normal window size intact.

Release builds store these settings in `layout.ini` under the app data directory. Configure a separate development build with `-DGC_DEV_LAYOUT=ON` to use `layout-dev.ini`. Debug builds and executables named `GhostCutDev.exe` also use the development layout. Run `ctest -R window_layout --output-on-failure` for the drag and reopen test.

## Verify a locally built Windows installer

Upload a single `GhostCut-<version>-x64-Setup.exe` or `GhostCut-Dev-<version>-x64-Setup.exe` to the GitHub Release. Use a matching version tag such as `v1.4.0`. The workflow also accepts `win-v1.4.0`.

- Publishing a Release with the Windows asset attached triggers **Verify Windows installer**. Ordinary pushes do not start a run.
- If you attach or replace the installer after publication, open **Actions → Verify Windows installer → Run workflow** on `main`. Supply the tag and optionally the local SHA-256. From GitHub CLI, run `gh workflow run windows-dev.yml --ref main -f release_tag=v1.4.0 -f sha256=<local-digest>` with your actual values.
- The job downloads the asset by ID with read-only permissions. It checks file size, GitHub's SHA-256, any supplied local digest and the setup version. It installs in a custom folder, starts the installed app, repeats the installation over the same version and uninstalls it. It verifies file locks, project associations and preservation of user files and settings.
- No compiler, separate model downloads or release uploads are involved. Keep source regression tests, signing and testing upgrades from older versions in the local release process.

## Phase 7 · Acceptance testing

From an x64 Visual Studio developer PowerShell with Qt on PATH, install the Python dependencies listed under **Build and test**, then run `./Windows/Packaging/build.ps1`. This prepares the offline dependencies, builds the app and runs CTest. It stops after writing `build/windows-msvc/acceptance.xml`. Use `-Package` locally to also create the installer.

The Windows runtime check inspects the three executables and two ONNX Runtime libraries for x64 architecture and the build user's home path. It checks for the FP32 audio model, the two vision models and the visual labels. For a custom LLVM-MinGW cross build, pass `-ffile-prefix-map=<absolute repository root>=.` to the C and C++ compilers for both OpenCV and the app. With LLVM-MinGW and OpenCV 4.12, add `-include iterator` to the OpenCV C++ flags for `stereo_geom.cpp` so that `std::back_inserter` is declared. Run `redact_cv_build_paths` from `Windows/prepare_analysis.py` on the configured OpenCV binary directory before building the static libraries. Repeat after reconfiguring OpenCV. Run `python Windows/Tests/windows_runtime.py <build directory>` on the build host.

Use `-DGC_ACCEPTANCE=ON` for the same extra CMake checks in an existing build with a valid `SPEECH_FIXTURE`. This configuration requires the audio worker, the visual index assets and a speech sample. Run CTest with `--output-on-failure`. The UI tests simulate 100%, 125%, 150% and 200% scaling. The UHD test decodes a short 25 fps sequence after cutting at the onset of a flash and tone, then checks each frame of the proxy and exported video against the audio. Measure performance separately with real long recordings and a physical Windows display.

New MCP tools include `set_speed_ramp` with source times, `note_media` with local notes of up to 800 characters, `search_media` for file names, notes and cached transcripts, and `save_project` for the named target project. Notes are separate from the timeline and its undo history. To create a project file use File → Save in the editor. The full build also searches sampled visual tags.

### Media workflow in Dev 0.7.1

Use a disposable project for automated edits. Each connection should call `get_project` before making changes. Refresh after imports and after another client or the editor changes the project.

| Tools | Windows behavior |
| --- | --- |
| `import_media`, `download_media` | Import local files or folders. Downloading requires approval in GhostCut, a direct HTTPS link, a source page and licence text. The 100 MiB limit applies to the audio file. MP3, M4A and WAV files go in Downloaded Music with a source record. |
| `look_at_media`, `get_frame` | Inspect photos, up to 12 time-labelled video frames or a timeline preview PNG without seeking the player. |
| `analyze_media`, `auto_edit` | Estimate beats from up to five minutes of sound. Score visual samples by exposure, detail, color and motion. Auto edit replaces the timeline with a titled cut using one moment per visual source, optionally aligned to the first audio file. One undo restores the prior timeline. |
| `get_transcript`, `set_captions`, `set_title_style` | Read timed speech, caption linked audio, edit text by timeline time and change typography. Titles support outlines, shadows and tracking. |
| `export`, `export_status` | Write a new MP4 or WAV beside a named project or in Movies. Set `wait` to true to wait up to four minutes. Poll status for longer exports. |

One request runs at a time per bridge. Separate clients can work concurrently. Bound work follows the target document across tab changes. If the target revision changes during automatic editing or caption analysis, refresh before retrying. An import or export already running in the editor can continue independently. The tool names match the Mac build. Visual recognition, advanced effects, animation and some responses still differ.

### Project Agents

Use the people icon beside Magic to see the client and current tool for each project. Click a project name to view it. Stop blocks future agent writes to that project and cancels its cancellable agent jobs. Resume allows new requests. Completed edits remain in the project.

Use separate MCP connections and call `open_project` with an absolute local path or `bind_project` with an ID from `list_projects`. Read `get_project` before editing. Use `get_project_status` to check progress and `unbind_project` to release a project. Only `activate_project` explicitly brings a target tab forward. For shared connections, use `bind: false` when opening and supply `project_id` on each call. See the [multi-project guide](../docs/MCP-Workspace.md) for examples and draft restrictions.

## Phase 9 · Preview & compositing performance (`0.9.0`)

- **Parallel segmented proxy worker pool**: `Preview.cpp` now renders independent 8-second segments across `2–4` bounded parallel FFmpeg workers with per-worker `-threads` quotas, O(1) cache-hit skipping, safe concurrent identical-segment hash handling, and unified encoder fallback.
- **Stateless visual effect & static transform partitioning**: Static (non-animated) transforms and per-frame stateless visual effects (`grade`, `hueSaturation`, `levels`, `mask`, `greenScreen`, `dropShadow`) now partition cleanly into 8-second cached segments instead of forcing single-segment full-timeline renders.
- **Expanded zero-latency direct playback (`DirectPlan`)**: Single trimmed clips starting at frame 0, volume-attenuated (`≤ 0 dB`), and muted clips now play directly at 0ms latency through `MediaPlayer` + `AudioOutput` gain/mute and source-offset clock mapping.
- **Fast preview scaling, `FrameView` deduplication & GPU live preview**: Preview graphs use `:flags=fast_bilinear` (exports keep full bicubic/lanczos quality); `FrameView` skips redundant same-PTS `toImage()` copies; `CanvasTools.qml` adds 60fps live mask scrim dragging and GPU-only `MultiEffect` live basic grade preview (automatically bypassed on software RHI).

## Phase 8 · Release candidate engineering (`0.8.0`)

- Added `windows-appcast.xml`, `Windows/Packaging/update_appcast.py`, and `Windows/Packaging/publish.ps1` (counterpart to Mac `scripts/publish.sh`) with `<changes>` and `sparkle:sha256` support in `Updates.cpp`.
- Fixed Settings → General `Auto-save` switch alignment, documented local Authenticode signing, and added `Windows/Tests/phase8_acceptance.ps1` and `Windows/PHASE8_QA.md` for deferred physical Windows 11 hardware sign-off.

## Phase 7.9 · Updates, About, code-signing and packaging readiness

- Added `Updates.h` / `Updates.cpp` supporting Sparkle `appcast.xml` (Windows-filtered) and GitHub Releases JSON with strict HTTPS validation, SemVer comparison, persisted `lastCheck` and `autoCheckUpdates` (`workspace.json` + MCP `set_preferences.auto_check_updates`), and safe browser handoff without silent installer execution.
- Completed Settings with the **Updates** tab (`General`, `Shortcuts`, `Magic`, `Updates` matching Mac) and added **File → Check for Updates…** and **About GhostCut** (version and third-party license notices).
- Hardened `Windows/Packaging/build.ps1`, `Setup.nsi` and `Tests/installer.ps1` with optional Authenticode signing hooks (`GHOSTCUT_SIGN_PFX` / `GHOSTCUT_SIGN_THUMBPRINT` / `GHOSTCUT_SIGN_CMD`), SHA-256 output, `windows_runtime.py` gating, ARP info URLs, full vision/license verification, user-profile preservation checks, and the static `packaging_check` CTest.

## Phase 7.8 · Five AI client hardening & multi-agent integration

- Aligned Codex MCP config (`~/.codex/config.toml`) with Mac by writing `startup_timeout_sec = 30` and `tool_timeout_sec = 300` so long export, analysis, stabilization and separation tool calls do not time out.
- Hardened `MagicConfig.cpp` and `McpBridge.cpp` for real Windows configs and stdio streams: UTF-8 BOM stripping, `\r\n` preservation, safe same-token recovery when GhostCut Dev moves or upgrades its managed block (while still rejecting foreign conflicts, invalid JSON and NUL bytes), CRLF JSON-RPC framing, and transient named-pipe connect retries.
- Blocked a second concurrent session on the same client profile from hijacking an active private `magic_draft`, enhanced **Settings → Magic** with per-app guidance, Gemini **Show File**, and live active session indicators (strictly the 5 external clients; no `Local` tab or Gemini CLI), and expanded `magic` and `agents` tests to exercise all 5 clients concurrently over real `ghostcut-mcp` bridges.

## Phase 7.7 · Bidirectional Mac–Windows project interoperability

- Fixed dotted-key effect patching (`Typeset.cpp`) and normalized saved effect schemas (`Project.cpp`) so every Windows-authored `Hue/Saturation`, `ColorGrade`, `Levels`, `Mask`, `Green Screen`, `Drop Shadow` and `Equalizer` decodes cleanly in Mac Swift `Codable`.
- Normalized `/` and `\` path separators on both Mac and Windows when resolving `relativePath`, rebased `hiddenMedia` entries when linked folders move across machines, and added `lookRelativePath` relocation for external `.cube` LUTs.
- Expanded `swift_roundtrip` and `projects` tests to validate full bidirectional Mac → Windows → Mac → Windows round-trips including track ducking, Magic history, legacy `reversedFrom`, HDR, rich effects, relocated folders, `hiddenMedia` and `.cube` LUTs.

## Phase 7.6 · HDR preview, color grading and FCPXML parity

- HDR sequences now generate 10-bit Rec.2020 HLG HEVC previews (`yuv420p10le`, `arib-std-b67`, `bt2020`) with automatic fallback to SDR H.264 if 10-bit HEVC preview fails, and report `hdr_preview` / `color_space` in preview status.
- Color grading and tone mapping in `Grade.cpp` now match Mac `ClipEffects.swift` and `SourceColor.swift`: `Grade → Hue/Saturation → Levels` order, 33³ internal 3D LUT grid, up to 256³ external `.cube` LUTs, 15°–45° hue range blending (preserving neutral greys), and Mac's HLG/PQ-to-SDR highlight roll-off curve.
- Both SDR (`bt709`) and HDR (`bt2020` / `arib-std-b67`) exports now emit explicit color primaries, transfer, matrix and range signaling across CPU and GPU encoders.
- FCPXML 1.10 export now matches Mac `FCPXMLExporter.swift`: primary V1 `<spine>`, merged linked V+A `<asset-clip>`, connected V2+/audio lanes with segment-local offsets, `<transition>` elements, per-asset `<format>` declarations, title `fontColor`, muted `-96dB`, and reduced rational times alongside piecewise-linear speed-ramp `<timeMap>`.

## Phase 7.5 · Editor parity and Mac compatibility

- All 51 Mac keyboard shortcuts are now wired on Windows, including `Add Dissolve` (`Ctrl+D`), `Freeze Frame` (`Alt+F`), `Reverse` (`Alt+R`), `Copy Grade` (`Ctrl+Shift+C`) and `Paste Grade` (`Ctrl+Shift+V`).
- Added Mac-aligned **Clip**, **Mark** and **View** menus, **Even Out Audio Levels**, **Clear All Markers**, multi-track **Close All Gaps**, and the **Magic** tab in Settings (for the five external AI apps).
- Legacy Mac `reversedFrom` clips now open editable (no longer forcing protected mode), round-trip cleanly across Mac and Windows, and restore their original source when un-reversed. Explicit `null` fields, object-form `captionFixes`, and stale `duckUnder` references also open without triggering protected mode.
- MCP `set_shortcut` supports `{"action":"all","shortcut":"default"}` to restore all shortcuts at once; `selection_action` adds `add_dissolve` and `even_out_levels`; `track_action` supports `track: "all"` for `close_all_gaps`.

## Phase 7.4 · Preview and long sequences

A single full-length SDR video matching the sequence clock can play directly with its original soundtrack. The viewer applies animated framing and stabilization to the displayed source frame. The native player can fall back to the proxy on a media error. While a multi-clip proxy builds, paused scrubbing can show up to four simple layers. Projects with captions, transitions or color effects may need to wait for the composite.

The editor still renders a background proxy for frame requests and draft review. On Windows the proxy tries H.264 NVENC, QSV, AMF and finally libx264. Hardware encoding and the Qt scene graph are independent. FFmpeg filter processing still runs on the CPU. A change cancels obsolete work asynchronously. For eligible sequences the editor reuses matching segments across edits and undo, then joins them with a single audio encode. Each tab retains up to 512 MiB of recent proxy data after publication, excluding its current preview. Active renders need additional space.

Large or reversed MP4 exports can use full-resolution FFV1 and PCM intermediate files. Keep free space on the temporary drive for the whole sequence, even for a short range export. The final encode applies the requested crop, range and loudness settings. Originals and project files do not contain the cache. Captions, ducking and effects spanning cuts can require longer segments or a single render.

Run `ctest --test-dir build/windows/native -R '^preview$' --output-on-failure` in the native test build. On Windows also test playback and a failed hardware encoder with the real driver. Check `get_editor_view` for the active preview path. Compare a source, a trimmed cut and a stabilized shot against exported frames.

## Phase 7.3 · Media search

Enter a file name or an English or Chinese visual tag such as `forest`, `水果` or `人脸` in Media. Visual matches appear as the editor indexes the current folder in the background. The editor samples one frame per photo and up to 12 frames per video. Short events may be missed. Face detection only indicates presence. Document tags are estimates and do not transcribe text.

The build step prepares a quantized CLIP image encoder, YuNet and a fixed bilingual label vocabulary. The text encoder runs during preparation only. The app stores sampled tags and times in its local cache, separate from project files. Search and analysis do not download models at runtime.

MCP `analyze_media` exposes `visual.samples`. Call `search_media` with `shows` for visual matches in source seconds. Each call indexes up to 24 new files. If `unindexed` decreases, repeat for more results. `unavailable` counts missing or unreadable visual media. For `auto_edit`, an optional `prompt` accepts common English and Chinese editing terms, including length, shot count, pace, frame, a named look, and quoted subjects or titles. The parser uses fixed rules. A cut can replace the timeline, so start a draft first. For example, try `2秒 2个镜头 竖屏 无配乐 不要标题`. A request for only a look or frame adjusts an existing cut in place. The available footage and matching samples limit the duration and shot count.

## Magic and MCP

1. Build `GhostCut.exe` with `ghostcut-mcp.exe` beside it. Open **Magic** beside Export. Each of the five client profiles has a separate local endpoint. Only connect trusted clients. Outside drafts, connected clients can open and edit local projects, including background tabs. A client may send project information to its model provider.
2. **Connect** enables a profile and adds a GhostCut entry to the selected client's settings. For Gemini, GhostCut creates `GhostCut.json` for manual import in a compatible client. Use **Show File** to locate it. For automatic configuration the original file is backed up once before the first change. A conflicting entry is left untouched. **Manual setup** enables the local endpoint and lets you save a separate file. Refresh or restart the client after changes.
3. For **Claude** and **ChatGPT**, sign in using Claude Code or Codex on the PC. Choose the installed runner if necessary. Pick a model and effort or use the client defaults. **Make it** runs the request through a temporary draft bridge. The Windows panel lists five clients. Old preferences pointing to the removed Local tab fall back to Claude.
4. **Gemini**, **Antigravity** and **DeepSeek Harness** have an **Open** button. Select an installed application or Start menu shortcut if detection fails. Opening without a request launches the client. Type a request and choose **Start draft** to route that profile's tools to a draft. Check the MCP connection indicator and use **Copy request** or **Reopen** to retry. Antigravity tries its registered prompt link unless you explicitly selected an executable. Otherwise paste the copied request in the client, review it and send. Opening a client does not prove it supports or has connected to the local MCP server.
5. Use `@selected`, `@playhead`, `@range` or a media name. Return submits and Shift+Return inserts a newline. Like Mac, each project stores the last 20 distinct nonempty requests in its project file. Do not include secrets in requests. Clipboard handoff places the request and editing context on the system clipboard.
6. Return to **Magic** and choose **Review draft** when the client finishes, unless the agent already requested review. Play or scrub the preview. **Discard** leaves the original timeline alone. **Apply** commits the entire draft in one undo step. Switching projects or changing the original timeline invalidates pending work. One draft can run at a time. Other profiles remain connected to the live project.
7. **Manage connection → Disconnect** revokes the profile's endpoint and removes an automatically installed entry only when it still matches. Manually imported files and changed entries may need removal in the client.

The complete build advertises 71 tools via `tools/list`. The Mac-compatible tools include animated transforms, visual effects, audio EQ, force reanalysis and recent export history. Slim builds expose the visual and EQ branches of `set_effects`. See the [editor command mapping](MCP_COVERAGE.md) for the additional 15 tools and parameter names. Inspect the advertised schemas before calling. Times use seconds, tracks use V1/A1 names and IDs come from the current project. Audio separation accepts `voice_isolation.mode` values `voice`, `background` and `original`. Video stabilization accepts Translation, Similarity and Perspective. The transcript tool uses cached words when available and can run local speech recognition.

See [the remaining parity work](MAC_PARITY.md). These tests use real local bridge processes with temporary profiles. Third-party client compatibility and Windows runtime behavior still require verification.

## Phase 5 · Stabilization and Audio Separation

- Select video and open **Stabilization**. Choose Translation, Similarity or Perspective and click **Stabilize**. The inspector shows analysis progress and cancellation. Multiple selected clips are processed in sequence. Camera Lock, Zoom, Optimize path (L1), Cropping Ratio, Smooth, Strength and strength keys reuse the motion data. Toggle the zoom indicator to compare, or click Reset to remove the effect.
- Trimming a stabilized clip offers to reanalyze its new range. Shortening within an existing analysis can keep the original result. Extending beyond the analysis pauses stabilization until reanalysis. Project files store the samples and raw motion. The local motion cache is limited to 512 MiB.
- Select audio or linked video, then use **Audio Separation** in the inspector or clip context menu. **Keep Voice Only** retains speech. **Keep Background Only** retains music and ambience. **Restore Original Audio** removes the effect. Both outputs are cached together at 48 kHz FP32, about 46 MB per processed minute. The editor includes crossfade handles and up to 250 ms of context on each side. Audio export waits for pending separation. Playback can use the original audio while processing.
- Processing is local. The Windows editor uses OpenCV for tracking and FFmpeg on the CPU for rendering. Preview and export share the same trajectory. Variable frame rates, rotation metadata, long clips and HDR require further hardware checks. The two platforms can differ in sampling and interpolation.

## Phase 4.2–4.5 · Timing, effects and delivery

1. Select a clip. Use **Playback → Speed**, **Reverse** or **Ramp**. Drag the four points or edit the end speeds. Right-click footage at the playhead for a two-second freeze frame. Split a half-speed clip on an odd frame, save and reopen to check that both linked tracks keep the fractional source position.
2. At a shared video edit, choose **Transition Out** or expand **Transitions** in the inspector. Try Cross Dissolve, Dip to Black and Wipe. Check the cut and the sequence length when a transition needs extra handles. Undo reverses the edit.
3. Click **+** beside the clip name for Color, Hue/Saturation, Levels, Mask, Green Screen, Drop Shadow or Equalizer. Drag the mask in the viewer. Color supports eight looks and local .cube files. Keep those files accessible when moving a project. Use **⋮** beside a section to copy, paste, reset or remove that effect. The top **⋮** manages the selection. Copy Grade, Copy Properties and individual effects have separate clipboards. Select audio to adjust ducking for the entire track.
4. Choose **Export** (Ctrl+E). Check the range, resolution, crop position, codec, quality, encoding and loudness. MP4 supports H.264 and HEVC. HDR sequences use 10-bit HEVC with Rec. 2020 HLG signaling. WAV uses 48 kHz 24-bit PCM. Enable **Settings → General → Export → FCPXML timeline** to add FCPXML 1.10 to the format menu.
5. Automatic encoding on Windows tries NVIDIA NVENC, Intel QSV and AMD AMF before software encoding. Choose CPU for a reproducible baseline. FFmpeg composites on the CPU and the proxy preview is SDR. FCPXML references source media and approximates speed ramps with linear segments. Use MP4 to carry rendered effects. Validate XML imports, hardware encoders and HDR appearance on the target machines.

## Phase 4.1 · Text and captions

1. Pause at the insertion point and choose **Edit → Add Text** (Ctrl+Alt+T). Ctrl+T already opens a project tab. Edit the five-second title in the inspector, use the font search, weight, size, tracking, color, outline and shadow controls, and drag the title in the viewer. Trim the title on the timeline.
2. Select a linked video with sound or an audio clip. Right-click and choose **Add Captions**. The Edit menu also offers caption actions, including cancellation. The first analysis runs on each entire source file so trimming or reusing the file does not require another transcription. The visible text follows the trimmed audio. Start with a short local recording.
3. Select a caption block and edit its text. Ctrl+Enter or leaving the field applies the correction to the same source timestamps across the project. Corrections that change the word count are timed as one phrase. Select the Captions header to style the whole track. Try word highlighting, reveal, alignment, font and position. Use the eye to hide captions before export, or × to remove the track.
4. Save a copy and compare the preview with an MP4 export. Visible captions are burned into the picture. The project stores styles and corrections. Automatic transcripts are local JSON files under the Qt application cache directory in speech-base-v1. Removing that cache or relocating a source can trigger another analysis. The OS user profile may retain the transcripts after uninstall.

The installer includes whisper.cpp 1.7.6 and multilingual Whisper Base Q5_1 (about 57 MiB of weights). Recognition is local with automatic language detection. The Mac speech engine and Windows model can produce different wording, timing and line breaks. A correction keyed to a source timestamp may need rechecking after moving between systems. Missing fonts fall back to installed fonts. Rendering many highlighted words can increase preview latency, memory and temporary storage use.

## Phase 4 first build · Transform

1. Select a video or still on the timeline. Place the playhead inside it and pause. The cyan outline shows the picture bounds, including outside the canvas. Reduce the viewer zoom to inspect oversized layers. The canvas clips the rendered image.
2. Expand Transform in the inspector. Set Scale from 5% to 1000% or enter X and Y in sequence pixels. The values describe framing when zoomed in, so the direction reverses above 100% as in the Mac inspector. Drag in the viewer to reposition a single visible selection. One drag makes one undo step.
3. Use a diamond to animate Scale, X or Y. Choose In, In/Out or Out. Drag a dot horizontally to change timing or vertically to change its value. Set From numerically, and switch between Smooth and Linear. The reset arrow clears all three channels. Copy Properties includes these moves and maps their timings to the target duration.
4. Save, reopen and export a short MP4. The Mac document keys are scale, x, y, zoom, xMove and yMove. Unknown transform fields trigger protected mode.

Playback and export use the same FFmpeg graph. Interactive dragging uses individual paused layers while the composite rebuilds. Differences in decoding, scaling or color are possible during manipulation. The transform runs on the fitted raster, so heavy zoom can lose detail.

## Phase 3.1 timeline and sequence

- Import a video into a new project. If its dimensions or standard frame rate differ, choose Match or Keep Current. Right-click a video later for Match Sequence to Clip. Deselect clips to choose from the Mac frame rates or enter a custom rate from 1 to 240 fps. Retime preserves shared cut points to the nearest frame. The editor rejects rates that would erase a clip, merge markers or collapse a marked range.
- Drag a scrollbar grip to zoom horizontally or change track height. Drag its center to scroll. Ctrl+wheel and pinch zoom the timeline. Double-click V1 or A1 to name a track. Right-click a track header for naming and track actions. Right-click a gap to close it or close all gaps on that track.
- Use Edit or keyboard shortcuts to copy and paste linked clips across project tabs. Pasting references media on disk. Copy Properties and Paste Properties currently cover transforms, volume and linear fades within the same tab.
- Set In and Out using I and O. Drag their ends on the ruler. Turn on Loop to repeat the marked region. Export defaults to In to out when a range is present, with Whole timeline available in the Export panel.

## Phase 3 project workflow

- Use File → Open or Ctrl+O for .ghostcut, .room and .cutplay. You can also drag a project into the editor. Setup registers GhostCut Dev under Open With for these extensions without setting a new default. Opening a project already in a tab focuses that tab.
- Ctrl+N or Ctrl+T makes a tab next to the current one. Ctrl+W closes a tab. Right-click a tab to close the others. Each tab has its own selection, playback position and undo history. Ctrl+S saves. Ctrl+Shift+S creates a .ghostcut project. Project files reference the original media.
- To move between Mac and Windows, copy the project and media together, preserving relative paths. For missing media, use Locate. Selecting one file can restore others with matching names from the same directory. Locate an entire missing linked folder from the prompt. Use File → Import Folder for a new folder. Right-click to reload or remove it. Removing a library item leaves the original file on disk.
- Open Settings with Ctrl+, to change keyboard shortcuts, theme, media layout, time display and auto-save. Shortcut overrides apply to available commands. Ctrl replaces Command. Settings, recent projects and per-tab recovery files are in the user's local application data folder. The uninstaller leaves them in place.
- After about two seconds without edits, auto-save writes a named project atomically. Untitled changes go to a recovery copy. With auto-save off, changes go to the recovery copy until Save. On restart the app restores the workspace. If an external change is detected, save to a different name.
- Projects containing unrecognized transform fields or transition types, unsupported motion data or a Mac reverse-source record use a protected timeline. The preview can omit layers or effects. You can inspect the timeline, locate media and save a copy retaining the original clip data. Use Mac for editing and exporting these projects. The Dev build rejects unsupported document versions and overlapping clips on the same track.

## Install and uninstall

The English and Simplified Chinese wizard lets you choose a new or empty folder writable by your account. The default is `%LOCALAPPDATA%\Programs\GhostCut`. The finish page offers a desktop shortcut and launch. The Start menu shortcut is installed automatically.

Exit the editor and finish any exports before updating or removing it. Run setup again to update in place. To move the installation, uninstall first via Settings → Apps → Installed apps → GhostCut → Uninstall, then choose the new folder during setup. The first 0.2 installer also has an Uninstall.exe in the default directory. Uninstallation removes the packaged files and registered shortcuts. Other files and non-empty folders remain.

On a clean disposable Windows test machine, run `Windows/Tests/installer.ps1 -Installer path-to-setup.exe` from PowerShell 7 to check silent installation in a Unicode path, refusal of occupied destinations, file locking, upgrade, registration, and removal.

## Test a short edit

1. Press Ctrl+I or drop local media into the library. Hover to preview. Select a video and scrub the source without moving the sequence playhead.
2. Double-click a tile to add at the playhead on available tracks. The timeline starts with V1/V2 and A1/A2. Drag onto a compatible track for explicit placement. Watch for the insertion preview before releasing.
3. Drag the middle to move or an edge to trim. Ctrl or Shift enables multiple selection. Right-click to group, ungroup or detach audio. Try Sticky on adjacent edges, or lock a track to protect it.
4. Click or drag the time ruler to seek. Clicking the marker row leaves the playhead in place. Double-click a flag to edit or delete it. The timeline defaults to Skim off. Fit in the viewer resets magnification to 100%.
5. Deselect clips to set the sequence dimensions. Select a clip to edit available volume and fade controls. Export (Ctrl+E) to a new MP4 filename. Verify the result before closing. Existing files are never replaced.

| Action | Shortcut |
| --- | --- |
| Play or pause / step / jump to edit | Space / Left or Right / Up or Down |
| Select / blade | V or A / C |
| Split at playhead | Ctrl+K |
| Delete / ripple delete | Delete / Shift+Delete |
| Cut / copy / paste | Ctrl+X / Ctrl+C / Ctrl+V |
| Duplicate / reveal in media | Ctrl+Shift+D / Shift+F |
| Copy / paste properties | Ctrl+Alt+C / Ctrl+Alt+V |
| Ripple trim start / end to playhead | Q / W |
| Set in / set out / clear both | I / O / Shift+X |
| Add or edit marker | M |
| Snap / Sticky / Skim / audio scrubbing | S / R / K / Shift+S |
| Group / ungroup / detach audio | Ctrl+G / Ctrl+Shift+G / Ctrl+Shift+L |
| Undo / redo | Ctrl+Z / Ctrl+Shift+Z |
| Zoom timeline / fit timeline | = or - / Shift+Z |
| Loop / full screen | L / F |

## Scope

New projects default to 30 fps SDR. Loaded projects use the stored frame rate. Frame dimensions come from the Mac preset groups or custom even dimensions from 16 to 8192. FFmpeg renders exports from the source media independently of the preview cache. The filmstrip samples up to 16 frames. Loud tracks can clip when mixed. Preview generation time and temporary disk use grow with sequence length. Dense overlapping inputs and long paths can still exceed Windows command length limits. Reverse playback with effects may require substantial memory.

## Build and test

For local development use an x64 Visual Studio 2022 developer PowerShell with Qt 6.8.3 MSVC x64 (Quick, Quick Controls, Multimedia, Network, Test), Python 3.12, Ninja and CMake. Use the Qt SDK prefix for CMAKE_PREFIX_PATH. Set FFMPEG_BIN to a folder with FFmpeg and ffprobe. Build dependencies are fetched and verified by the preparation script. The BandIt export can also be reused by placing the portable BandIt-v2.onnx under build/separation before running the script.

```powershell
python -m pip install torch==2.15.0 onnx==1.23.2 onnxruntime==1.32.0 numpy==2.5.5
python Windows/prepare_analysis.py
python Windows/prepare_vision.py
cmake -G Ninja -S Windows -B build/windows-dev -DCMAKE_BUILD_TYPE=Release
cmake --build build/windows-dev --parallel 4
Copy-Item "$env:FFMPEG_BIN/ffmpeg.exe","$env:FFMPEG_BIN/ffprobe.exe" build/windows-dev
ctest --test-dir build/windows-dev --output-on-failure
```

The audio worker requires the ONNX Runtime SDK, dr_wav.h and the matching model. See [audio build notes](../scripts/separation/README.md). If using an external OpenCV 4 build, set OpenCV_DIR and use --audio-only. For native Qt tests on Apple Silicon first run scripts/build-opencv.sh and scripts/separation/build-mac.sh.

For a local Qt build, place whisper-cli and speech.bin beside the test binaries and pass -DSPEECH_FIXTURE=/path/to/whisper.cpp-1.7.6/samples/jfk.wav to CMake to exercise real recognition. Without a sample the speech-dependent portions are skipped.

The core tests need only CMake and a C++20 compiler.

```sh
cmake -S Windows -B build/windows-core -DCORE_ONLY=ON
cmake --build build/windows-core
ctest --test-dir build/windows-core --output-on-failure
```

For native macOS development omit CORE_ONLY, set CMAKE_PREFIX_PATH to the Qt SDK and put FFmpeg and ffprobe on PATH. This separate Qt app does not change the Swift application. The private Mac-built Windows prototype uses the Qt LLVM-MinGW x64 kit with the matching Mac Qt host tools. A native Windows build and hardware checks are still required before release.
