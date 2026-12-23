"""Looks for jitter along the tour from a cockpit to the galaxies, in pictures from the GPU.

    python tools/scenes/check_tour_jitter.py [folder of the sandbox]

At moments all along it, the sandbox saves some frames with the camera so little further on in
each that nothing moves by more than a fraction of a pixel in all. An edge may then cross a
pixel once: its colour changes, and stays. Where it changes and changes back, something shook.
How far: of the pixels along edges, the part that did is about the wobble in pixels. GPUs round
places on the screen to 1/256 pixel, so it is never quite 0. The same frames in a shuffled
order are the control: they shake, and it must show.

In the cockpit the camera also stands still while the ship flies on, 128 m a tick: there not
one pixel of the ship may change at all. (Without bloom: with it, the light of the ground that
rushes by falls on the panel too.)

Needs a GPU and Pillow. Exit code 0: no jitter found.
"""

import random
import subprocess
import sys
import tempfile
import time
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

from PIL import Image, ImageChops

ROOT = Path(__file__).resolve().parents[2]
# Seconds into the tour, and what is seen there.
MOMENTS = [(5.5, "in the cockpit"), (8, "leaving it"), (11, "the ship"), (15, "300 m off"),
           (20, "50 km off"), (22.5, "the ground"), (27, "the Earth"), (30.5, "far from it"),
           (34, "the Moon's orbit"), (38, "on to the Sun"), (41, "the inner planets"),
           (47, "the planets"), (52, "far out"), (58, "in a galaxy"), (62, "leaving it"),
           (67, "two galaxies")]
FRAMES = 10
STEP = 1e-4  # s of the tour: a zoom by e in a second moves the picture's edge 0.06 px
CHANGE = 10  # of 255: smaller ones are shading, not edges
ALLOWED = 1 / 100  # px


def record(sandbox, folder, at, frames, step, ticks=0, *more):
    command = [str(sandbox / "sandbox.exe"), "--tour", "--tour-from", str(at), "--tour-record",
               f"{folder},{frames},{step},{ticks}", "--date", "2026-12-22", "--no-ui",
               "--no-vsync", "--no-hot-reload", *more]
    done = subprocess.run(command, cwd=sandbox, capture_output=True, text=True, timeout=100)
    names = sorted(folder.glob("frame_*.png"))
    if done.returncode or len(names) != frames:
        sys.exit(f"{len(names)} of {frames} frames at {at} s:\n{done.stderr[-2000:]}")
    return [Image.open(name).convert("RGB") for name in names]


def greater(image, limit):
    """255 where any channel is above the limit."""
    r, g, b = image.split()
    most = ImageChops.lighter(ImageChops.lighter(r, g), b)
    return most.point(lambda v: 255 if v > limit else 0)


def flips(frames):
    """Pixels that change and change back, whether at once or some frames later."""
    found = Image.new("L", frames[0].size)
    low = high = frames[0]
    fell = rose = Image.new("RGB", frames[0].size)
    for now in frames[1:]:
        # Up from the lowest so far after having come down to it, or the other way round.
        rose_now = ImageChops.subtract(now, low)
        fell_now = ImageChops.subtract(high, now)
        after_fall = ImageChops.multiply(rose_now.point(lambda v: 255 if v > CHANGE else 0), fell)
        after_rise = ImageChops.multiply(fell_now.point(lambda v: 255 if v > CHANGE else 0), rose)
        found = ImageChops.lighter(found, greater(ImageChops.add(after_fall, after_rise), 0))
        rose = ImageChops.lighter(rose, rose_now.point(lambda v: 255 if v > CHANGE else 0))
        fell = ImageChops.lighter(fell, fell_now.point(lambda v: 255 if v > CHANGE else 0))
        low, high = ImageChops.darker(low, now), ImageChops.lighter(high, now)
    return found.histogram()[255]


def edges(frame):
    """How many pixels differ from the one beside or below them."""
    across = ImageChops.difference(frame, ImageChops.offset(frame, 1, 0))
    down = ImageChops.difference(frame, ImageChops.offset(frame, 0, 1))
    return greater(ImageChops.lighter(across, down), CHANGE).histogram()[255]


def main():
    sandbox = Path(sys.argv[1]) if len(sys.argv) > 1 else ROOT / "build/release/bin"
    start, bad = time.time(), []
    with tempfile.TemporaryDirectory() as temporary:
        def look(moment):
            at, what = moment
            folder = Path(temporary) / str(at)
            folder.mkdir()
            frames = record(sandbox, folder, at, FRAMES, STEP)
            shuffled = frames[:]
            random.Random(6).shuffle(shuffled)
            changed = greater(ImageChops.difference(frames[0], frames[-1]), CHANGE)
            return (at, what, edges(frames[0]), changed.histogram()[255], flips(frames),
                    flips(shuffled))

        with ThreadPoolExecutor(3) as pool:  # sandboxes at once
            flying = pool.submit(record, sandbox, Path(temporary), 1, 8, 0, 1, "--no-bloom")
            results = list(pool.map(look, MOMENTS))
            standing = flying.result()
    print("   s  seen               edges  moved  shook  shuffled  wobble, px")
    for at, what, edge, moved, shook, shuffled in results:
        wobble = shook / max(edge, 1)
        wrong = wobble > ALLOWED
        bad += [what] if wrong else []
        print(f"{at:5} {what:17} {edge:6} {moved:6} {shook:6} {shuffled:9} {wobble:11.4f}"
              f"{'  JITTER' if wrong else ''}")
    if sum(r[5] for r in results) < 10 * max(1, sum(r[4] for r in results)):
        bad.append("the control: shuffled frames should shake far more")

    # The panel fills the lower half of the picture, but for the ground at its edges.
    box = (200, 420, 1080, 640)
    changed = sum(greater(ImageChops.difference(standing[0].crop(box), frame.crop(box)),
                          0).histogram()[255] for frame in standing[1:])
    beyond = greater(ImageChops.difference(standing[0], standing[-1]), 0).histogram()[255]
    print(f"standing still in the flying ship: {changed} pixels of the panel changed, "
          f"{beyond} of the ground beyond")
    if changed or not beyond:
        bad.append("the panel, standing still")
    print(f"{time.time() - start:.0f} s;", "wrong: " + ", ".join(bad) if bad else "no jitter")
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main())
