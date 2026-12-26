"""Compare the default and forced portable paths of one Linux x86-64 VST3."""
from array import array
import math
import os
from pathlib import Path
import subprocess
import sys
import tempfile


def capture(host, bundle, output, portable):
    env = os.environ.copy()
    if portable:
        env["ASTER_FORCE_PORTABLE"] = "1"
    else:
        env.pop("ASTER_FORCE_PORTABLE", None)
    subprocess.run([host, bundle, output], env=env, check=True)
    samples = array("f")
    samples.frombytes(output.read_bytes())
    if len(samples) != 102400 or not all(map(math.isfinite, samples)):
        raise ValueError("Invalid 48 kHz stereo note capture")
    return samples


def onset(samples):
    return next(i // 2 for i, sample in enumerate(samples) if sample != 0)


if __name__ == "__main__":
    host, bundle = (Path(arg).resolve() for arg in sys.argv[1:])
    with tempfile.TemporaryDirectory() as work:
        ref = capture(host, bundle, Path(work) / "portable.f32", True)
        result = capture(host, bundle, Path(work) / "auto.f32", False)
    if onset(ref) != onset(result):
        raise ValueError("First nonzero frame moved")
    error = sum((x - y) ** 2 for x, y in zip(ref, result))
    relative = math.sqrt(error / sum(x * x for x in ref))
    print(f"First frame {onset(result)}, relative RMS difference {relative:.6g}")
    # This is the single isolated E4 in aster-check, not the dense score.
    if relative > 1e-4:
        raise ValueError("Unexpected change to the E4 smoke test")
