"""Run a packaged app against a local 48 kHz stereo/mono input including dialogue and ambience."""
import argparse
import subprocess
import tempfile
from pathlib import Path

import numpy as np
from scipy.io import wavfile

parser = argparse.ArgumentParser()
parser.add_argument("app", type=Path)
parser.add_argument("input", type=Path)
args = parser.parse_args()
contents = args.app.resolve() / "Contents"
source = args.input.resolve()
with tempfile.TemporaryDirectory(prefix="GhostCut-Split-") as folder:
    d = Path(folder)
    subprocess.run([contents / "MacOS/GhostCut", "--separation-check", source, d, "--selftest"],
                   check=True, timeout=600)

    def samples(name):
        rate, y = wavfile.read(d / (name + ".wav"))
        assert rate == 48000 and y.ndim == 2 and y.shape[1] == 2
        assert np.isfinite(y).all()
        return y

    before = samples("before")
    voice = samples("voice")
    ambient = samples("background")
    assert len(before) == len(voice) == len(ambient)
    assert not np.array_equal(before, voice)
    assert not np.array_equal(before, ambient)
    assert not np.array_equal(voice, ambient)
    np.testing.assert_array_equal(before, samples("restored"))
    np.testing.assert_array_equal(ambient[::-1], samples("reverse"))
    if source.suffix.lower() in (".mov", ".mp4"):
        decoded = subprocess.check_output(["ffmpeg", "-v", "error", "-i", d/"background.mp4",
                                          "-vn", "-ar", "48000", "-ac", "2", "-f", "f32le", "-"])
        y = np.frombuffer(decoded, dtype="<f4").reshape(-1, 2)
        n = min(len(ambient), len(y))
        assert abs(len(ambient) - len(y)) <= 2048
        assert np.corrcoef(ambient[:n].ravel(), y[:n].ravel())[0, 1] > 0.92
    print(f"Verified {len(before)} stereo frames, reversal and exact restoration")
