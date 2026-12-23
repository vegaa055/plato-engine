"""Makes the scenes that materials are judged by, and their materials and environments.

    python tools/scenes/make_materials.py

assets/scenarios/materials.scenario.json: spheres from smooth (left) to rough (right): gold
above, blue plastic below, in the light of a sun and a bright nebula.

assets/scenarios/white_room.scenario.json: the same spheres, all white, with a matte one
beside them, and the same light from everywhere. Whatever its roughness, a white surface
gives back all the light it gets, so none of them may be seen. tools/scenes/check_materials.py
takes the picture and looks.
"""

import json
from pathlib import Path

ASSETS = Path(__file__).resolve().parents[2] / "assets"
ROUGHNESS = [0.0, 0.2, 0.4, 0.6, 0.8, 1.0]
ROWS = {"metal": 0.7, "plastic": -0.7}  # and their heights
SPACING = 1.35
EYE = "0,0,9,0,0,0"


def places() -> list[tuple[str, float, float]]:
    """Every sphere of the rows: its material and where its middle is."""
    middle = (len(ROUGHNESS) - 1) / 2
    return [(f"sandbox.materials.sample_{kind}_{round(rough * 10):02}", SPACING * (i - middle), y)
            for kind, y in ROWS.items() for i, rough in enumerate(ROUGHNESS)]


def sphere(material: str, x: float, y: float, tint: list[float]) -> dict:
    return {"components": {
        "plato.Transform": {"position": [x, y, 0]},
        "sandbox.Model": {"mesh": "sandbox.meshes.icosphere", "material": material,
                          "tint": tint}}}


def write(path: str, data: dict) -> None:
    file = ASSETS / path
    file.parent.mkdir(parents=True, exist_ok=True)
    file.write_text(json.dumps(data, indent=2) + "\n", encoding="utf-8", newline="\n")
    print(file)


def scenario(name: str, environment: str, entities: list[dict]) -> None:
    light = {"name": "Environment", "components": {"sandbox.Environment": {"def": environment}}}
    write(f"scenarios/{name}.scenario.json", {
        "$type": "plato.Scenario@1", "$id": f"scenarios.{name}", "duration": 1,
        "world": {"entities": [light, *entities]}})


def main() -> None:
    for kind in ROWS:
        for rough in ROUGHNESS:
            name = f"sample_{kind}_{round(rough * 10):02}"
            write(f"sandbox/materials/samples/{name}.material.json", {
                "$type": "plato.Material@1", "$id": f"sandbox.materials.{name}",
                "shading": "pbr", "base_color": [1, 1, 1],
                "metallic": 1 if kind == "metal" else 0, "roughness": rough})

    write("sandbox/showroom.env.json", {
        "$type": "plato.Environment@1", "$id": "sandbox.showroom",
        "lighting": {"sun_direction": [0.5, 0.6, 0.6], "sun_color": [2.5, 2.35, 2.1],
                     "fill_color": [0, 0, 0], "ambient": [0, 0, 0],
                     "shadows": {"distance": 30, "cascades": 2}},
        "sky": {"background_color": [0.004, 0.005, 0.01], "nebula_color": [0.6, 0.25, 0.8],
                "nebula_strength": 1.0, "nebula_scale": 2.0, "milky_way": 1.0,
                "star_seed": 7, "star_count": 8000, "sun_diameter": 2, "sun_glow": 1},
        "film": {"exposure": {"automatic": True}}})
    scenario("materials", "sandbox.showroom", [
        sphere(m, x, y, [1, 0.77, 0.34] if "metal" in m else [0.05, 0.15, 0.6])
        for m, x, y in places()])

    write("sandbox/white_room.env.json", {
        "$type": "plato.Environment@1", "$id": "sandbox.white_room",
        "lighting": {"sun_color": [0, 0, 0], "fill_color": [0, 0, 0], "ambient": [0, 0, 0],
                     "shadows": {"enabled": False}},
        "sky": {"background_color": [0.4, 0.4, 0.4], "nebula_strength": 0, "milky_way": 0,
                "star_count": 0, "sun_diameter": 0, "sun_glow": 0},
        "film": {"tone": "none", "bloom": {"strength": 0}}})
    white = [sphere(m, x, y, [1, 1, 1]) for m, x, y in places()]
    scenario("white_room", "sandbox.white_room",
             [*white, sphere("sandbox.materials.chalk", 0, 2.1, [1, 1, 1])])


if __name__ == "__main__":
    main()
