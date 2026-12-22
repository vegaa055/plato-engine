"""Makes assets/terrain/selene.r16, the heightmap of the sandbox's moon.

    python tools/terrain/make_selene_heights.py

Broad highlands and a few dozen impact basins whose floors lava has levelled: what is too
large for the definition's crater layers. The same numbers every time (a fixed seed).
Format: plato.TerrainHeightmap (engine/terrain/include/plato/terrain/terrain_def.hpp).
Needs numpy.
"""

from pathlib import Path

import numpy as np

WIDTH, HEIGHT = 256, 128
LOW, HIGH = -6000.0, 6000.0  # metres: the definition's "low" and "high"
RADIUS = 1737400.0


def main() -> None:
    random = np.random.default_rng(1969)
    longitude = ((np.arange(WIDTH) + 0.5) / WIDTH - 0.5) * 2 * np.pi
    latitude = (0.5 - (np.arange(HEIGHT) + 0.5) / HEIGHT) * np.pi
    lon, lat = np.meshgrid(longitude, latitude)
    place = np.stack([np.cos(lat) * np.sin(lon), np.sin(lat), np.cos(lat) * np.cos(lon)], -1)

    def direction() -> np.ndarray:
        v = random.normal(size=3)
        return v / np.linalg.norm(v)

    # Highlands: waves in random directions, shorter ones lower.
    ground = np.zeros((HEIGHT, WIDTH))
    for _ in range(60):
        waves = random.uniform(2, 14)
        ground += 1400 / waves**0.8 * np.sin(waves * place @ direction() + random.uniform(0, 7))

    # Basins, the largest first, each over what was there: a level floor, a rim, a slope out.
    for radius in sorted(random.uniform(90e3, 520e3, 34) ** 1.0, reverse=True):
        middle = direction()
        # More of them on one side, as on the Moon.
        if middle[2] < 0 and random.uniform() < 0.6:
            middle[2] = -middle[2]
        away = np.arccos(np.clip(place @ middle, -1, 1)) * RADIUS / radius
        floor = -1500 - 2200 * radius / 520e3
        inside = np.clip((1.0 - away) / 0.25, 0, 1)
        inside = inside * inside * (3 - 2 * inside)
        rim = 1300 * np.exp(-(((away - 1.08) / 0.16) ** 2))
        ground = ground * (1 - inside) + floor * inside + rim

    values = np.clip((ground - LOW) / (HIGH - LOW), 0, 1) * 65535
    out = Path(__file__).resolve().parents[2] / "assets" / "terrain" / "selene.r16"
    out.write_bytes(np.round(values).astype("<u2").tobytes())
    print(f"{out}: {ground.min():.0f} to {ground.max():.0f} m")


if __name__ == "__main__":
    main()
