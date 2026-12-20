#!/bin/bash
# Build-time downloads only. The app ships with the model and has no network dependency.
set -euo pipefail
cd "$(dirname "$0")/../.."
src="$PWD/scripts/separation"
d="$PWD/build/separation"
mkdir -p "$d/AudioSeparation" "$d/Frameworks"
cd "$d"
[[ $(uname -m) == arm64 ]] || { echo "This build targets Apple Silicon." >&2; exit 1; }
fetch() {
    if ! echo "$1  $2" | shasum -a 256 -c - >/dev/null 2>&1; then
        curl -fLsS --retry 3 "$3" -o "$2.part"
        echo "$1  $2.part" | shasum -a 256 -c -
        mv "$2.part" "$2"
    fi
}
fetch abcfccf65446752a057f4a302c941479a54b7560ebf8d7bca039d2ea98e64cfc multi.ckpt \
    https://zenodo.org/records/12701995/files/checkpoint-multi.ckpt
fetch 8ddca23f532b9d4fbb279ba9b08dab6c0ac94fdc9aec2eb44a1db7049216c043 mac.tgz \
    https://github.com/microsoft/onnxruntime/releases/download/v1.32.0/onnxruntime-osx-arm64-1.32.0.tgz
fetch b5e762adf507b1d7ed02bc479475b5520a80522f32fa8e25701c4279e50f5969 dr_wav.h \
    https://raw.githubusercontent.com/mackron/dr_libs/dfbebc36e7a17a0f9511798c1bd77d96f0e74413/dr_wav.h
fetch c71d239df91726fc519c6eb72d318ec65820627232b2f796219e87dcf35d0ab4 AudioSeparation/BandIt-Code.txt \
    https://raw.githubusercontent.com/kwatcharasupat/bandit-v2/d5563d9031e95fdaa3e5a73d5020b9a0df61adb6/LICENSE
fetch 28a9529c7d0bb4dc51f4bf5c116a3d16ef247a052f7591466768ddf563fd1cf5 AudioSeparation/CC-BY-SA-4.0.txt \
    https://creativecommons.org/licenses/by-sa/4.0/legalcode.txt
tar -xzf mac.tgz
ort="$d/onnxruntime-osx-arm64-1.32.0"
cp "$ort/lib/libonnxruntime.1.32.0.dylib" Frameworks/libonnxruntime.1.dylib
cp "$ort/LICENSE" AudioSeparation/ONNXRuntime.txt
cp "$ort/ThirdPartyNotices.txt" "$src/NOTICE.txt" AudioSeparation/
sed -n '/^Copyright 2023 David Reid/,$p' dr_wav.h | sed '$d' > AudioSeparation/dr_wav.txt
if [[ ! -e py/bin/python ]]; then python3.12 -m venv py; fi
py/bin/python -m pip install torch==2.15.0 onnx==1.23.2 onnxruntime==1.32.0 numpy==2.5.5 cmake==4.5.1
if [[ ! -s BandIt-v2.onnx || "$src/export_bandit.py" -nt BandIt-v2.onnx || multi.ckpt -nt BandIt-v2.onnx ]]; then
    py/bin/python "$src/export_bandit.py" multi.ckpt staging.onnx
    mv staging.onnx BandIt-v2.onnx
fi
# Keep the cross-platform graph available for the Windows worker.
if [[ ! -s BandIt-v2-mac.onnx || BandIt-v2.onnx -nt BandIt-v2-mac.onnx || "$src/accelerate_model.py" -nt BandIt-v2-mac.onnx ]]; then
    py/bin/python "$src/accelerate_model.py" BandIt-v2.onnx staging-mac.onnx
    mv staging-mac.onnx BandIt-v2-mac.onnx
fi
py/bin/cmake -S "$src" -B bin -DORT="$ort" -DDR_WAV="$d" -DCMAKE_BUILD_TYPE=Release -DCMAKE_OSX_DEPLOYMENT_TARGET=14.0
py/bin/cmake --build bin
