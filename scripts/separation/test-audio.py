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

    # A short edit deep in an unrelated, longer source must never request
    # inference for the entire recording. Use a new path to force a cold cache.
    cropped = d / "short-edit"
    cropped.mkdir()
    long_source = cropped / "long.wav"
    audio = np.tile(before, (1 + 24 * 48000 // len(before), 1))[:24 * 48000]
    if np.issubdtype(audio.dtype, np.integer):
        audio = audio.astype(np.float32) / float(-np.iinfo(audio.dtype).min)
    wavfile.write(long_source, 48000, audio.astype(np.float32))
    subprocess.run([contents / "MacOS/GhostCut", "--separation-check", long_source, cropped,
                    "--trim-check", "--selftest"], check=True, timeout=120)
    trim = samples("short-edit/trim")
    assert len(trim) == 2 * 48000
    np.testing.assert_array_equal(trim, samples("short-edit/split"))
    np.testing.assert_array_equal(trim[::-1], samples("short-edit/trim-reverse"))
    print("Verified fractional-second source offset, split reuse and reverse of a trimmed clip")

    if source.suffix.lower() in (".mov", ".mp4"):
        # Some AVAssetReader seeks report the requested time while returning
        # AAC samples a packet late. Check against a continuous decode. Use
        # broadband noise so the background has a unique correlation peak.
        noise = np.random.default_rng(314).normal(0, .08, (24 * 48000, 2))
        wavfile.write(cropped / "noise.wav", 48000, noise.astype(np.float32))
        for rate in (48000, 44100):
            aac = cropped / str(rate)
            aac.mkdir()
            movie = aac / "noise.mp4"
            subprocess.run(["ffmpeg", "-v", "error", "-f", "lavfi", "-i", "color=s=64x64:d=24",
                            "-i", cropped / "noise.wav", "-c:v", "mpeg4", "-c:a", "aac",
                            "-ar", str(rate), movie], check=True, timeout=60)
            subprocess.run([contents / "MacOS/GhostCut", "--separation-check", movie, aac,
                            "--trim-check", "--selftest"], check=True, timeout=120)
            decoded = subprocess.check_output(["ffmpeg", "-v", "error", "-i", movie, "-vn",
                                               "-ar", "48000", "-ac", "2", "-f", "f32le", "-"])
            ref = np.frombuffer(decoded, dtype="<f4").reshape(-1, 2)[600000:696000, 0]
            out = samples(f"short-edit/{rate}/trim")[:, 0].astype(float)
            assert len(out) == len(ref) == 96000
            spectrum = np.fft.rfft(out, 262144) * np.fft.rfft(ref[::-1], 262144)
            lag = np.argmax(np.fft.irfft(spectrum, 262144)) - len(ref) + 1
            assert abs(lag) <= 1, (rate, lag)
            print(f"Verified {rate} Hz AAC trim alignment, offset {lag} samples")
