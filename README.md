<p align="center"><img src="docs/icon.png" width="128" alt="GhostCut icon"></p>

# GhostCut

Edit video by asking. Fast and powerful video editing for Mac, with a Windows 11 version. Free, open source, and always yours.

GhostCut has the pro editing tools you need: stabilization, voice and background separation, captions, color grading, speed ramps, transitions, audio mixing, loudness targets and exports in any shape. On the Mac it plays 4K in realtime, with no proxies or buffering. Connect the AI app you already use, say what you want, and watch it edit your timeline.

Because it's open source, you can download the Xcode project and add, remove, or modify any feature to fit your workflow.

[![GhostCut demo: connecting an AI app, importing clips, asking for a travel video, and Claude building the timeline](docs/demo-preview.webp)](docs/demo.mp4)

**[▶ Watch the full demo with sound](docs/demo.mp4)** (1 minute). It covers connecting an AI app, importing, asking for a cut, stabilization off and on, and separating a voice from its background.

<sub>The preview is silent and plays at double speed. Some steps in the demo are shortened or slowed down. Shaky clips: test videos from the [GaVS project](https://sinoyou.github.io/gavs), trimmed and stabilized. Ranger: "Lava Safe Tips", National Park Service, trimmed, sound separated.</sub>

## What's new in 1.4.0

- **AI Smart Stabilization**: a connected AI looks at your shot and its motion, then picks the settings. Choose Light, Balanced or Strong.
- **Steadier manual stabilization**: better handling of burned-in captions and logos, and of shots where the camera moves forward.
- **Audio Separation in the clip menu**: right-click a sound clip to keep just the voice or just the background.
- **Update checks at every launch**, on Mac and Windows.
- **GhostCut for Windows** now shares the Mac version number.

## Installation

Download the latest release from [GitHub Releases](https://github.com/freesuton/GhostCut/releases/latest).

- **Mac**: open the DMG and drag GhostCut to Applications. The app takes about 220 MB, most of it the offline audio separation model.
- **Windows 11 (x64)**: run `GhostCut-<version>-x64-Setup.exe`, or unzip `GhostCut-<version>-win-x64.zip` to use it without installing. The Windows version has most of the Mac editor's features, but not all. See the [Windows notes](Windows/README.md) for the differences.

GhostCut checks for updates each time it opens. To check yourself, choose **GhostCut › Check for Updates…** on Mac or **File › Check for Updates…** on Windows.

## Features

This list describes the Mac app.

### Editing
- Sharp from edit to export in 4K, in realtime: no lag, buffering, or proxies
- Opens any format: iPhone, Canon, Sony, Nikon and Fuji footage, and files macOS can't open itself (MXF, MKV, WebM…)
- Markers and in/out points, to mark the moments that matter and work on or export just part of your edit
- Split, ripple delete, close gaps, detach audio, duplicate, freeze frame and reverse
- Text and solids, on as many video and audio tracks as you need
- Captions made from what's said, with word highlighting, word-by-word reveal and your own style
- Masks, green screen and drop shadows
- Transparent video overlays (ProRes 4444 and HEVC with alpha) in playback, scrubbing and export
- Editable keyboard shortcuts

### Stabilization
- **AI Smart**: pick Light, Balanced or Strong, and a connected AI looks at frames from the shot and tunes the settings for you. Several clips get the same zoom, so cuts between them match.
- **Manual**: choose Translation, Similarity or Perspective, then adjust smoothness, strength and cropping. Camera Lock holds the frame still, and strength keys change the effect during a shot.
- Motion tracking runs on your Mac. See the [stabilization guide](docs/Stabilization.md).

### Color
- Color grading: load your own LUTs or pick a look, then fine-tune exposure, contrast, white balance and saturation
- Color wheels for shadows, midtones and highlights, plus Hue/Saturation and Levels
- Copy a grade from one clip and paste it onto others

### Speed and transitions
- Speed ramps: slow down part of a clip, then ease back to normal speed
- Dissolve, dip to black or wipe between clips
- Fade picture and sound in and out, with a choice of curves

### Audio
- Cut to the beat: cuts land on the beat of your music automatically
- Solo, mute and set levels per track, with meters and waveforms
- Even out audio levels across clips
- Equalizer on any sound clip: presets like Clearer Voice and Background Music, or set Bass, Mid and Treble yourself
- [Audio Separation](scripts/separation/README.md) offers **Keep Voice Only**, **Keep Background Only** and **Restore Original Audio**. The bundled offline BandIt v2 model processes the selected source range and caches both outputs together.
- Classic Voice Isolation keeps the voice and reduces background noise.

### Export
- Loudness targets: export at the right level for YouTube, podcasts or broadcast (-14 LUFS and others), no audio know-how needed
- Export any shape: turn one edit into vertical, square or portrait, and choose what stays in frame
- MP4 video, WAV audio, and 10-bit HDR (HLG) for HDR projects
- FCPXML timelines for other editors, once turned on in Settings › General

### Find any moment
- Search for what's in a clip: people, places and things (beach, car, night, laughing, dog…)
- Every clip is transcribed, so you can search what was said

### Magic
Say what you want, and watch it get cut. Type a request like *"Make an intro montage from the best moments. Cut to the beat. Slow-mo on @birthday-party when cake is thrown"* and pick who does the work:

- **Claude** — uses your Claude plan, through the Claude app
- **ChatGPT** — uses your ChatGPT plan, through ChatGPT or Codex
- **Local** — runs entirely on your Mac with Apple's on-device model, with nothing sent anywhere

Mention a clip with `@` or point at the playhead with `@playhead`. Every Magic edit can be undone.

### Works with AI agents
- Claude, ChatGPT and Claude Code can edit an open project directly over MCP, with their own cursor on the timeline. Connect them in Settings › Magic; no API keys needed.
- Using a different app that supports MCP? Under **Connect another AI app**, choose **Copy Prompt** and paste it into that app.
- In **Settings › Magic › AI apps**, choose **Connect** to use a local MCP client. Sign in and send editing requests in that client. GhostCut stores no model API key. The Magic popover also lets you connect Gemini, Antigravity and DeepSeek, write a request and review it in the client before sending. Antigravity desktop can prefill the request. For other clients, paste the copied request in a new chat. These clients edit the open timeline over MCP. Claude and ChatGPT still run Magic on a draft.
  - **[Gemini for Mac](https://gemini.google/desktop/)** opens a setup flow. GhostCut reveals a file in Finder. In Gemini, choose **Custom Apps › Local MCP › Import JSON Config**, select `GhostCut.json` and allow network access so the bridge can reach the editor on localhost. Use Task mode or mention GhostCut. GhostCut confirms the connection on the first handshake. To remove the imported app completely, also remove it in Gemini.
  - **[Antigravity](https://antigravity.google/docs/mcp/)** uses the shared app, IDE and CLI profile in `~/.gemini/config/mcp_config.json`.
  - **[DeepSeek Harness](https://www.deepseek.com/en/download/)** uses a separate [MCP server row](https://github.com/deepseek-ai/deepseek-harness/blob/master/packages/mcp/mcp-manager/README.md) in the desktop profile at `~/.dsh/profiles/desktop/cordis.patch.yml`. Start Harness once before connecting.
- Refresh the client's MCP tools or open a new session. Try “Use GhostCut to tell me the current project's duration.” The Dev build registers as `ghostcut-dev` and the release as `ghostcut`. Choose the intended server if both are connected.

## Requirements

- macOS 14 or later on a Mac with Apple silicon, or Windows 11 x64
- Magic's Local option needs Apple Intelligence (macOS 26 or later)
- Magic's Claude and ChatGPT options need the Claude app, or ChatGPT / Codex, signed in to your plan
- AI Smart Stabilization needs a connected AI app. Manual stabilization doesn't.
- Xcode 26 or later (to build the Mac app from source)

## Building

These steps build the Mac app. For Windows, see [Windows/README.md](Windows/README.md).

Run `./scripts/build-opencv.sh` once before opening Xcode. This downloads and verifies
OpenCV 4.12.0 (Apache-2.0), then builds static core, imgproc, video, calib3d, features2d and flann libraries
under `build/cv/install` for video stabilization. It uses CMake and Ninja, or
installs them into a local Python 3 virtual environment. Repeat after deleting `build/cv`.

Build the offline FP32 audio assets on Apple Silicon with Python 3.12 and `./scripts/separation/build-mac.sh`. Repeat after deleting `build/separation`. The [model and third-party notices](scripts/separation/NOTICE.txt) cover the bundled audio components.

Open `GhostCut.xcodeproj` and run the **GhostCut** scheme. Debug builds are signed to run on your own Mac, with no Apple Developer account needed; releases are signed with yours (see below). The app icon is built from `design/app-icon.webp` with `scripts/make-icon.sh`.

## Releasing

`scripts/release.sh` builds a Release version, signs it with Developer ID, notarizes and staples it, and packages it into `dist/GhostCut-<version>.dmg`. `scripts/publish.sh` then creates the GitHub Release and updates the Sparkle feed (`appcast.xml`).

They need, all kept outside this repository:

- your Apple Developer team ID, given as `GHOSTCUT_TEAM=ABCDE12345 ./scripts/release.sh`
- a **Developer ID Application** certificate in the login keychain
- notarization credentials saved with `xcrun notarytool store-credentials "ghostcut-notary" …`
- the Sparkle signing key in the login keychain (`generate_keys --account ghostcut`), with the public key it prints set as `SUPublicEDKey` in `Info.plist`
- [`create-dmg`](https://github.com/create-dmg/create-dmg) (`brew install create-dmg`) and [`gh`](https://cli.github.com)

## License

GhostCut's code is MIT licensed. See [LICENSE](LICENSE). Bundled components keep their own licenses.

GhostCut is based on [Editroom](https://github.com/robbietilton/Editroom) by Wonder Assembly LLC, also MIT licensed.

GhostCut includes [FFmpeg](https://ffmpeg.org) 9.1, licensed under the GNU LGPL 2.1 or later, which it runs as a separate program to open formats macOS can't. See [Vendor/ffmpeg](Vendor/ffmpeg/README.md) for its source and build options. Mac updates are handled by [Sparkle](https://sparkle-project.org) (MIT). Stabilization uses [OpenCV](https://opencv.org) (Apache 2.0).

Audio Separation uses an adapted [BandIt v2](https://github.com/kwatcharasupat/bandit-v2) model, provided under [CC BY-SA 4.0](https://creativecommons.org/licenses/by-sa/4.0/). See its [notices](scripts/separation/NOTICE.txt) for attribution.
