"""Makes assets/scenarios/depth_range.scenario.json: what the depth buffer must get right.

    python tools/scenes/make_depth_range.py

In the frame "bench", 1 AU from the root's origin, seen from its origin along -z:

- A column for every power of ten from 1 mm to 1 AU. Everything in it is scaled by its
  distance, so all columns look the same.
- A row for every gap: a green plate, and a red one behind it by that fraction of the
  distance. No red may show inside a green plate. Each pair is there twice: facing the
  camera on the left, tilted on the right.

In the frames "slab" (20 km across) and "great slab" (20,000 km), a flat slab of two
triangles a side, with boxes sunk half way into it at every distance: no blue (their lower
halves) may show through. A triangle's corners reach the GPU as floats, so its surface is off
by some 1e-8 of its size, wherever the camera is: the great slab, two triangles for a whole
planet, is only right from kilometres up (which is why terrain is drawn in patches).

tools/scenes/check_depth_range.py takes the pictures and counts the wrong pixels.
"""

import json
from pathlib import Path

AU = 1.495978707e11
DISTANCES = [10.0**k for k in range(-3, 11)] + [AU]
GAPS = [1e-3, 1e-4, 1e-5, 1e-6, 3e-7, 1e-7]
GREEN, RED, BLUE = [0.05, 0.9, 0.1], [1, 0.02, 0.02], [0.05, 0.1, 1]
TILT = [0.984807753012208, 0.17364817766693033, 0.0, 0.0]  # 20 degrees about x: w, x, y, z


def cell(column: int, row: int) -> tuple[float, float]:
    """The middle of a pair, as slopes from the line of sight."""
    return -0.91 + 1.82 * column / (len(DISTANCES) - 1), 0.45 - 0.18 * row


def model(position, scale, tint, rotation=None):
    transform = {"position": position, "scale": scale}
    if rotation:
        transform["rotation"] = rotation
    return {
        "components": {
            "plato.Transform": transform,
            "sandbox.Model": {
                "mesh": "sandbox.meshes.box",
                "material": "sandbox.materials.signal",
                "tint": tint,
            },
        }
    }


def bench() -> list:
    plates = []
    for column, distance in enumerate(DISTANCES):
        for row, gap in enumerate(GAPS):
            x, y = cell(column, row)
            for side, tilt in ((-1, None), (1, TILT)):
                centre = [distance * (x + side * 0.026), distance * y, -distance]
                # Straight behind it as the camera sees it, so farther by the same share.
                behind = [value * (1 + gap) for value in centre]
                size = [distance * 0.036, distance * 0.11, distance * 1e-9]
                green = model(centre, size, GREEN, tilt)
                red = model(behind, size, RED, tilt)
                # Drawn before the green plate and after it: whoever wins a tie, it shows.
                plates += [red, green, red]
    return plates


def slab(half: float) -> list:
    boxes = [model([0, -0.5, 0], [2 * half, 1, 2 * half], [0.35, 0.35, 0.35])]
    for k in range(13):
        distance = 3.0 * 10 ** (k / 2)
        if distance > half / 2:
            break
        for side, x in enumerate((-0.35, 0.1, 0.55)):
            size = 0.05 * distance
            place = [distance * (x + 0.02 * k), 0, -distance]
            boxes.append(model([place[0], size / 4, place[2]], [size, size / 2, size], GREEN))
            # Its top a little below the slab's: level with it, neither would be right.
            boxes.append(model([place[0], -size * 0.27, place[2]], [size, size / 2, size], BLUE))
    return boxes


def frame(name, position, extent, children):
    return {
        "name": name,
        "components": {
            "plato.Transform": {"position": position},
            "plato.ReferenceFrame": {"extent": extent},
        },
        "children": children,
    }


def main() -> None:
    scenario = {
        "$type": "plato.Scenario@1",
        "$id": "scenarios.depth_range",
        "duration": 1,
        "world": {
            "entities": [
                frame("bench", [AU, 0, 0], 0, bench()),
                frame("slab", [0, AU, 0], 0, slab(1e4)),
                frame("great slab", [0, 0, AU], 0, slab(1e7)),
            ]
        },
    }
    out = Path(__file__).resolve().parents[2] / "assets/scenarios/depth_range.scenario.json"
    # An entity a line: short enough to read, and a change shows as one line.
    entities = []
    for entity in scenario["world"]["entities"]:
        children = entity.pop("children")
        head = json.dumps(entity)[:-1]
        entities.append(head + ', "children": [\n  ' + ",\n  ".join(map(json.dumps, children)) + "\n]}")
    scenario["world"]["entities"] = []
    text = json.dumps(scenario, indent=2).replace(
        '"entities": []', '"entities": [\n' + ",\n".join(entities) + "\n]")
    json.loads(text)
    out.write_text(text + "\n", encoding="utf-8", newline="\n")
    print(out)


if __name__ == "__main__":
    main()
