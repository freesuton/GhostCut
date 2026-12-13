"""Export the multilingual BandIt v2 (Zenodo 12701995) as an offline FP32 mask network.

Adapted from kwatcharasupat/bandit-v2 (Apache-2.0). Model weights CC BY-SA 4.0.
We express complex numbers as adjacent floats and leave the STFT to the host.
"""
import hashlib
import sys
from pathlib import Path

import numpy as np
import onnx
import onnxruntime as ort
import torch
from torch import nn
from torch.nn import functional as F

CHECKSUM = "abcfccf65446752a057f4a302c941479a54b7560ebf8d7bca039d2ea98e64cfc"


class BandIt(nn.Module):
    def __init__(self, state):
        super().__init__()
        self.state = state
        self.grus = nn.ModuleList()
        for i in range(16):
            layer = nn.GRU(128, 256, bidirectional=True)
            prefix = f"model.tf_model.seqband.{2*i}.rnn."
            layer.load_state_dict({key: state[prefix + key] for key in layer.state_dict()})
            self.grus.append(layer)

        # Musical filterbank, 64 logarithmically spaced centres from bin 1 to Nyquist.
        starts = np.floor(np.exp2(np.linspace(0, 10, 64) - 10/64)).astype(int)
        self.ranges = []
        indices = []
        for i, start in enumerate(starts):
            width = state[f"model.mask_estim.speech.freq_weights/{i}"].numel()
            lo, hi = 2*int(start), 2*(int(start)+width)
            self.ranges.append((lo, hi))
            indices.extend(range(lo, hi))
        assert max(indices) == 2049 and min(np.bincount(indices)) > 0
        self.register_buffer("indices", torch.tensor(indices, dtype=torch.long))
        weights = torch.cat([state[f"model.mask_estim.speech.freq_weights/{i}"].float().reshape(-1)
                             for i in range(64)]).repeat_interleave(2)
        assert torch.allclose(torch.zeros(2050).scatter_add(0, self.indices, weights), torch.ones(2050))
        self.register_buffer("weights", weights)

    def norm(self, x, key):
        weight = self.state[key + ".weight"]
        return F.layer_norm(x, weight.shape, weight, self.state[key + ".bias"])

    def linear(self, x, key):
        return F.linear(x, self.state[key + ".weight"], self.state[key + ".bias"])

    def forward(self, x):
        # Time-major [frames, 2050]. One independent channel per call.
        bands = []
        for i, (lo, hi) in enumerate(self.ranges):
            key = f"model.band_split.norm_fc_modules.{i}.combined."
            bands.append(self.linear(self.norm(x[:, lo:hi], key + "0"), key + "1"))
        z = torch.stack(bands, dim=1)
        for i, gru in enumerate(self.grus):
            key = f"model.tf_model.seqband.{2*i}."
            seq, _ = gru(self.norm(z, key + "norm"))
            z = (z + self.linear(seq, key + "fc")).transpose(0, 1)
        masks = []
        for stem in ("speech", "music", "sfx"):
            parts = []
            for i in range(64):
                key = f"model.mask_estim.{stem}.norm_mlp.{i}."
                h = self.norm(z[:, i], key + "norm")
                h = torch.tanh(self.linear(h, key + "hidden.0"))
                parts.append(F.glu(self.linear(h, key + "output.0"), dim=-1))
            values = torch.cat(parts, dim=1) * self.weights
            masks.append(torch.zeros_like(x).scatter_add(1, self.indices.expand_as(values), values))
        return masks[0], masks[1] + masks[2]


def main(source, dest):
    with open(source, "rb") as f:
        if hashlib.file_digest(f, "sha256").hexdigest() != CHECKSUM:
            raise ValueError("Unexpected BandIt checkpoint")
    state = torch.load(source, map_location="cpu", weights_only=True)["state_dict"]
    net = BandIt(state).eval()
    torch.set_num_threads(3)
    torch.manual_seed(42)
    names = ["spectrum", "voice", "background"]
    with torch.no_grad():
        torch.onnx.export(net, torch.randn(17, 2050), dest, opset_version=17, dynamo=False,
                          input_names=names[:1], output_names=names[1:],
                          dynamic_axes={k: {0: "frames"} for k in names})
        model = onnx.load(dest)
        onnx.helper.set_model_props(model, {
            "source": "https://doi.org/10.5281/zenodo.12701995",
            "license": "CC-BY-SA-4.0", "adaptation": "GhostCut FP32 spectral masks, music + SFX"
        })
        onnx.checker.check_model(model)
        onnx.save(model, dest)
        opts = ort.SessionOptions()
        opts.intra_op_num_threads = 3
        runtime = ort.InferenceSession(str(dest), opts, providers=["CPUExecutionProvider"])
        for n in [41, 188]:
            x = torch.randn(n, 2050) * 0.02
            for ref, out in zip(net(x), runtime.run(None, {"spectrum": x.numpy()})):
                np.testing.assert_allclose(ref.numpy(), out, atol=0.0005, rtol=0.0005)
                print(n, "frames, maximum mask error", np.max(np.abs(ref.numpy() - out)))
    print(dest, Path(dest).stat().st_size, "bytes")


if __name__ == "__main__":
    main(*sys.argv[1:])
