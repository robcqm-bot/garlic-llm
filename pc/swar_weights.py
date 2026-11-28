"""Pure q4s/q3s SWAR weight layouts; no metadata, model files or network on import.

Extracted from convert_9b_q4s with the same bit layout, explicit little-endian
wire words and checked public inputs. GPU throughput is not measured here.
"""
import numpy as np


def _geometry(rows, cols):
    if type(rows) is not int or type(cols) is not int or rows <= 0 or rows % 128 or cols <= 0 or cols % 32:
        raise ValueError("SWAR weights require nonempty 128-row / 32-column tiles")


def _inputs(q, d, bits):
    q, d = np.asarray(q), np.asarray(d)
    if q.ndim != 2 or q.dtype.kind not in "iu":
        raise ValueError("quantized weights must be a two-dimensional integer array")
    rows, cols = q.shape
    _geometry(rows, cols)
    if np.any(q >= (1 << bits)) or np.any(q < 0) or d.shape != (rows, cols // 32):
        raise ValueError("quantized range or scale geometry mismatch")
    if d.dtype.kind not in "fiu" or not np.isfinite(d).all():
        raise ValueError("non-finite scales")
    with np.errstate(over="ignore", invalid="ignore"):
        d = d.astype(np.float16)
    if not np.isfinite(d).all():
        raise ValueError("scales exceed fp16 range")
    return q, d


def _wire(words, scales, rows, cols, bits):
    _geometry(rows, cols)
    if len(words) != rows * cols * bits // 8 or len(scales) != rows * cols // 16:
        raise ValueError("SWAR packed byte length mismatch")
    if not np.isfinite(np.frombuffer(scales, "<f2")).all():
        raise ValueError("non-finite packed scales")


def to_q4s(q, d):
    q, d = _inputs(q, d, 4)
    return _to_q4s_unchecked(q, d)


def from_q4s(words, scales, rows, cols):
    _wire(words, scales, rows, cols, 4)
    q, d = _from_q4s_unchecked(words, scales, rows, cols)
    if not np.isfinite(d).all():
        raise ValueError("non-finite source scales")
    return q, d


def to_q3s(q, d):
    q, d = _inputs(q, d, 3)
    return _to_q3s_unchecked(q, d)


def from_q3s(words, scales, rows, cols):
    _wire(words, scales, rows, cols, 3)
    tiles, blocks = rows // 128, cols // 32
    packed = np.frombuffer(words, "<u4").reshape(tiles, blocks, 384)
    first = packed[..., :256].reshape(tiles, blocks, 64, 4)
    last = packed[..., 256:].reshape(tiles, blocks, 64, 2)
    ws = np.concatenate([first, last], axis=3).transpose(0, 2, 1, 3)
    q = np.zeros((tiles, 2, 64, blocks, 32), dtype=np.uint8)
    for half in range(2):
        for word in range(6):
            for field in range(5):
                q[:, half, :, :, 5*word+field] = (ws[..., word] >> (16*half+3*field)) & 7
        for bit in range(3):
            q[:, half, :, :, 30] |= (((ws[..., bit] >> (16*half+15)) & 1) << bit).astype(np.uint8)
            q[:, half, :, :, 31] |= (((ws[..., 3+bit] >> (16*half+15)) & 1) << bit).astype(np.uint8)
    packed_scales = np.frombuffer(scales, "<u4").reshape(tiles, blocks, 64).transpose(0, 2, 1)
    d = np.stack([(packed_scales & 65535).astype("<u2"), (packed_scales >> 16).astype("<u2")], axis=1).view("<f2")
    if not np.isfinite(d).all():
        raise ValueError("non-finite source scales")
    return q.reshape(rows, cols), d.reshape(rows, blocks)


def q3s_emulate(words, scales, rows, cols, x8, init):
    _wire(words, scales, rows, cols, 3)
    x8, init = np.asarray(x8), np.asarray(init)
    if x8.shape != (cols,) or x8.dtype.kind not in "iu" or np.any(x8 < -127) or np.any(x8 > 127):
        raise ValueError("x8 must contain one vector of signed 8-bit kernel inputs")
    if init.shape != (cols//32,) or init.dtype.kind not in "iu" or np.any(init < -(1 << 31)) or np.any(init >= (1 << 31)):
        raise ValueError("init must contain signed 32-bit per-block values")
    return _q3s_emulate_unchecked(words, scales, rows, cols, x8.astype(np.int64), init.astype(np.int64))

def _to_q4s_unchecked(q, d):
    """q [rows, cols] nibbles 0..15, d [rows, nb] fp16 -> (q4s words bytes, scale bytes); rows % 128 == 0."""
    rows, cols = q.shape
    T, nb = rows // 128, cols // 32
    q = q.astype(np.uint32).reshape(T, 2, 64, nb, 8, 4)          # tile, A/B, lane, block, word k, nibble i
    half = q[..., 0] | (q[..., 1] << 4) | (q[..., 2] << 8) | (q[..., 3] << 12)
    words = half[:, 0] | (half[:, 1] << 16)                       # T, lane, block, word
    words = words.reshape(T, 64, nb, 2, 4).transpose(0, 2, 3, 1, 4)    # T, block, h, lane, 4 words
    d = d.astype(np.float16).view(np.uint16).astype(np.uint32).reshape(T, 2, 64, nb)
    sc = (d[:, 0] | (d[:, 1] << 16)).transpose(0, 2, 1)          # T, block, lane
    return np.ascontiguousarray(words, dtype="<u4").tobytes(), np.ascontiguousarray(sc, dtype="<u4").tobytes()


def _from_q4s_unchecked(wb, sb, rows, cols):
    """Inverse of to_q4s (for --check)."""
    T, nb = rows // 128, cols // 32
    words = np.frombuffer(wb, "<u4").reshape(T, nb, 2, 64, 4).transpose(0, 3, 1, 2, 4).reshape(T, 64, nb, 8)
    q = np.zeros((T, 2, 64, nb, 8, 4), np.uint8)
    for h in range(2):
        for i in range(4):
            q[:, h, :, :, :, i] = (words >> (16 * h + 4 * i)) & 15
    sc = np.frombuffer(sb, "<u4").reshape(T, nb, 64).transpose(0, 2, 1)
    d = np.stack([(sc & 0xFFFF).astype(np.uint16), (sc >> 16).astype(np.uint16)], axis=1).view(np.float16)
    return q.reshape(rows, cols), d.reshape(rows, nb)


def _to_q3s_unchecked(q, d):
    """q [rows, cols] in 0..7, d [rows, nb] fp16 -> q3s words and scales (shaders/spec.h SWAR3_MVS)."""
    rows, cols = q.shape
    T, nb = rows // 128, cols // 32
    q = q.astype(np.uint32).reshape(T, 2, 64, nb, 32)              # tile, A/B, lane, block, column
    w = np.zeros((T, 64, nb, 6), np.uint32)
    for h in range(2):
        for k in range(6):
            for i in range(5):
                w[..., k] |= q[:, h, :, :, 5 * k + i] << (16 * h + 3 * i)
        for j in range(3):   # columns 30 and 31: bit j in the top bit of each half of words j and 3 + j
            w[..., j] |= ((q[:, h, :, :, 30] >> j) & 1) << (16 * h + 15)
            w[..., 3 + j] |= ((q[:, h, :, :, 31] >> j) & 1) << (16 * h + 15)
    run0 = w[..., :4].transpose(0, 2, 1, 3)                        # T, block, lane, 4 words
    run1 = w[..., 4:].transpose(0, 2, 1, 3)                        # T, block, lane, 2 words
    words = np.concatenate([run0.reshape(T, nb, 256), run1.reshape(T, nb, 128)], axis=2)
    dd = d.astype(np.float16).view(np.uint16).astype(np.uint32).reshape(T, 2, 64, nb)
    sc = (dd[:, 0] | (dd[:, 1] << 16)).transpose(0, 2, 1)
    return np.ascontiguousarray(words, dtype="<u4").tobytes(), np.ascontiguousarray(sc, dtype="<u4").tobytes()


def _q3s_emulate_unchecked(wb, sb, rows, cols, x8, init):
    """What SWAR3_MVS computes (integer part per block, as the GPU: 16-bit fields), for checking to_q3s."""
    T, nb = rows // 128, cols // 32
    words = np.frombuffer(wb, "<u4").reshape(T, nb, 384)
    run0 = words[..., :256].reshape(T, nb, 64, 4)
    run1 = words[..., 256:].reshape(T, nb, 64, 2)
    ws = np.concatenate([run0, run1], axis=3).astype(np.int64)     # T, block, lane, 6
    p = [((ws[..., k] >> (3 * i)) & 0x00070007) for k in range(6) for i in range(5)]
    p.append(((ws[..., 0] >> 15) & 0x00010001) | ((ws[..., 1] >> 14) & 0x00020002) | ((ws[..., 2] >> 13) & 0x00040004))
    p.append(((ws[..., 3] >> 15) & 0x00010001) | ((ws[..., 4] >> 14) & 0x00020002) | ((ws[..., 5] >> 13) & 0x00040004))
    a = (init.reshape(1, nb, 1) >> 1).astype(np.int64)
    for j in range(32):
        a = a + p[j] * x8.reshape(nb, 32)[None, :, None, j]
    a = ((a + 2**31) % 2**32) - 2**31                             # exact modulo 2^32, as int32
    lo = ((a << 48) >> 48)
    hi = (a - lo) >> 16
    return lo, hi
