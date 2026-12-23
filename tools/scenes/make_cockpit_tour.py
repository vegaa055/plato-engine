"""Makes Milestone 6's trip: from a cockpit to the real solar system to colliding galaxies.

    python tools/scenes/make_cockpit_tour.py

- assets/sandbox/prefabs/cockpit.prefab.json: a small ship, open above the pilot, with parts
  from 9 m long to half a millimetre high.
- assets/scenarios/cockpit.scenario.json: real_solar_system.scenario.json, with that ship 400
  km over the Earth's day side, orbits drawn, and invented ground on the Earth
  (terrain.terra): its place, size, date and turning are real, its continents are not.
- assets/sandbox/tours/cockpit_to_galaxy.tour.json: the camera's path.
"""

import json
import math
from pathlib import Path

ASSETS = Path(__file__).resolve().parents[2] / "assets"
EARTH_GM, EARTH_RADIUS = 3.98600435507e14, 6.371e6
ALTITUDE = 400e3
FROM_NOON = 50.0  # degrees along its orbit past the point under the Sun
NOSE_DOWN = 30.0


def axis_angle(axis, degrees):
    half = math.radians(degrees) / 2
    return [math.cos(half)] + [math.sin(half) * a for a in axis]


def times(a, b):
    """The turn b, then a. Quaternions are w, x, y, z."""
    aw, ax, ay, az = a
    bw, bx, by, bz = b
    return [aw * bw - ax * bx - ay * by - az * bz, aw * bx + ax * bw + ay * bz - az * by,
            aw * by - ax * bz + ay * bw + az * bx, aw * bz + ax * by - ay * bx + az * bw]


def rounded(values, digits=9):
    return [round(v, digits) + 0.0 for v in values]


def part(name, mesh, material, tint, position, scale, turn=None):
    transform = {"position": rounded(position, 5), "scale": rounded(scale, 5)}
    if turn:
        transform["rotation"] = rounded(turn)
    return {"name": name, "components": {
        "plato.Transform": transform,
        "sandbox.Model": {"mesh": f"sandbox.meshes.{mesh}",
                          "material": f"sandbox.materials.{material}", "tint": tint}}}


def ship():
    """In metres: +x right, +y up, -z ahead. The pilot's eye is at (0, 1.15, 0.3)."""
    grey, dark, white = [0.35, 0.37, 0.4], [0.05, 0.055, 0.065], [0.85, 0.86, 0.9]
    orange, black = [0.9, 0.35, 0.08], [0.015, 0.015, 0.02]
    x = [1, 0, 0]
    parts = [
        part("floor", "box", "plastic", dark, [0, -0.04, 0.2], [1.7, 0.08, 2.6]),
        part("left side", "box", "station", grey, [-0.86, 0.36, 0.2], [0.08, 0.72, 2.6]),
        part("right side", "box", "station", grey, [0.86, 0.36, 0.2], [0.08, 0.72, 2.6]),
        part("left sill", "box", "plastic", dark, [-0.84, 0.735, 0.2], [0.16, 0.05, 2.6]),
        part("right sill", "box", "plastic", dark, [0.84, 0.735, 0.2], [0.16, 0.05, 2.6]),
        part("bulkhead", "box", "station", grey, [0, 0.45, 1.5], [1.8, 1.0, 0.08]),
        part("seat", "box", "plastic", [0.12, 0.1, 0.09], [0, 0.3, 0.45], [0.55, 0.14, 0.55]),
        part("seat back", "box", "plastic", [0.12, 0.1, 0.09], [0, 0.65, 0.8],
             [0.52, 0.75, 0.12], axis_angle(x, 8)),
        part("nose", "box", "station", white, [0, 0.18, -2.0], [1.3, 0.44, 1.9]),
        part("nose tip", "box", "station", white, [0, 0.12, -3.25], [0.8, 0.3, 0.7]),
        part("body", "box", "station", white, [0, 0.3, 5.0], [2.2, 1.5, 6.9]),
        part("left tank", "cylinder", "gold", [1, 0.8, 0.45], [-1.65, 0.1, 5.2],
             [0.95, 5.2, 0.95], axis_angle(x, 90)),
        part("right tank", "cylinder", "gold", [1, 0.8, 0.45], [1.65, 0.1, 5.2],
             [0.95, 5.2, 0.95], axis_angle(x, 90)),
        part("left panel", "box", "plastic", [0.03, 0.05, 0.16], [-6.2, 0.5, 6.6],
             [7.4, 0.05, 2.0]),
        part("right panel", "box", "plastic", [0.03, 0.05, 0.16], [6.2, 0.5, 6.6],
             [7.4, 0.05, 2.0]),
        part("engine", "cylinder", "engine", [0.3, 0.3, 0.33], [0, 0.3, 8.9], [1.3, 1.0, 1.3],
             axis_angle(x, 90)),
        # The window's posts, and the hoop over the pilot's head: the view leaves under it.
        part("left post", "box", "station", dark, [-0.78, 1.14, -0.72], [0.045, 0.95, 0.045],
             axis_angle(x, 28)),
        part("right post", "box", "station", dark, [0.78, 1.14, -0.72], [0.045, 0.95, 0.045],
             axis_angle(x, 28)),
        part("top bar", "box", "station", dark, [0, 1.56, -0.5], [1.6, 0.045, 0.045]),
    ]
    # The panel: tilted to face the eye. What is on it is placed along it: u right, v up it,
    # both metres from its middle, and w out of it.
    middle, tilt = (0.0, 0.70, -0.62), -52.0
    turn = axis_angle(x, tilt)
    c, s = math.cos(math.radians(tilt)), math.sin(math.radians(tilt))

    def on_panel(name, mesh, material, tint, u, v, w, scale, stand=False):
        position = [middle[0] + u, middle[1] + c * v - s * w, middle[2] + s * v + c * w]
        # A cylinder's axis is y: stood up out of the panel.
        return part(name, mesh, material, tint, position, scale,
                    times(turn, axis_angle(x, 90)) if stand else turn)

    parts.append(on_panel("panel", "box", "plastic", dark, 0, 0, -0.02, [1.6, 0.44, 0.04]))
    screens = [("left", -0.46, [0.05, 0.5, 0.3]), ("middle", 0.0, [0.1, 0.4, 0.75]),
               ("right", 0.46, [0.75, 0.4, 0.06])]
    for name, u, light in screens:
        parts.append(on_panel(f"{name} screen", "box", "signal", [k * 0.12 for k in light], u,
                              0.055, 0.001, [0.4, 0.25, 0.002]))
        for line in range(7):  # half a millimetre proud of the glass
            width = 0.33 * (0.35 + 0.65 * abs(math.sin(2.1 * line + 7 * u + 1)))
            parts.append(on_panel(f"{name} screen line {line + 1}", "box", "signal", light,
                                  u - 0.17 + width / 2, 0.15 - 0.032 * line, 0.00225,
                                  [width, 0.006, 0.0005]))
    for i in range(18):
        u = -0.68 + 0.08 * i
        lit = [[0.1, 0.9, 0.25], [1.0, 0.55, 0.05], white][(i * 5) % 3]
        parts.append(on_panel(f"button {i + 1}", "box", "plastic", [0.3, 0.31, 0.33], u, -0.115,
                              0.004, [0.022, 0.014, 0.008]))
        parts.append(on_panel(f"button {i + 1} light", "box", "signal", lit, u, -0.098, 0.0005,
                              [0.004, 0.004, 0.001]))
        parts.append(on_panel(f"switch {i + 1}", "cylinder", "station", white, u, -0.165, 0.009,
                              [0.006, 0.018, 0.006], stand=True))
    # Warning stripes along the sills, 2 cm apart.
    for i in range(24):
        for side in (-1, 1):
            parts.append(part(f"stripe {2 * i + (side > 0) + 1}", "box", "plastic",
                              orange if i % 2 else black, [0.84 * side, 0.7605, -1.0 + 0.04 * i],
                              [0.03, 0.001, 0.02]))
    parts.append(part("stick", "cylinder", "plastic", black, [0.32, 0.52, 0.1],
                      [0.03, 0.28, 0.03]))
    parts.append(part("stick top", "icosphere", "plastic", orange, [0.32, 0.67, 0.1],
                      [0.045, 0.045, 0.045]))
    return parts


def laid_out(value, indent=0, used=0):
    """JSON, with what fits on a line on one line."""
    line = json.dumps(value)
    if not isinstance(value, (dict, list)) or not value or indent + used + len(line) <= 98:
        return line
    pad = " " * (indent + 2)
    if isinstance(value, dict):
        parts = [f"{json.dumps(k)}: " + laid_out(v, indent + 2, len(k) + 4)
                 for k, v in value.items()]
    else:
        parts = [laid_out(v, indent + 2) for v in value]
    ends = "{}" if isinstance(value, dict) else "[]"
    return ends[0] + "\n" + pad + (",\n" + pad).join(parts) + "\n" + " " * indent + ends[1]


def write(path, value):
    text = laid_out(value)
    assert json.loads(text) == value
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(text + "\n", encoding="utf-8", newline="\n")
    print(path.relative_to(ASSETS.parent), len(text) // 1024, "KB")


def scenario():
    world = json.loads((ASSETS / "scenarios/real_solar_system.scenario.json").read_text("utf-8"))
    world["$id"] = "scenarios.cockpit"
    world["duration"], world["tick"], world["record"]["every"] = 86400, 60, 3600
    world["record"]["bodies"].append("ship")
    entities = world["world"]["entities"]
    entities[0]["components"]["sandbox.Environment"]["def"] = "sandbox.cockpit_sky"
    for body in entities[1]["children"]:
        components = body["components"]
        components.pop("sandbox.Traced", None)
        if body["name"] == "Moon":
            components["sandbox.OrbitLine"] = {"around": "Earth", "color": [0.5, 0.5, 0.55]}
        elif body["name"] != "Sun":
            tint = body["children"][0]["components"]["sandbox.Model"]["tint"]
            if body["name"] == "Earth":
                tint = [0.35, 0.55, 1.0]  # its ground is darker: the blue is its air's
            components["sandbox.OrbitLine"] = {
                "around": "Sun", "color": [round(0.25 + 0.6 * k, 2) for k in tint]}
        if body["name"] != "Earth":
            continue
        ground = body["children"][0]["components"]
        ground["plato.Transform"] = {}
        ground["sandbox.Terrain"] = {"terrain": "terrain.terra"}
        # The ground is not drawn from far off; a ball inside it still is.
        model = ground.pop("sandbox.Model")
        body["children"].append({"name": "Earth from afar", "components": {
            "plato.Transform": {"scale": [2 * 6.3e6] * 3}, "sandbox.Model": model}})
        angle = math.radians(FROM_NOON)
        up = [math.cos(angle), 0.0, -math.sin(angle)]
        # Axes: up away from the Earth, ahead along the orbit, then the nose down.
        ahead = [-math.sin(angle), 0.0, -math.cos(angle)]
        right = [ahead[1] * up[2] - ahead[2] * up[1], ahead[2] * up[0] - ahead[0] * up[2],
                 ahead[0] * up[1] - ahead[1] * up[0]]
        m = [right, up, [-k for k in ahead]]  # columns
        w = math.sqrt(max(0.0, 1 + m[0][0] + m[1][1] + m[2][2])) / 2
        turn = [w, (m[1][2] - m[2][1]) / (4 * w), (m[2][0] - m[0][2]) / (4 * w),
                (m[0][1] - m[1][0]) / (4 * w)]
        turn = times(turn, axis_angle([1, 0, 0], -NOSE_DOWN))
        body["children"].append({"name": "Earth, noon ahead", "components": {
            "plato.Transform": {},
            "plato.ReferenceFrame": {},
            "plato.InitialEphemeris": {"body": "Earth", "relative_to": "Earth",
                                       "facing": "Sun"}},
            "children": [{"name": "ship", "prefab": "sandbox.prefabs.cockpit", "components": {
                "plato.Transform": {"rotation": rounded(turn)},
                "plato.ReferenceFrame": {"extent": 1000},
                "sandbox.OrbitLine": {"color": [0.95, 0.75, 0.4]},
                "plato.Orbit": {"gm": EARTH_GM, "elements": {
                    "semi_major_axis": EARTH_RADIUS + ALTITUDE,
                    "mean_anomaly": round(angle, 9)}}}}]})
    # The two frames' +x point at each other's middle, so a heading here is 180 degrees from the
    # same one there, whatever the date.
    entities[1]["children"].append({"name": "Sun, Earth ahead", "components": {
        "plato.Transform": {},
        "plato.ReferenceFrame": {},
        "plato.InitialEphemeris": {"body": "Sun", "facing": "Earth"}}})
    return world


def tour():
    def stop(at, frame, distance, heading, pitch, time_scale=1, caption="", look_at=None):
        value = {"at": at, "frame": frame, "distance": distance, "heading": heading,
                 "pitch": pitch, "time_scale": time_scale, "caption": caption}
        if look_at:
            value["look_at"] = look_at
        return value

    # From the eye, 12 degrees down: 0.9 m ahead.
    seat = [0, round(1.15 - 0.9 * math.sin(math.radians(12)), 4),
            round(0.3 - 0.9 * math.cos(math.radians(12)), 4)]
    noon, sun = "Earth, noon ahead", "Sun, Earth ahead"
    solar = [
        stop(0, "ship", 0.9, 0, -12, 1, "A cockpit, 400 km over the Earth", seat),
        stop(4, "ship", 0.9, 0, -12, 1, "A cockpit, 400 km over the Earth", seat),
        stop(11, "ship", 28, -28, -14, 1, "The ship", [0, 0.4, 3]),
        stop(18, "ship", 6000, -28, -16, 1, "Its orbit", [0, 0.4, 3]),
        stop(27, noon, 5e7, 215, -24, 60, "The Earth"),
        stop(34, noon, 1.6e9, 220, -35, 40000, "The Moon's orbit"),
        stop(36, noon, 8e9, 222, -36, 100000, "On to the Sun"),
        stop(41, sun, 9e11, 50, -48, 250000, "The Sun and the planets"),
        stop(48, sun, 1.5e13, 60, -52, 1000000, "The solar system"),
        stop(55, sun, 6e14, 65, -50, 1000000, "The Sun, a star among others"),
    ]
    galaxies = [
        stop(0, "galaxies", 5, 30, -14, 1, "Two galaxies, 136,000 particles", [-65, 0, 18]),
        stop(5, "galaxies", 30, 20, -20, 1, "Two galaxies, 136,000 particles", [-55, 0, 15]),
        stop(16, "galaxies", 230, 0, -32, 3, "Colliding"),
        stop(45, "galaxies", 330, -50, -28, 4, "One galaxy"),
    ]
    return {"$type": "sandbox.Tour@1", "$id": "sandbox.tours.cockpit_to_galaxy", "stages": [
        {"scenario": "scenarios.cockpit", "today": True, "fade_in": 1, "fade_out": 2, "stops": solar},
        {"scenario": "scenarios.galaxy_collision", "fade_in": 2.5, "measured": False,
         "stops": galaxies}]}


def main():
    sky = json.loads((ASSETS / "sandbox/real_sky.env.json").read_text("utf-8"))
    sky["$id"] = "sandbox.cockpit_sky"
    sky["lighting"]["fill_color"] = [0.012, 0.014, 0.018]
    sky["lighting"]["ambient"] = [0.016, 0.018, 0.022]
    sky["lighting"]["shadows"] = {"enabled": True, "distance": 40, "cascades": 4}
    write(ASSETS / "sandbox/cockpit_sky.env.json", sky)
    write(ASSETS / "sandbox/meshes/cylinder.shape.json", {
        "$type": "plato.Shape@1", "$id": "sandbox.meshes.cylinder", "kind": "cylinder",
        "size": [1, 1, 1], "detail": 32, "flat": False, "color": [1, 1, 1]})
    write(ASSETS / "sandbox/meshes/icosphere.shape.json", {
        "$type": "plato.Shape@1", "$id": "sandbox.meshes.icosphere", "kind": "icosphere",
        "size": [1, 1, 1], "detail": 3, "flat": False, "color": [1, 1, 1]})
    write(ASSETS / "sandbox/prefabs/cockpit.prefab.json", {
        "$type": "plato.Prefab@1", "$id": "sandbox.prefabs.cockpit",
        "root": {"name": "ship", "components": {"plato.Transform": {}}, "children": ship()}})
    write(ASSETS / "scenarios/cockpit.scenario.json", scenario())
    write(ASSETS / "sandbox/tours/cockpit_to_galaxy.tour.json", tour())


if __name__ == "__main__":
    main()
