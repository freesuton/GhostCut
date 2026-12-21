"""Prepare local Windows x64 development dependencies. No installer or release steps."""
import argparse
import hashlib
from pathlib import Path
import shutil
import subprocess
import sys
import tarfile
import urllib.request
import zipfile

root = Path(__file__).resolve().parents[1]
build = root / "build"
audio = build / "separation"
cv = build / "cv"


def fetch(path, url, expected):
    def valid(file):
        if not file.is_file():
            return False
        with file.open("rb") as stream:
            return hashlib.file_digest(stream, "sha256").hexdigest() == expected

    path.parent.mkdir(exist_ok=True, parents=True)
    if not valid(path):
        stage = path.with_suffix(path.suffix + ".part")
        req = urllib.request.Request(url, headers={"User-Agent": "GhostCut-Build/1.0"})
        with urllib.request.urlopen(req, timeout=120) as source, stage.open("wb") as dest:
            shutil.copyfileobj(source, dest)
        if not valid(stage):
            raise RuntimeError(f"Invalid download digest for {path.name}")
        stage.replace(path)
    return path


def prepare_audio():
    sdk = fetch(audio / "win.zip",
        "https://github.com/microsoft/onnxruntime/releases/download/v1.32.0/onnxruntime-win-x64-1.32.0.zip",
        "aaa1d04fcf86bd31e84b90bc0cbde80e632bd0720dcc5d8ba05c4fe45c09d127")
    if not (audio / "onnxruntime-win-x64-1.32.0/lib/onnxruntime.lib").exists():
        with zipfile.ZipFile(sdk) as archive:
            archive.extractall(audio)
    fetch(audio / "dr_wav.h",
        "https://raw.githubusercontent.com/mackron/dr_libs/dfbebc36e7a17a0f9511798c1bd77d96f0e74413/dr_wav.h",
        "b5e762adf507b1d7ed02bc479475b5520a80522f32fa8e25701c4279e50f5969")
    graph = audio / "BandIt-v2.onnx"
    if not graph.exists():
        checkpoint = fetch(audio / "multi.ckpt", "https://zenodo.org/records/12701995/files/checkpoint-multi.ckpt",
            "abcfccf65446752a057f4a302c941479a54b7560ebf8d7bca039d2ea98e64cfc")
        temp = audio / "staging-win.onnx"
        subprocess.run([sys.executable, root / "scripts/separation/export_bandit.py", checkpoint, temp], check=True)
        temp.replace(graph)


def redact_cv_build_paths(folder):
    # OpenCV puts compiler commands and data search roots in the linked library.
    # Only change generated metadata in our build tree, never the upstream sources.
    for name in ("modules/core/version_string.inc", "opencv_data_config.hpp"):
        header = folder / name
        data = header.read_text(encoding="utf-8")
        clean = data
        for path, alias in ((root, "."), (Path.home(), "<home>")):
            for value in (path.as_posix(), str(path).replace(chr(92), chr(92)*2), str(path)):
                clean = clean.replace(value, alias)
        if clean != data:
            header.write_text(clean, encoding="utf-8")


def prepare_cv():
    source = fetch(cv / "cv.tgz", "https://codeload.github.com/opencv/opencv/tar.gz/refs/tags/4.12.0",
        "44c106d5bb47efec04e531fd93008b3fcd1d27138985c5baf4eafac0e1ec9e9d")
    src = cv / "opencv-4.12.0"
    if not (src / "CMakeLists.txt").exists():
        with tarfile.open(source) as archive:
            archive.extractall(cv, filter="data")
    folder = build / "windows-msvc" / "opencv"
    disabled = ["BUILD_SHARED_LIBS", "BUILD_WITH_STATIC_CRT", "BUILD_TESTS", "BUILD_PERF_TESTS",
                "BUILD_EXAMPLES", "BUILD_opencv_apps", "WITH_PROTOBUF", "WITH_IPP", "WITH_ITT",
                "WITH_LAPACK", "WITH_EIGEN", "WITH_OPENCL", "WITH_FFMPEG", "WITH_MSMF", "WITH_DSHOW",
                "WITH_OPENEXR", "WITH_JPEG", "WITH_TIFF", "WITH_WEBP", "WITH_PNG", "WITH_OPENJPEG"]
    subprocess.run(["cmake", "-S", src, "-B", folder, "-G", "Ninja", "-DCMAKE_BUILD_TYPE=Release",
        "-DBUILD_LIST=video,calib3d", "-DBUILD_ZLIB=ON", "-DCPU_DISPATCH=",
        *[f"-D{name}=OFF" for name in disabled]], check=True)
    redact_cv_build_paths(folder)
    subprocess.run(["cmake", "--build", folder, "--parallel", "4"], check=True)


def copy_notices(folder):
    """Match the components selected by the Windows build, including the Windows ORT SDK."""
    target = folder / "AudioSeparation"
    target.mkdir(parents=True, exist_ok=True)
    src = cv / "opencv-4.12.0"
    sdk = audio / "onnxruntime-win-x64-1.32.0"
    shutil.copyfile(src / "LICENSE", folder / "OpenCV.txt")
    shutil.copyfile(src / "3rdparty/zlib/LICENSE", folder / "zlib.txt")
    shutil.copyfile(root / "scripts/separation/NOTICE.txt", target / "NOTICE.txt")
    shutil.copyfile(sdk / "LICENSE", target / "ONNXRuntime.txt")
    shutil.copyfile(sdk / "ThirdPartyNotices.txt", target / "ThirdPartyNotices.txt")
    for name, url, digest in [
        ("BandIt-Code.txt", "https://raw.githubusercontent.com/kwatcharasupat/bandit-v2/d5563d9031e95fdaa3e5a73d5020b9a0df61adb6/LICENSE",
         "c71d239df91726fc519c6eb72d318ec65820627232b2f796219e87dcf35d0ab4"),
        ("CC-BY-SA-4.0.txt", "https://creativecommons.org/licenses/by-sa/4.0/legalcode.txt",
         "28a9529c7d0bb4dc51f4bf5c116a3d16ef247a052f7591466768ddf563fd1cf5")
    ]:
        shutil.copyfile(fetch(audio / "Licenses" / name, url, digest), target / name)
    license_text = (audio / "dr_wav.h").read_text(encoding="utf-8")
    start = license_text.index("Copyright 2023 David Reid")
    end = license_text.index("*/", start)
    (target / "dr_wav.txt").write_text(license_text[start:end].strip() + "\n", encoding="utf-8")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--audio-only", action="store_true", help="Reuse a prebuilt OpenCV SDK")
    parser.add_argument("--notices", type=Path, help="Collect notices from an already prepared Windows build")
    args = parser.parse_args()
    if args.notices:
        copy_notices(args.notices)
    else:
        prepare_audio()
        if not args.audio_only:
            prepare_cv()
