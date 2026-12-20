"""Compare the Apple worker against the portable FP32 graph and check channel shortcuts."""
import argparse
import subprocess
import tempfile
from pathlib import Path

import numpy as np
from scipy.io import wavfile

parser = argparse.ArgumentParser()
parser.add_argument("app", type=Path)
parser.add_argument("portable", type=Path)
args = parser.parse_args()
contents = args.app.resolve() / "Contents"
worker = contents / "MacOS/gc-separate"
apple = contents / "Resources/BandIt-v2-mac.onnx"
rate = 48000


def run(folder, model, audio):
    source = folder / "input.wav"
    wavfile.write(source, rate, audio)
    outputs = [folder / "voice.wav", folder / "background.wav"]
    subprocess.run([worker, model, source, *outputs], check=True, timeout=120)
    result = []
    for output in outputs:
        sr, data = wavfile.read(output)
        assert sr == rate and data.shape == audio.shape and np.isfinite(data).all()
        result.append(data)
        output.unlink()
    return np.stack(result)


with tempfile.TemporaryDirectory(prefix="GhostCut-worker-") as name:
    folder = Path(name)
    mono = np.random.default_rng(314).normal(0, .05, 2 * rate + 113).astype(np.float32)
    expected = run(folder, args.portable, mono)
    duplicate = run(folder, apple, np.column_stack((mono, mono)))
    np.testing.assert_array_equal(duplicate[:, :, 0], duplicate[:, :, 1])
    np.testing.assert_allclose(duplicate[:, :, 0], expected, atol=1e-5, rtol=1e-5)
    # A final partial block after an eight-second window, with one silent side.
    stereo = np.zeros((8 * rate + 117, 2), np.float32)
    stereo[-len(mono):, 1] = mono
    stems = run(folder, apple, stereo)
    assert not stems[:, :, 0].any() and stems[:, -117:, 1].any()
    print("Verified FP32 equivalence, dual mono, silent channel and partial final window")
