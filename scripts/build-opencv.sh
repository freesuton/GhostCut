#!/bin/bash
# Static, local OpenCV for GhostCut. Run once before building on macOS.
set -euo pipefail
cd "$(dirname "$0")/.."
mkdir -p build/cv
cd build/cv
if ! command -v cmake >/dev/null || ! command -v ninja >/dev/null; then
    python3 -m venv env
    env/bin/pip install 'cmake<4' ninja
    export PATH="$PWD/env/bin:$PATH"
fi
version=4.12.0
if [[ ! -f cv.tgz ]]; then
    curl -fLsS --retry 3 "https://codeload.github.com/opencv/opencv/tar.gz/refs/tags/$version" -o cv.tgz
fi
echo '44c106d5bb47efec04e531fd93008b3fcd1d27138985c5baf4eafac0e1ec9e9d  cv.tgz' | shasum -a 256 -c -
[[ -d opencv-$version ]] || tar xzf cv.tgz
cmake -S "opencv-$version" -B obj -G Ninja -DCMAKE_INSTALL_PREFIX="$PWD/install" \
    -DCMAKE_OSX_DEPLOYMENT_TARGET=14.0 -DCMAKE_BUILD_TYPE=Release -DBUILD_LIST=video,calib3d \
    -DBUILD_SHARED_LIBS=OFF -DBUILD_TESTS=OFF -DBUILD_PERF_TESTS=OFF -DBUILD_EXAMPLES=OFF \
    -DBUILD_opencv_apps=OFF -DWITH_OPENCL=OFF -DWITH_LAPACK=OFF -DWITH_ITT=OFF -DWITH_IPP=OFF \
    -DWITH_EIGEN=OFF -DWITH_PROTOBUF=OFF -DOPENCV_ENABLE_NONFREE=OFF -DBUILD_ZLIB=OFF
cmake --build obj --parallel 6
cmake --install obj
