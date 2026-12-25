# GhostCut stabilization

Select a timeline video clip, playing forwards or backwards. In the inspector, open **Stabilization** and pick a tab.

## AI Smart

Choose **Light** (108% zoom), **Balanced** (116%) or **Strong** (128%), then click the AI Stabilize button. GhostCut measures the motion locally. A connected AI app then looks at frames from the shot and chooses the mode, smoothing and strength, with strength keys where the shot needs them. Several selected clips share the same zoom and change in one undo step. This needs an AI app connected in Settings › Magic, and frames from the shot go to that app.

## Manual

Choose a mode and click **Stabilize**. The analysis runs locally. Switching modes on a newly analyzed clip reuses the tracked motion. Reanalyze an older clip once to add missing perspective data.

- **Translation** compensates horizontal and vertical shifts.
- **Similarity** also compensates roll and uniform scale. Start here for handheld footage.
- **Perspective** estimates a frame-wide homography and renders a four-corner warp through Core Image. The solver limits nonuniform stretching and shear. Strong parallax, changing depth or a moving foreground can still cause distortion. Try Similarity on these shots.
- **Optimize path (L1)** refines the time-weighted trajectory using iteratively reweighted least squares on velocity, acceleration and jerk. The velocity penalty relaxes during pans. Repeated loss of background support can bypass this refinement. Corrections taper across tracking gaps.
- **Camera Lock** targets a fixed pose within each tracked section. Crop limits can prevent a perfect lock.
- **Zoom** fits the transformed frame. With optimization enabled, a constant framing offset of up to 1.5% per axis can reduce the zoom needed across the shot. Disabling Zoom can expose edges.
- **Cropping Ratio** sets how much of the frame's width and height the correction may crop. Higher values allow more zoom and stronger stabilization. At 0 nothing is cropped, so there is little room to stabilize. At least 25% of each dimension is always kept.
- **Smooth** sets the trajectory time window. **Strength** blends in the correction. Slider changes take effect on release.

Use the eye to compare with the source. Trimming an enabled clip prompts for a fresh analysis. Declining preserves the old results and pauses stabilization when the new range extends outside the analysis.

## Phase 5 · GhostCut Dev 0.5

Select several video clips and choose **Stabilize N clips** to analyze them in timeline order. The inspector shows the current clip number and progress. Each document runs one clip at a time. Changing selection does not stop the job. **Cancel** discards the batch's pending edits. Completed motion data can still be reused. On completion all successful clips form one undo step. Clips that failed, went offline, were locked or were edited during analysis are skipped. Check the inspector for errors.

**Add strength key** adds a point at the playhead. Drag Strength to set it or add a point at another frame. Values interpolate linearly between keys and hold at the ends. Remove a single key with the diamond or choose **Clear** to return to constant strength. Auto Zoom keeps the framing consistent across the shot, including frames with zero correction. Use the eye for complete bypass.

Motion and keys are stored in source seconds. Moving or splitting the clip, changing its speed or playing it backwards keeps the correction aligned with the source. A shorter cut can reuse the existing path. Reanalyze if you want a new path and zoom optimized for the shorter range. Freeze frames are excluded.

Save the project to keep the motion, settings and solved path. Reopening does not need the cache. Keep the original media available. A separate local LZFSE cache reuses tracked motion for the same file and source range across projects. The cache is limited to 512 MiB per app bundle and pruned on writes. **Reanalyze** bypasses it.

## MCP

Use `http://127.0.0.1:47920/mcp` for GhostCut or `http://127.0.0.1:47921/mcp` for GhostCut Dev. Use timeline video clip UUIDs from `get_project`, not asset IDs. Stabilization commands operate on the active document outside Magic drafts.

| Tool | Arguments |
| --- | --- |
| `analyze_stabilization` | `clip_ids`, optional settings and `force` to retrack |
| `get_stabilization_status` | None. Returns job state, current clip fraction, counts, cache hits and errors |
| `cancel_stabilization` | None. Stops the current batch |
| `get_stabilization` | `clip_ids`. Returns settings, source coverage, zoom and keys |
| `set_stabilization` | `clip_ids` and settings, or `clip_ids` with `enabled` alone to toggle bypass |
| `reset_stabilization` | `clip_ids`. Removes the effect in one undo step |

For analysis or settings, use `mode` (Translation, Similarity or Perspective), booleans `zoom`, `camera_lock`, `optimize_path`, and numbers `smooth`, `strength`, `cropping_ratio` from 0 to 1. Set `keyframes` to an array of unique source times with strengths, for example `[{"time":2.0,"value":0.2},{"time":3.5,"value":1.0}]` for a clip containing those source seconds. Send `[]` to clear. Poll until the state leaves `running` before exporting. Check for `completed`, `partial`, `failed` or `cancelled` and inspect `errors`.

## Local checks

Build OpenCV first as described in the README. These tests require ffmpeg. The Python tests also require NumPy and a fresh output directory.

```sh
app="/Applications/GhostCut Dev.app/Contents/MacOS/GhostCut"
scripts/test-stabilization.sh "$app"
python3 scripts/test-similarity.py "$app" "$(mktemp -d)"
python3 scripts/test-similarity.py "$app" "$(mktemp -d)" --perspective
```

For a comparison using the same input clip, run the following commands. Each output must be a new file. The checks export silent video and do not edit the input.

```sh
out="$(mktemp -d)"
"$app" --selftest "$input" "$out/basic.mp4" --stabilization --classic
"$app" --selftest "$input" "$out/optimized.mp4" --stabilization
"$app" --selftest "$input" "$out/perspective.mp4" --stabilization --perspective
```

## Phase 6 release checks

Use a new output directory. The first input is a short landscape SDR sample at 3840 × 2160. The second is an old document or a copy. The check reads the document, sanitizes a copy and round-trips it in the output directory. It does not relink media or modify the input.

```sh
app="/Applications/GhostCut Dev.app/Contents/MacOS/GhostCut"
bash scripts/test-stabilization-release.sh "$app" "$PWD/build/check-$(date +%s)" "$video" "$project"
```

The script requires Python 3, ffmpeg with VideoToolbox and libx264, and ffprobe. It measures tracking and export, checks a generated 10-bit HLG chart, and fully decodes a ten-minute 640 × 360 export. Check the log for the final success message. A zero exit without the expected files or frame counts is insufficient.

The parity test compares playback rendered at half the output dimensions against frames decoded from the final export. All timestamps must agree within half a frame. Selected frames are compared using 64 × 36 grids of average luma. The per-frame mean absolute difference must be below 2.5% of the video luma range. This checks alignment and gross rendering errors. It does not measure display calibration, color accuracy, or the resolution of cached scrubbing images.

Before a release, rerun the workflow checks and inspect real footage on the target Mac. Use the eye to compare, adjust animated strength, split and trim clips, undo the batch, then save a copy and reopen it. Check the resulting file in a separate player. Keep the existing production install until the editing trial is accepted.

### Packaging

Use the OpenCV build pinned by `scripts/build-opencv.sh`. Run `python3 scripts/opencv-notices.py` after updating OpenCV, then review both OpenCV text resources before packaging. Retain the GhostCut, Sparkle and FFmpeg notices and the FFmpeg build instructions. The local test archives include FFmpeg source alongside the app. The arm64 test builds use a local signature. Public distribution and notarization are separate steps.
