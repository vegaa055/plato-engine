"""Takes a picture of the white_room scenario and measures how far its spheres can be seen.

    python tools/scenes/check_materials.py [--sandbox build/release/bin/sandbox.exe]
                                           [--out FOLDER]

Prints, for each sphere, the light it gives back as a share of what it gets, on average and
where that is farthest from 1. Exits with 1 if any is off by more than 2%. Needs a GPU, numpy
and Pillow. make_materials.py makes the scene, and says why this must hold.
"""

import argparse
import subprocess
import sys
from pathlib import Path

import numpy as np
from PIL import Image

from make_materials import EYE, places

ROOT = Path(__file__).resolve().parents[2]
SCENARIO = ROOT / "assets/scenarios/white_room.scenario.json"


def main() -> None:
    parser = argparse.ArgumentParser()
    parser.add_argument("--sandbox", type=Path, default=ROOT / "build/release/bin/sandbox.exe")
    parser.add_argument("--out", type=Path, default=ROOT / "build/materials")
    args = parser.parse_args()
    args.out.mkdir(parents=True, exist_ok=True)
    file = args.out.resolve() / "white_room.png"
    file.unlink(missing_ok=True)
    sandbox = args.sandbox.resolve()
    done = subprocess.run([str(sandbox), "--scenario", str(SCENARIO), "--eye", EYE, "--no-ui",
                           "--no-debug-draw", "--no-hot-reload", "--frames", "30",
                           "--screenshot", str(file)],
                          cwd=sandbox.parent, capture_output=True, text=True, timeout=60)
    if not file.exists():
        sys.exit(f"no picture:\n{done.stdout}{done.stderr}")
    if "[error]" in done.stderr or "[warn ]" in done.stderr:
        sys.exit(f"the sandbox complained:\n{done.stderr}")

    shown = np.asarray(Image.open(file).convert("RGB")).astype(float) / 255
    light = np.where(shown <= 0.04045, shown / 12.92, ((shown + 0.055) / 1.055) ** 2.4).mean(-1)
    height, width = light.shape
    around = light[: height // 12].mean()
    if not 0.35 < around < 0.45:
        sys.exit(f"the room should be 0.4 bright, not {around:.3f}")
    scale = height / 2 / np.tan(np.radians(30)) / float(EYE.split(",")[2])  # pixels per metre
    # Averages of 3 x 3 pixels: one alone is off by up to 1% from the dither.
    smooth = sum(np.roll(light, (y, x), (0, 1)) for y in (-1, 0, 1) for x in (-1, 0, 1)) / 9
    failed = False
    rows, columns = np.mgrid[:height, :width]
    for name, x, y in [*places(), ("sandbox.materials.chalk", 0.0, 2.1)]:
        away = np.hypot(columns - width / 2 - x * scale, rows - height / 2 + y * scale)
        share = smooth[away < 0.52 * scale] / around
        worst = share[np.abs(share - 1).argmax()]
        failed |= abs(worst - 1) > 0.02
        print(f"{name:<36} {share.mean():.3f}  farthest {worst:.3f}")
    sys.exit(1 if failed else 0)


if __name__ == "__main__":
    main()
