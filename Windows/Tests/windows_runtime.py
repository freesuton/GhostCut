"""Check an x64 development build before any installer is made. Runs on the build host."""
import argparse
from pathlib import Path
import struct


def check(directory):
    home = Path.home()
    paths = {str(home), home.as_posix(), str(home).replace("\\", "\\\\")}
    for name in ("GhostCutDev.exe", "gc-separate.exe", "ghostcut-mcp.exe",
                 "onnxruntime.dll", "onnxruntime_providers_shared.dll"):
        data = (directory / name).read_bytes()
        if not data.startswith(b"MZ") or len(data) < 64:
            raise ValueError(f"{name} is not a Windows executable")
        offset = struct.unpack_from("<I", data, 60)[0]
        if data[offset:offset+6] != b"PE\0\0\x64\x86":
            raise ValueError(f"{name} must target Windows x64")
        # Report the file, never print a private string to CI logs.
        for path in paths:
            if len(path) > 3 and any(path.encode(enc) in data for enc in ("utf-8", "utf-16le")):
                raise ValueError(f"{name} contains the build user's home path")
    graph = directory / "BandIt-v2.onnx"
    if not graph.is_file() or not graph.stat().st_size:
        raise ValueError("Missing local separation model")
    for file in ("vision.onnx", "face.onnx", "labels.json"):
        if (directory / "vision" / file).stat().st_size < 1024:
            raise ValueError(f"Missing local vision asset {file}")
    print("Windows x64 binaries and local model present. No build home path found in the five binaries.")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("directory", type=Path)
    check(parser.parse_args().directory)
