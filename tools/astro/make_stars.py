"""Makes assets/sky/hyg.stars.json: every star the eye can see, from the HYG catalogue.

    python tools/astro/make_stars.py hygdata_v41.csv

HYG 4.1 by David Nash (https://github.com/astronexus/HYG-Database, hyg/CURRENT) is licensed
CC BY-SA 4.0, and so is what this makes: assets/sky/LICENSE.md.
"""

import csv
import json
import sys
from pathlib import Path

FAINTEST = 6.5  # magnitude: about what the eye sees under a dark sky


def main() -> None:
    stars = []
    with open(sys.argv[1], encoding="utf-8", newline="") as file:
        for row in csv.DictReader(file):
            if row["id"] == "0" or float(row["mag"]) > FAINTEST:  # 0: the Sun
                continue
            # A star with no colour measured is taken to be like the Sun.
            colour = float(row["ci"]) if row["ci"] else 0.65
            stars.append([round(float(row["ra"]) * 15, 4), round(float(row["dec"]), 4),
                          round(float(row["mag"]), 2), round(colour, 2)])
    stars.sort(key=lambda star: star[2])  # brightest first
    head = json.dumps({
        "$type": "plato.StarCatalog@1",
        "$id": "sky.hyg",
        "credit": "HYG 4.1 by David Nash, CC BY-SA 4.0, https://github.com/astronexus/HYG-Database",
        "stars": [],
    }, indent=2)
    lines = [", ".join(json.dumps(star) for star in stars[i:i + 4])
             for i in range(0, len(stars), 4)]
    text = head.replace('"stars": []', '"stars": [\n' + ",\n".join(lines) + "\n]")
    json.loads(text)
    out = Path(__file__).resolve().parents[2] / "assets/sky/hyg.stars.json"
    out.write_text(text + "\n", encoding="utf-8", newline="\n")
    print(f"{len(stars)} stars, {len(text) / 1024:.0f} KB: {out}")


if __name__ == "__main__":
    main()
