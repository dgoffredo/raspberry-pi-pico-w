#!/usr/bin/env python3
"""Serialize an image into a two-bits-per-pixel constexpr array header.

Two bits per pixel is what the panel itself holds: four gray levels, 0 = paper
and 3 = ink, the same scale dithered_text.h dithers onto. An image that is
already quantized to four evenly spaced grays passes through untouched
(Floyd-Steinberg on an exact level has no error to diffuse), so the dithering
here is for the convenience of feeding it something that is not.

Scale to the final pixel size BEFORE quantizing -- resampling a quantized
image blends its levels back into tones that the panel cannot show. That is
why --width/--height happen first, and why they are the only geometry knobs.
"""

import argparse
import os
import sys

try:
    from PIL import Image
except ImportError:
    sys.exit("image2bit: needs Pillow (apt install python3-pil)")

try:
    import numpy as np
except ImportError:
    sys.exit("image2bit: needs numpy (apt install python3-numpy)")

LEVELS = 4
STEP = 255.0 / (LEVELS - 1)


def flatten(im):
    """Composite any transparency onto white, and return grayscale.

    Transparent PNGs usually store black underneath their transparent pixels,
    so converting straight to grayscale paints the background solid ink. Paper
    is what a transparent background means on an e-paper panel, so composite
    onto white -- and do it before any resize, or the black hiding under the
    alpha bleeds into the edges as they are resampled.
    """
    if im.mode in ("LA", "RGBA", "PA") or "transparency" in im.info:
        im = im.convert("RGBA")
        im = Image.alpha_composite(Image.new("RGBA", im.size, (255, 255, 255, 255)), im)
    return im.convert("L")


def blue_noise_mask(size=64, sigma=1.5, seed=0):
    """A void-and-cluster threshold mask (Ulichney 1993).

    Built so that the dots it produces at every density are as evenly spread as
    they can be -- no clusters, no voids -- which is what gives blue noise its
    even, filmic grain. Deterministic from `seed`, so the same picture always
    dithers to the same pixels.
    """
    rng = np.random.default_rng(seed)
    ax = np.minimum(np.arange(size), size - np.arange(size))
    kernel = np.exp(-(ax[:, None] ** 2 + ax[None, :] ** 2) / (2 * sigma * sigma))

    pattern = np.zeros((size, size), bool)
    pattern.flat[rng.permutation(size * size)[: max(1, size * size // 10)]] = True
    energy = np.zeros((size, size))
    for p in np.argwhere(pattern):
        energy += np.roll(kernel, tuple(p), (0, 1))

    def tightest():
        return np.unravel_index(np.argmax(np.where(pattern, energy, -np.inf)), pattern.shape)

    def emptiest():
        return np.unravel_index(np.argmin(np.where(pattern, np.inf, energy)), pattern.shape)

    def place(p, on):
        nonlocal energy
        pattern[p] = on
        energy = energy + np.roll(kernel, p, (0, 1)) if on else energy - np.roll(kernel, p, (0, 1))

    # Settle the starting pattern: keep moving the tightest cluster into the
    # largest void until that would put it straight back where it came from.
    while True:
        c = tightest()
        place(c, False)
        v = emptiest()
        if v == c:
            place(c, True)
            break
        place(v, True)

    initial, backup = pattern.copy(), energy.copy()
    rank = np.full((size, size), -1)
    for r in range(int(initial.sum()) - 1, -1, -1):   # rank the starting ones downward
        c = tightest()
        rank[c] = r
        place(c, False)
    pattern, energy = initial.copy(), backup
    for r in range(int(initial.sum()), size * size):  # then fill the voids upward
        v = emptiest()
        rank[v] = r
        place(v, True)
    return (rank + 0.5) / (size * size)


def quantize(im, dither):
    """Grayscale image -> rows of level indices, 0 (paper) .. 3 (ink)."""
    # Ink coverage rather than brightness: 0 is bare paper, 255 is solid ink.
    ink = [255 - p for p in im.tobytes()]
    w, h = im.size

    if dither == "blue-noise":
        # Ordered: every pixel's threshold depends only on where it is, so the
        # dither has no memory. Editing one part of a picture cannot disturb
        # another, which error diffusion cannot promise -- change the sky and a
        # third of the pixels downstream land on a different level.
        t = blue_noise_mask()
        m = t.shape[0]
        t = np.tile(t, (h // m + 1, w // m + 1))[:h, :w]
        scaled = np.asarray(ink, dtype=float).reshape(h, w) / 255.0 * (LEVELS - 1)
        lower = np.floor(scaled)
        level = np.clip(lower + (scaled - lower > t), 0, LEVELS - 1).astype(int)
        return level.tolist()

    if dither == "none":
        return [[min(LEVELS - 1, int(ink[y * w + x] / STEP + 0.5)) for x in range(w)]
                for y in range(h)]

    # Floyd-Steinberg, serpentine so the error does not drift one way across
    # the picture and leave a diagonal grain.
    work = [float(v) for v in ink]
    out = [[0] * w for _ in range(h)]
    for y in range(h):
        left_to_right = y % 2 == 0
        xs = range(w) if left_to_right else range(w - 1, -1, -1)
        ahead = 1 if left_to_right else -1
        for x in xs:
            old = work[y * w + x]
            level = max(0, min(LEVELS - 1, int(old / STEP + 0.5)))
            out[y][x] = level
            err = old - level * STEP
            def spread(dx, dy, fraction):
                nx, ny = x + dx, y + dy
                if 0 <= nx < w and ny < h:
                    work[ny * w + nx] += err * fraction
            spread(ahead, 0, 7 / 16)
            spread(-ahead, 1, 3 / 16)
            spread(0, 1, 5 / 16)
            spread(ahead, 1, 1 / 16)
    return out


def pack(rows):
    """Rows of level indices -> bytes, four pixels each, most significant
    bits first, every row starting on a byte boundary."""
    data = bytearray()
    for row in rows:
        for start in range(0, len(row), 4):
            quad = row[start:start + 4]
            byte = 0
            for i in range(4):
                byte |= (quad[i] if i < len(quad) else 0) << (6 - 2 * i)
            data.append(byte)
    return bytes(data)


def main():
    p = argparse.ArgumentParser(description=__doc__,
                                formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument("--input", required=True)
    p.add_argument("--output", required=True)
    p.add_argument("--name", required=True, help="C++ identifier prefix")
    p.add_argument("--width", type=int, default=0, help="resize before quantizing")
    p.add_argument("--height", type=int, default=0)
    p.add_argument("--dither", choices=("blue-noise", "floyd-steinberg", "none"),
                   default="blue-noise")
    args = p.parse_args()

    im = flatten(Image.open(args.input))
    if args.width or args.height:
        w = args.width or im.width
        h = args.height or im.height
        im = im.resize((w, h), Image.LANCZOS)

    rows = quantize(im, args.dither)
    data = pack(rows)
    stride = (im.width + 3) // 4

    body = ",\n".join(
        "    " + ", ".join("0x%02x" % b for b in data[i:i + 16])
        for i in range(0, len(data), 16))

    with open(args.output + ".tmp", "w") as out:
        out.write(
            "// Generated from %s by tools/image2bit.py. Do not edit.\n"
            "//\n"
            "// %d x %d, two bits per pixel: 0 = paper, 3 = ink. Four pixels to a\n"
            "// byte, most significant bits first, %d bytes per row.\n"
            "inline constexpr int %s_width = %d;\n"
            "inline constexpr int %s_height = %d;\n"
            "inline constexpr unsigned char %s_pixels[] = {\n%s\n};\n"
            % (os.path.basename(args.input), im.width, im.height, stride,
               args.name, im.width, args.name, im.height, args.name, body))
    os.replace(args.output + ".tmp", args.output)


if __name__ == "__main__":
    main()
