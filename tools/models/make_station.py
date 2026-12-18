"""Makes assets/sandbox/models/station.glb: a low-poly space station, as a glTF test model.

    python tools/models/make_station.py assets/sandbox/models/station.glb

Plain Python (no packages). The station is small, but it uses what the importer has to
handle: a node hierarchy with translations, rotations and scales; one mesh placed by four
nodes; a mirrored node (negative scale); materials with base colours; u16 and u32 indices;
and a module with vertex colours (normalized u8) and no normals, which glTF says to shade
flat. Every part is closed and wound counter-clockwise from outside (checked below).

Y is up and units are metres, as in glTF and Plato: about 30 m across.
"""

import json
import math
import struct
import sys

# --- Meshes: (positions, normals or None, colors or None, triangles) ---------------------


def signed_volume(positions, triangles):
    volume = 0.0
    for a, b, c in triangles:
        pa, pb, pc = positions[a], positions[b], positions[c]
        cross = (pb[1] * pc[2] - pb[2] * pc[1], pb[2] * pc[0] - pb[0] * pc[2],
                 pb[0] * pc[1] - pb[1] * pc[0])
        volume += pa[0] * cross[0] + pa[1] * cross[1] + pa[2] * cross[2]
    return volume / 6.0


def facing_out(positions, triangles):
    """Closed meshes only: turn every triangle if the volume comes out negative."""
    if signed_volume(positions, triangles) < 0.0:
        triangles = [(a, c, b) for a, b, c in triangles]
    assert signed_volume(positions, triangles) > 0.0
    return triangles


def box(sx, sy, sz):
    positions, normals, triangles = [], [], []
    hx, hy, hz = sx / 2, sy / 2, sz / 2
    faces = [((1, 0, 0), (0, 1, 0), (0, 0, 1)), ((-1, 0, 0), (0, 1, 0), (0, 0, -1)),
             ((0, 1, 0), (0, 0, 1), (1, 0, 0)), ((0, -1, 0), (0, 0, -1), (1, 0, 0)),
             ((0, 0, 1), (1, 0, 0), (0, 1, 0)), ((0, 0, -1), (-1, 0, 0), (0, 1, 0))]
    for n, u, v in faces:
        base = len(positions)
        for su, sv in ((-1, -1), (1, -1), (1, 1), (-1, 1)):
            p = tuple(n[i] * (hx, hy, hz)[i] + su * u[i] * (hx, hy, hz)[i] +
                      sv * v[i] * (hx, hy, hz)[i] for i in range(3))
            positions.append(p)
            normals.append(n)
        triangles += [(base, base + 1, base + 2), (base, base + 2, base + 3)]
    return positions, normals, None, facing_out(positions, triangles)


def cylinder(radius, height, segments):
    """Along y: smooth sides, flat caps."""
    positions, normals, triangles = [], [], []
    h = height / 2
    for i in range(segments + 1):
        a = 2 * math.pi * i / segments
        x, z = math.cos(a), math.sin(a)
        positions += [(radius * x, -h, radius * z), (radius * x, h, radius * z)]
        normals += [(x, 0, z), (x, 0, z)]
    for i in range(segments):
        a, b, c, d = 2 * i, 2 * i + 1, 2 * i + 2, 2 * i + 3
        triangles += [(a, b, d), (a, d, c)]
    for y, ny in ((-h, -1), (h, 1)):
        centre = len(positions)
        positions.append((0, y, 0))
        normals.append((0, ny, 0))
        for i in range(segments):
            a = 2 * math.pi * i / segments
            positions.append((radius * math.cos(a), y, radius * math.sin(a)))
            normals.append((0, ny, 0))
        for i in range(segments):
            triangles.append((centre, centre + 1 + i, centre + 1 + (i + 1) % segments))
    # The caps are wound one way each; fix each part separately.
    side = facing_out(positions, triangles[:2 * segments])
    caps = []
    for k, ny in ((0, -1), (1, 1)):
        cap = triangles[2 * segments + k * segments:2 * segments + (k + 1) * segments]
        a, b, c = cap[0]
        pa, pb, pc = positions[a], positions[b], positions[c]
        e1 = [pb[i] - pa[i] for i in range(3)]
        e2 = [pc[i] - pa[i] for i in range(3)]
        cross_y = e1[2] * e2[0] - e1[0] * e2[2]
        caps += cap if cross_y * ny > 0 else [(a, c, b) for a, b, c in cap]
    triangles = side + caps
    assert signed_volume(positions, triangles) > 0.0
    return positions, normals, None, triangles


def torus(major, minor, around, tube):
    positions, normals, triangles = [], [], []
    for i in range(around):
        a = 2 * math.pi * i / around
        ca, sa = math.cos(a), math.sin(a)
        for j in range(tube):
            b = 2 * math.pi * j / tube
            cb, sb = math.cos(b), math.sin(b)
            positions.append(((major + minor * cb) * ca, minor * sb, (major + minor * cb) * sa))
            normals.append((cb * ca, sb, cb * sa))
    for i in range(around):
        for j in range(tube):
            a = i * tube + j
            b = ((i + 1) % around) * tube + j
            c = ((i + 1) % around) * tube + (j + 1) % tube
            d = i * tube + (j + 1) % tube
            triangles += [(a, b, c), (a, c, d)]
    return positions, normals, None, facing_out(positions, triangles)


def docking_module(radius, length, sides):
    """An octagonal prism along z, no normals, a coloured stripe per side (vertex colours)."""
    positions, colors, triangles = [], [], []
    stripes = [(230, 120, 30), (210, 210, 205)]
    h = length / 2
    ring = [(radius * math.cos(2 * math.pi * i / sides), radius * math.sin(2 * math.pi * i / sides))
            for i in range(sides)]
    for i in range(sides):
        (x0, y0), (x1, y1) = ring[i], ring[(i + 1) % sides]
        base = len(positions)
        positions += [(x0, y0, -h), (x1, y1, -h), (x1, y1, h), (x0, y0, h)]
        colors += [stripes[i % 2]] * 4
        triangles += [(base, base + 1, base + 2), (base, base + 2, base + 3)]
    for z in (-h, h):
        base = len(positions)
        for x, y in ring:
            positions.append((x, y, z))
            colors.append((90, 95, 105))
        for i in range(1, sides - 1):
            triangles.append((base, base + i, base + i + 1))
    # Sides and each cap face out on their own.
    side = facing_out(positions, triangles[:2 * sides])
    caps = []
    for k, nz in ((0, -1), (1, 1)):
        cap = triangles[2 * sides + k * (sides - 2):2 * sides + (k + 1) * (sides - 2)]
        a, b, c = cap[0]
        pa, pb, pc = positions[a], positions[b], positions[c]
        cross_z = (pb[0] - pa[0]) * (pc[1] - pa[1]) - (pb[1] - pa[1]) * (pc[0] - pa[0])
        caps += cap if cross_z * nz > 0 else [(a, c, b) for a, b, c in cap]
    triangles = side + caps
    assert signed_volume(positions, triangles) > 0.0
    return positions, None, [c + (255,) for c in colors], triangles


# --- glTF writing ----------------------------------------------------------------------


class Gltf:
    def __init__(self):
        self.data = bytearray()
        self.doc = {"asset": {"version": "2.0", "generator": "plato tools/models/make_station.py"},
                    "buffers": [], "bufferViews": [], "accessors": [], "meshes": [],
                    "materials": [], "nodes": [], "scenes": [], "scene": 0}

    def _view(self, blob, target):
        while len(self.data) % 4:
            self.data.append(0)
        self.doc["bufferViews"].append({"buffer": 0, "byteOffset": len(self.data),
                                        "byteLength": len(blob), "target": target})
        self.data += blob
        return len(self.doc["bufferViews"]) - 1

    def _accessor(self, view, component, count, kind, **extra):
        self.doc["accessors"].append({"bufferView": view, "componentType": component,
                                      "count": count, "type": kind, **extra})
        return len(self.doc["accessors"]) - 1

    def material(self, name, color, roughness=0.7, metallic=0.1):
        self.doc["materials"].append({"name": name, "pbrMetallicRoughness": {
            "baseColorFactor": list(color) + [1.0], "roughnessFactor": roughness,
            "metallicFactor": metallic}})
        return len(self.doc["materials"]) - 1

    def mesh(self, name, part, material=None, wide_indices=False):
        positions, normals, colors, triangles = part
        attributes = {}
        blob = b"".join(struct.pack("<3f", *p) for p in positions)
        lo = [min(p[i] for p in positions) for i in range(3)]
        hi = [max(p[i] for p in positions) for i in range(3)]
        attributes["POSITION"] = self._accessor(self._view(blob, 34962), 5126, len(positions),
                                                "VEC3", min=lo, max=hi)
        if normals is not None:
            blob = b"".join(struct.pack("<3f", *n) for n in normals)
            attributes["NORMAL"] = self._accessor(self._view(blob, 34962), 5126, len(normals),
                                                  "VEC3")
        if colors is not None:
            blob = b"".join(struct.pack("<4B", *c) for c in colors)
            attributes["COLOR_0"] = self._accessor(self._view(blob, 34962), 5121, len(colors),
                                                   "VEC4", normalized=True)
        flat = [i for t in triangles for i in t]
        fmt, component = ("<I", 5125) if wide_indices else ("<H", 5123)
        blob = b"".join(struct.pack(fmt, i) for i in flat)
        indices = self._accessor(self._view(blob, 34963), component, len(flat), "SCALAR")
        primitive = {"attributes": attributes, "indices": indices, "mode": 4}
        if material is not None:
            primitive["material"] = material
        self.doc["meshes"].append({"name": name, "primitives": [primitive]})
        return len(self.doc["meshes"]) - 1

    def node(self, name, mesh=None, children=None, **transform):
        node = {"name": name, **transform}
        if mesh is not None:
            node["mesh"] = mesh
        if children:
            node["children"] = children
        self.doc["nodes"].append(node)
        return len(self.doc["nodes"]) - 1

    def glb(self, roots):
        self.doc["scenes"] = [{"name": "station", "nodes": roots}]
        while len(self.data) % 4:
            self.data.append(0)
        self.doc["buffers"] = [{"byteLength": len(self.data)}]
        text = json.dumps(self.doc, separators=(",", ":")).encode()
        while len(text) % 4:
            text += b" "
        chunks = (struct.pack("<II", len(text), 0x4E4F534A) + text +
                  struct.pack("<II", len(self.data), 0x004E4942) + bytes(self.data))
        return struct.pack("<III", 0x46546C67, 2, 12 + len(chunks)) + chunks


def y_rotation(degrees):
    half = math.radians(degrees) / 2
    return [0.0, math.sin(half), 0.0, math.cos(half)]


def main(path):
    g = Gltf()
    hull = g.material("hull", (0.62, 0.63, 0.66))
    ring_white = g.material("ring", (0.82, 0.82, 0.80))
    panel_blue = g.material("solar panel", (0.10, 0.16, 0.42), roughness=0.3, metallic=0.6)
    mast_grey = g.material("mast", (0.35, 0.36, 0.40))

    hub = g.mesh("hub", cylinder(2.5, 8.0, 16), hull)
    ring = g.mesh("ring", torus(12.0, 1.4, 48, 10), ring_white, wide_indices=True)
    spoke = g.mesh("spoke", box(9.5, 0.8, 0.8), mast_grey)
    mast = g.mesh("mast", cylinder(0.35, 9.0, 8), mast_grey)
    panel = g.mesh("solar panel", box(7.0, 0.12, 2.6), panel_blue)
    dock = g.mesh("docking module", docking_module(1.4, 5.0, 8))

    # Four spokes: one mesh, placed four times, each turned about the hub.
    spokes = [g.node(f"spoke {i}", spoke, rotation=y_rotation(45 + 90 * i),
                     children=None, translation=[0.0, 0.0, 0.0]) for i in range(4)]
    # The spoke mesh runs along x from the hub's centre: shift it out within a child.
    arms = [g.node(f"arm {i}", children=[spokes[i]]) for i in range(4)]
    for i, s in enumerate(spokes):
        a = math.radians(45 + 90 * i)
        g.doc["nodes"][s]["translation"] = [7.0 * math.cos(a), 0.0, -7.0 * math.sin(a)]
    # The mast on top, with a panel each side: the left one mirrored by a negative scale.
    left = g.node("panel left", panel, translation=[-4.0, 3.5, 0.0], scale=[-1.0, 1.0, 1.0])
    right = g.node("panel right", panel, translation=[4.0, 3.5, 0.0])
    mast_node = g.node("mast", mast, translation=[0.0, 8.5, 0.0], children=[left, right])
    dock_node = g.node("dock", dock, translation=[0.0, -6.0, 0.0],
                       rotation=[math.sin(math.pi / 4), 0.0, 0.0, math.cos(math.pi / 4)])
    ring_node = g.node("ring", ring)
    station = g.node("station", hub, children=[ring_node, mast_node, dock_node] + arms,
                     scale=[1.0, 1.0, 1.0])

    with open(path, "wb") as f:
        f.write(g.glb([station]))
    print(f"{path}: {len(g.doc['meshes'])} meshes, {len(g.doc['nodes'])} nodes, "
          f"{len(g.data)} bytes of buffer")


if __name__ == "__main__":
    main(sys.argv[1] if len(sys.argv) > 1 else "station.glb")
