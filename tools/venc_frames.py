"""Decode the NV12 frames that SceAvCapture feeds to the video encoder.

Layout found by analysing a live dump (PS5 FW 10.20, PPSA38500 running):
  region '/physhm_venc_gpu_r_*' in SceAvCapture = 10 frames, each
  Y  : 2048-byte pitch x 1088 rows   (1920x1080 visible)
  UV : 2048-byte pitch x  544 rows   (interleaved Cb/Cr)
  tiled in 16x16-byte micro blocks; blocks run left->right along a
  16-row strip (strip = 16 * pitch bytes), strips run top->bottom.
"""
from __future__ import annotations

import numpy as np
from PIL import Image

PITCH = 2048
H_Y = 1088
H_UV = 544
W, H = 1920, 1080
Y_SIZE = PITCH * H_Y
UV_SIZE = PITCH * H_UV
FRAME = Y_SIZE + UV_SIZE  # 3,342,336


def untile(buf: np.ndarray, pitch: int, rows: int) -> np.ndarray:
    """16x16 micro-block tiles, blocks row-major inside 16-row strips."""
    t = buf[: pitch * rows].reshape(rows // 16, pitch // 16, 16, 16)  # strip, bx, r, c
    return t.transpose(0, 2, 1, 3).reshape(rows, pitch)


def nv12_to_rgb(y: np.ndarray, uv: np.ndarray, full_range: bool = False) -> np.ndarray:
    y = y[:H, :W].astype(np.float32)
    u = uv[: H // 2, 0:W:2].astype(np.float32)
    v = uv[: H // 2, 1:W:2].astype(np.float32)
    u = np.repeat(np.repeat(u, 2, 0), 2, 1) - 128.0
    v = np.repeat(np.repeat(v, 2, 0), 2, 1) - 128.0
    if not full_range:
        y = (y - 16.0) * (255.0 / 219.0)
        u *= 255.0 / 224.0
        v *= 255.0 / 224.0
    # BT.709
    r = y + 1.5748 * v
    g = y - 0.1873 * u - 0.4681 * v
    b = y + 1.8556 * u
    return np.clip(np.stack([r, g, b], -1), 0, 255).astype(np.uint8)


def decode_frame(raw: bytes, index: int) -> np.ndarray:
    a = np.frombuffer(raw, dtype=np.uint8)
    base = index * FRAME
    y = untile(a[base: base + Y_SIZE], PITCH, H_Y)
    uv = untile(a[base + Y_SIZE: base + FRAME], PITCH, H_UV)
    return nv12_to_rgb(y, uv)


if __name__ == "__main__":
    import sys
    raw = open(sys.argv[1], "rb").read()
    out = sys.argv[2] if len(sys.argv) > 2 else "frame"
    n = len(raw) // FRAME
    for i in range(n):
        Image.fromarray(decode_frame(raw, i)).save(f"{out}_{i}.png")
    print(f"decoded {n} frames")
