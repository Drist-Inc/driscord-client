#!/usr/bin/env python3
"""Bake the original Spaces starter art into tiny indexed PNGs (stdlib only)."""
import argparse
import math
from pathlib import Path
import struct
import zlib

ROOT = Path(__file__).resolve().parents[1]
DESTINATION = ROOT / "client/resources/spaces"
COLORS = [
    "000000", "55794a", "608650", "6b9257", "7c9b60", "4b6c43",
    "9da6a2", "aeb5ad", "87928d", "727e7a", "b2b9ae",
    "ad8056", "bd9162", "9a6c49", "80563d", "6d4936", "d2aa73",
    "343b45", "454f5a", "596571", "72828b", "25303d", "72bcc0",
    "a3ded0", "3e8a9d", "d6d5bd", "f0e9d0", "5f9a59", "3f7548",
    "88b46c", "bd7757", "8d523f", "e1b86c", "a86656", "292f36",
]


def png(width, height, pixels, colors=COLORS, alphas=None):
    def chunk(kind, value):
        return struct.pack(">I", len(value)) + kind + value + struct.pack(">I", zlib.crc32(kind + value))
    palette = b"".join(bytes.fromhex(color) for color in colors)
    raw = b"".join(b"\x00" + bytes(pixels[row * width:(row + 1) * width]) for row in range(height))
    return (b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", width, height, 8, 3, 0, 0, 0))
            + chunk(b"PLTE", palette) + chunk(b"tRNS", bytes(alphas) if alphas is not None else b"\x00" + b"\xff" * (len(colors) - 1))
            + chunk(b"IDAT", zlib.compress(raw, 9)) + chunk(b"IEND", b""))


class Sprite:
    def __init__(self, facing):
        self.facing = facing
        self.pixels = [0] * (128 * 112)

    def project(self, x, y, z):
        for _ in range(self.facing):
            x, y = -y, x
        return 64 + (x - y) * 32, 96 + (x + y) * 16 - z * 32

    def polygon(self, points, color):
        for y in range(max(0, math.floor(min(p[1] for p in points))),
                       min(112, math.ceil(max(p[1] for p in points)))):
            crossings = []
            for a, b in zip(points, points[1:] + points[:1]):
                if min(a[1], b[1]) <= y + .5 < max(a[1], b[1]):
                    crossings.append(a[0] + (y + .5 - a[1]) * (b[0] - a[0]) / (b[1] - a[1]))
            crossings.sort()
            for left, right in zip(crossings[::2], crossings[1::2]):
                for x in range(max(0, math.ceil(left - .5)), min(128, math.ceil(right - .5))):
                    self.pixels[y * 128 + x] = color

    def box(self, x0, y0, x1, y1, z0, height, top, side_x, side_y):
        # Rotate the world box first. The camera-facing sides remain consistently shaded.
        corners = [(x0, y0), (x1, y0), (x1, y1), (x0, y1)]
        for _ in range(self.facing):
            corners = [(-y, x) for x, y in corners]
        xa, xb = min(x for x, _ in corners), max(x for x, _ in corners)
        ya, yb = min(y for _, y in corners), max(y for _, y in corners)
        def p(x, y, z):
            return 64 + (x - y) * 32, 96 + (x + y) * 16 - z * 32
        z1 = z0 + height
        self.polygon([p(xb, ya, z0), p(xb, yb, z0), p(xb, yb, z1), p(xb, ya, z1)], side_x)
        self.polygon([p(xa, yb, z0), p(xb, yb, z0), p(xb, yb, z1), p(xa, yb, z1)], side_y)
        self.polygon([p(xa, ya, z1), p(xb, ya, z1), p(xb, yb, z1), p(xa, yb, z1)], top)

    def image(self):
        return png(128, 112, self.pixels)


def furniture(asset, facing):
    sprite = Sprite(facing)
    if asset == "desk":
        legs = [(x, y) for x in (-.35, 1.27) for y in (-.35, .27)]
        def depth(point):
            x, y = point
            for _ in range(facing):
                x, y = -y, x
            return x + y
        for x, y in sorted(legs, key=depth):
            sprite.box(x, y, x + .10, y + .10, 0, .66, 13, 15, 14)
        sprite.box(-.43, -.43, 1.43, .43, .66, .09, 12, 13, 14)
        # A visible grain line, baked into the miniature desktop rather than a large image.
        sprite.polygon([sprite.project(x, y, .755) for x, y in [(-.36, .12), (1.36, .12),
                                                               (1.36, .15), (-.36, .15)]], 11)
    elif asset == "chair":
        sprite.box(-.18, -.18, .18, .18, 0, .34, 17, 18, 21)
        sprite.box(-.34, -.32, .34, .34, .34, .11, 20, 19, 18)
        sprite.box(-.34, -.34, .34, -.21, .44, .65, 19, 18, 17)
    elif asset == "computer":
        sprite.box(-.18, -.13, .18, .15, 0, .06, 19, 18, 17)
        sprite.box(-.04, -.04, .04, .04, .05, .16, 20, 18, 17)
        sprite.box(-.39, -.10, .39, .04, .20, .57, 18, 17, 21)
        if facing in (0, 3):
            sprite.polygon([sprite.project(x, .047, z) for x, z in [(-.33, .28), (.33, .28),
                                                                 (.33, .70), (-.33, .70)]], 22)
            sprite.polygon([sprite.project(x, .049, z) for x, z in [(-.28, .56), (.15, .56),
                                                                 (.15, .62), (-.28, .62)]], 23)
        sprite.box(-.33, .18, .33, .40, 0, .04, 20, 18, 17)
    elif asset == "planter":
        sprite.box(-.19, -.19, .19, .19, 0, .27, 30, 31, 33)
        sprite.box(-.22, -.22, .22, .22, .24, .07, 32, 30, 31)
        sprite.box(-.09, -.08, .11, .09, .30, .35, 29, 27, 28)
        sprite.box(-.27, -.13, .07, .14, .43, .12, 29, 27, 28)
        sprite.box(-.05, -.15, .27, .08, .57, .12, 29, 27, 28)
    elif asset == "mug":
        sprite.box(-.13, -.13, .13, .13, 0, .25, 26, 25, 10)
        sprite.box(-.09, -.09, .09, .09, .25, .005, 15, 15, 15)
        sprite.box(.13, -.06, .24, .07, .07, .12, 26, 25, 10)
    elif asset == "mini-pc":
        sprite.box(-.22, -.17, .22, .17, 0, .16, 20, 18, 17)
        sprite.box(-.16, .171, .08, .18, .05, .025, 21, 21, 21)
        sprite.box(.13, .171, .17, .18, .06, .035, 22, 22, 22)
    elif asset == "pc-tower":
        sprite.box(-.18, -.23, .18, .23, 0, .61, 20, 18, 17)
        sprite.box(-.12, .231, .12, .24, .33, .19, 21, 21, 21)
        sprite.box(-.11, .241, .11, .25, .43, .025, 19, 19, 19)
        sprite.box(-.11, .241, .11, .25, .37, .025, 19, 19, 19)
        sprite.box(.07, .231, .12, .24, .08, .04, 22, 22, 22)
    elif asset == "headphones":
        sprite.box(-.23, -.12, -.13, .13, 0, .13, 20, 18, 21)
        sprite.box(.13, -.12, .23, .13, 0, .13, 20, 18, 21)
        sprite.box(-.18, -.15, -.12, -.07, .08, .13, 19, 18, 17)
        sprite.box(.12, -.15, .18, -.07, .08, .13, 19, 18, 17)
        sprite.box(-.18, -.15, .18, -.08, .20, .06, 19, 18, 17)
    elif asset == "succulent":
        sprite.box(-.16, -.16, .16, .16, 0, .18, 26, 25, 10)
        sprite.box(-.13, -.13, .13, .13, .18, .025, 15, 15, 15)
        sprite.box(-.20, -.07, .20, .07, .20, .08, 29, 27, 28)
        sprite.box(-.07, -.20, .07, .20, .20, .08, 29, 27, 28)
        sprite.box(-.10, -.10, .10, .10, .27, .13, 29, 27, 28)
    return sprite.image()


def terrain_color(kind, a, b):
    noise = (a * 37 + b * 19 + a * b * 3) % 7
    if kind == "grass":
        # A spatial hash avoids the polynomial's constant dark rows/columns.
        value = (a * 0x9e3779b9) ^ (b * 0x85ebca6b) ^ 0xc2b2ae35
        value = ((value ^ (value >> 16)) * 0x7feb352d) & 0xffffffff
        value = ((value ^ (value >> 15)) * 0x846ca68b) & 0xffffffff
        value ^= value >> 16
        return [1, 2, 2, 2, 3, 4, 5][value % 7]
    if kind == "stone":
        return 9 if a % 8 == 0 or (b + (a // 8) * 4) % 8 == 0 else [6, 7, 6, 8, 6, 7, 10][noise]
    return 14 if b % 4 == 0 or (a + (b // 4) * 5) % 16 == 0 else [11, 12, 11, 12, 13, 12, 16][noise]


def terrain(kind, variant="plain"):
    pixels = [terrain_color(kind, x // 2, y // 2) for y in range(32) for x in range(32)]
    def dab(x, y, color):
        for py in range(y, y + 2):
            for px in range(x, x + 2):
                if 0 <= px < 32 and 0 <= py < 32:
                    pixels[py * 32 + px] = color
    if variant == "tufts":
        for x, y in ((6, 10), (22, 6), (16, 24), (26, 26)):
            for dx, dy in ((-2, -4), (2, -4), (0, -2), (0, 0)):
                dab(x + dx, y + dy, 4 if dy < 0 else 1)
    elif variant == "clover":
        for x, y in ((8, 8), (22, 16), (12, 26)):
            for dx, dy in ((-2, -2), (2, -2), (-2, 2), (2, 2)):
                dab(x + dx, y + dy, 27)
            dab(x, y, 28)
    elif variant == "flowers":
        dab(16, 20, 28)
        for dx, dy in ((-2, 0), (2, 0), (0, -2), (0, 2)):
            dab(16 + dx, 16 + dy, 26)
        dab(16, 16, 32)
    return png(32, 32, pixels)


def natural_stone():
    # Seamless, softly weathered rock: mineral clouds with sharp grain and sparse flecks.
    # A local palette keeps every other asset byte-for-byte unchanged.
    colors = ["000000", "777975", "81837e", "8a8c86", "93958e", "9c9e96", "a7a89f", "b2b1a7"]

    def random(x, y, seed):
        value = (x * 0x9e3779b9) ^ (y * 0x85ebca6b) ^ seed
        value = ((value ^ (value >> 16)) * 0x7feb352d) & 0xffffffff
        value = ((value ^ (value >> 15)) * 0x846ca68b) & 0xffffffff
        return ((value ^ (value >> 16)) & 0xffff) / 65535

    def cloud(x, y, cells, seed):
        u, v = x * cells / 32, y * cells / 32
        ix, iy = math.floor(u), math.floor(v)
        fx, fy = u - ix, v - iy
        fx, fy = fx * fx * (3 - 2 * fx), fy * fy * (3 - 2 * fy)
        values = [random(a % cells, b % cells, seed)
                  for a, b in ((ix, iy), (ix + 1, iy), (ix, iy + 1), (ix + 1, iy + 1))]
        return ((values[0] * (1 - fx) + values[1] * fx) * (1 - fy)
                + (values[2] * (1 - fx) + values[3] * fx) * fy)

    pixels = []
    for y in range(32):
        for x in range(32):
            value = (.55 * cloud(x, y, 4, 0x13579) + .20 * cloud(x, y, 8, 0x24680)
                     + .25 * random(x, y, 0xabcde))
            # Sharp per-pixel mineral grains and occasional larger flecks break up the clouds.
            value += .36 * (random(x, y, 0x319af) - .5)
            fleck = random(x // 2, y // 2, 0x937bd)
            if fleck < .08:
                value -= .14
            elif fleck > .94:
                value += .14
            pixels.append(1 + max(0, min(6, int(value * 7))))
    return png(32, 32, pixels, colors)


def neon(pink=False):
    colors = ["000000", "4a163f", "ff44b8", "ffe1fb"] if pink else ["000000", "16444e", "27d9f5", "bdffff"]
    pixels = []
    for y in range(32):
        for x in range(32):
            edge = min(x, y, 31-x, 31-y)
            pixels.append(3 if edge == 0 else 2 if edge == 1 else 1)
    return png(32, 32, pixels, colors, [0, 60, 230, 255])


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--check", action="store_true", help="Check committed art without rewriting it")
    arguments = parser.parse_args()
    files = {f"ground-{kind}.png": terrain(kind) for kind in ("grass", "stone", "wood")}
    files["ground-natural-stone.png"] = natural_stone()
    files["ground-neon-cyan.png"] = neon()
    files["ground-neon-pink.png"] = neon(True)
    for variant in ("tufts", "clover", "flowers"):
        files[f"ground-grass-{variant}.png"] = terrain("grass", variant)
    for asset in ("desk", "chair", "computer", "planter", "mug", "mini-pc", "pc-tower", "headphones", "succulent"):
        for facing in range(1 if asset in ("planter", "succulent") else 4):
            files[f"{asset}-{facing}.png"] = furniture(asset, facing)
    if not arguments.check:
        DESTINATION.mkdir(parents=True, exist_ok=True)
    expected = set(files)
    extra = {path.name for path in DESTINATION.glob("*.png")} - expected
    if extra:
        raise SystemExit(f"Unexpected assets: {', '.join(sorted(extra))}")
    for name, data in files.items():
        path = DESTINATION / name
        if arguments.check:
            if not path.exists() or path.read_bytes() != data:
                raise SystemExit(f"Asset differs: {path}")
        else:
            path.write_bytes(data)
    print(f"{'Checked' if arguments.check else 'Wrote'} {len(files)} original indexed PNGs; "
          f"{sum(map(len, files.values())):,} bytes total")


if __name__ == "__main__":
    main()
