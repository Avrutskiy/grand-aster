"""Estimate the best rank-limited fit for the shipped linear operators.

Run in the repository root with NumPy. Values are relative Frobenius errors,
independent of input statistics. They say nothing about perceptual error.
"""
from pathlib import Path

import numpy as np


def screen(name, ports):
    matrix = np.fromfile(Path("assets") / f"{name}.bin", "<f8").reshape(ports, -1)
    singular = np.linalg.svd(matrix, compute_uv=False)
    m, n = matrix.shape
    print(f"{name} ({m} × {n})")
    for factor in (2, 3):
        rank = m * n // (factor * (m + n))
        ratio = np.linalg.norm(singular[rank:]) / np.linalg.norm(singular)
        print(f"  {factor}× fewer products at rank {rank}, residual {20*np.log10(ratio):.1f} dB")


if __name__ == "__main__":
    screen("drive", 472)
    screen("mic", 518)
