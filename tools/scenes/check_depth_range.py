"""Takes pictures of the depth_range scenario and counts the pixels drawn wrongly.

    python tools/scenes/check_depth_range.py [--sandbox build/release/bin/sandbox.exe]
                                             [--near METRES] [--out FOLDER]

Prints the share of wrong pixels for each gap (rows) and distance (columns), then the slabs'
from several heights and places. Exits with 1 if there are any on the slabs, or where the depth buffer
should tell the plates apart (LIMITS). Needs a GPU, numpy and Pillow. make_depth_range.py says what is in the scenario.
"""

import argparse
import subprocess
import sys
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

import numpy as np
from PIL import Image

from make_depth_range import DISTANCES, GAPS, cell

ROOT = Path(__file__).resolve().parents[2]
HEIGHTS = {"slab": [2.0, 30.0, 500.0], "great slab": [5000.0, 50000.0]}  # above it, metres
# Beside the middle and turned, by shares of the height: from one place a wrong sum can come
# out right by luck.
PLACES = [(0.0, 0.0), (0.31, 0.2), (-0.17, 0.45), (0.73, -0.3), (-0.42, -0.55)]
# The smallest gap that must come out right, as a share of the distance: for plates that face
# the camera, what a float's 24 bits allow. A tilted plate's corners are moved to the GPU's
# grid of 1/256 pixel, and its surface with them, by tan(20 degrees) / 256 of a pixel's angle:
# 2e-6 at 720 lines.
LIMITS = (3e-7, 1e-5)


def picture(args, name: str, frame: str, eye: str) -> np.ndarray:
    file = args.out / f"{name}.png"
    file.unlink(missing_ok=True)
    command = [str(args.sandbox), "--scenario",
               str(ROOT / "assets/scenarios/depth_range.scenario.json"), "--camera-frame", frame,
               "--eye", eye, "--no-ui", "--no-debug-draw",
               "--no-hot-reload", "--frames", "30", "--screenshot", str(file)]
    if args.near:
        command += ["--near", args.near]
    done = subprocess.run(command, cwd=args.sandbox.parent, capture_output=True, text=True,
                          timeout=60)
    if not file.exists():
        sys.exit(f"no picture:\n{done.stdout}{done.stderr}")
    return np.asarray(Image.open(file).convert("RGB")).astype(int)


def main() -> None:
    parser = argparse.ArgumentParser()
    parser.add_argument("--sandbox", type=Path, default=ROOT / "build/release/bin/sandbox.exe")
    parser.add_argument("--near", default="")
    parser.add_argument("--out", type=Path, default=ROOT / "build/depth_range")
    args = parser.parse_args()
    args.sandbox, args.out = args.sandbox.resolve(), args.out.resolve()
    args.out.mkdir(parents=True, exist_ok=True)
    failed = False

    # Three at a time: each is a program of its own, mostly waiting for its start.
    with ThreadPoolExecutor(3) as pool:
        bench = pool.submit(picture, args, "bench", "bench", "0,0,0,0,0,-1")
        slabs = {(frame, eye): [
            pool.submit(picture, args, f"{frame.replace(' ', '_')}_{eye:g}_{index}", frame,
                        f"{eye * aside},{eye},0,{eye * (aside + turn)},{eye * 0.8},{-eye}")
            for index, (aside, turn) in enumerate(PLACES)]
            for frame, heights in HEIGHTS.items() for eye in heights}

    image = bench.result()
    height, width, _ = image.shape
    scale = height / 2 / np.tan(np.radians(30))  # pixels per unit of slope
    print("wrong pixels, % of a green plate (. none, - not drawn); facing | tilted")
    print("gap      " + "".join(f"{d:^10.0e}" for d in DISTANCES))
    for row, gap in enumerate(GAPS):
        line = f"{gap:<9.0e}"
        for column in range(len(DISTANCES)):
            shares = []
            for side, limit in zip((-1, 1), LIMITS):
                x, y = cell(column, row)
                left = width / 2 + (x + side * 0.026 - 0.013) * scale
                top = height / 2 - (y + 0.045) * scale
                part = image[round(top):round(top + 0.09 * scale),
                             round(left):round(left + 0.026 * scale)]
                red = (part[..., 0] > 150) & (part[..., 1] < 120)
                green = (part[..., 1] > 150) & (part[..., 0] < 120)
                if green.mean() + red.mean() < 0.8:
                    shares.append("-")
                    failed = True
                    continue
                shares.append(f"{100 * red.mean():.0f}" if red.any() else ".")
                failed |= bool(red.any()) and gap >= limit
            line += f"{'|'.join(shares):^10}"
        print(line)

    for (frame, eye), pictures in slabs.items():
        wrong = []
        for image in (done.result() for done in pictures):
            blue = (image[..., 2] > 150) & (image[..., 0] < 100)
            green = (image[..., 1] > 150) & (image[..., 0] < 100)
            wrong.append(int(blue.sum()))
            failed |= bool(blue.any()) or not green.any()
        print(f"{frame} from {eye:g} m: wrong pixels {wrong}")
    sys.exit(1 if failed else 0)


if __name__ == "__main__":
    main()
