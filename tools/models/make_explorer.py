"""Makes the explorer: a 45 m deep-space ship in high resolution, for Milestone 7.

    python tools/models/make_explorer.py assets/sandbox/models/explorer

Needs numpy and Pillow. One .glb for each material (a mesh has one), each a scene whose nodes
place a few meshes many times, so the files are small and the cooked meshes are not; the
textures those materials name; and explorer_boom.glb, a skinned boom of eight joints with an
animation, "sweep". Y is up, the ship flies towards -z, and units are metres.

    hull    panels, painted: tanks, engine block, radiators' frames, boxes all over
    hab     the same with rows of windows, some lit: where the crew lives
    metal   bare: the truss, pipes, handrails, engine bells, the boom
    foil    crinkled insulation: round tanks
"""

import json
import math
import struct
import sys
from pathlib import Path

import numpy as np
from PIL import Image, ImageDraw

TAU = 2 * math.pi
rng = np.random.default_rng(75)

# --- Meshes: (positions, normals, texture coordinates, triangles) -------------------------


class Mesh:
    def __init__(self, positions, normals, uvs, triangles):
        self.p = np.asarray(positions, np.float32)
        self.n = np.asarray(normals, np.float32)
        self.n /= np.maximum(np.linalg.norm(self.n, axis=1, keepdims=True), 1e-9)
        self.uv = np.asarray(uvs, np.float32)
        t = np.asarray(triangles, np.uint32).reshape(-1, 3)
        a, b, c = (self.p[t[:, i]] for i in range(3))
        face = np.cross(b - a, c - a)
        t = t[np.linalg.norm(face, axis=1) > 1e-10]  # none without area
        a, b, c = (self.p[t[:, i]] for i in range(3))
        out = np.einsum('ij,ij->i', np.cross(b - a, c - a), self.n[t].sum(axis=1))
        t[out < 0] = t[out < 0][:, ::-1]  # counter-clockwise from outside
        self.t = t


def joined(*parts):
    base, triangles = 0, []
    for m in parts:
        triangles.append(m.t + base)
        base += len(m.p)
    made = Mesh.__new__(Mesh)
    made.p, made.n, made.uv = (np.concatenate([getattr(m, k) for m in parts]) for k in ('p', 'n', 'uv'))
    made.t = np.concatenate(triangles)
    return made


def moved(mesh, offset=(0, 0, 0), turn=np.eye(3)):
    made = Mesh.__new__(Mesh)
    turn = np.asarray(turn, np.float32)
    made.p, made.n = mesh.p @ turn.T + np.asarray(offset, np.float32), mesh.n @ turn.T
    made.uv, made.t = mesh.uv, mesh.t
    return made


def lathe(profile, around, unit=6.0, repeats=None, sharp=35.0):
    """`profile`: (z, radius) points, turned round z. Corners sharper than `sharp` degrees stay
    so. One repeat of the texture is `unit` metres."""
    points = np.asarray(profile, float)
    step = np.diff(points, axis=0)
    length = np.maximum(np.linalg.norm(step, axis=1), 1e-9)
    normal = np.stack([-step[:, 1], step[:, 0]], axis=1) / length[:, None]  # (z, r)
    along = np.concatenate([[0], np.cumsum(length)]) / unit
    if repeats is None:
        repeats = max(1, round(TAU * points[:, 1].max() / unit))
    angle = np.linspace(0, TAU, around + 1)
    c, s = np.cos(angle), np.sin(angle)
    p, n, uv, t = [], [], [], []

    def ring(i, nz, nr):
        z, r = points[i]
        p.append(np.stack([r * c, r * s, np.full_like(c, z)], axis=1))
        n.append(np.stack([nr * c, nr * s, np.full_like(c, nz)], axis=1))
        uv.append(np.stack([angle / TAU * repeats, np.full_like(c, along[i])], axis=1))
        return (len(p) - 1) * (around + 1)

    limit = math.cos(math.radians(sharp))
    previous = None
    for i in range(len(step)):
        smooth_before = i > 0 and normal[i] @ normal[i - 1] > limit
        smooth_after = i + 1 < len(step) and normal[i] @ normal[i + 1] > limit
        first = previous if smooth_before else ring(i, *normal[i])
        after = normal[i] + normal[i + 1] if smooth_after else normal[i]
        last = ring(i + 1, *after)
        previous = last
        k = np.arange(around)
        t.append(np.stack([first + k, first + k + 1, last + k + 1], axis=1))
        t.append(np.stack([first + k, last + k + 1, last + k], axis=1))
    return Mesh(np.concatenate(p), np.concatenate(n), np.concatenate(uv), np.concatenate(t))


def box(sx, sy, sz, bevel=0.03, unit=6.0):
    """With rounded edges: the faces' corners are drawn in, and strips join them."""
    half = np.array([sx, sy, sz]) / 2
    bevel = min(bevel, half.min() * 0.9)
    shift = rng.uniform(0, 1, 2)  # not every box has the same part of the texture
    p, n, uv, t, index = [], [], [], [], {}
    for axis in range(3):
        for side in (-1, 1):
            u, v = [a for a in range(3) if a != axis]
            for su in (-1, 1):
                for sv in (-1, 1):
                    at = np.zeros(3)
                    at[axis], at[u], at[v] = side * half[axis], su * (half[u] - bevel), sv * (half[v] - bevel)
                    corner = [0, 0, 0]
                    corner[axis], corner[u], corner[v] = side, su, sv
                    index[(axis, *corner)] = len(p)
                    p.append(at)
                    n.append([side if a == axis else 0 for a in range(3)])
                    uv.append([at[u] / unit + shift[0], at[v] / unit + shift[1]])
            q = [index[(axis, *[side if a == axis else (x if a == u else y) for a in range(3)])]
                 for x, y in ((-1, -1), (1, -1), (1, 1), (-1, 1))]
            t += [(q[0], q[1], q[2]), (q[0], q[2], q[3])]
    for along in range(3):
        a, b = [x for x in range(3) if x != along]
        for sa in (-1, 1):
            for sb in (-1, 1):
                def corner(end):
                    c = [0, 0, 0]
                    c[along], c[a], c[b] = end, sa, sb
                    return c
                q = [index[(a, *corner(-1))], index[(a, *corner(1))], index[(b, *corner(1))], index[(b, *corner(-1))]]
                t += [(q[0], q[1], q[2]), (q[0], q[2], q[3])]
    for x in (-1, 1):
        for y in (-1, 1):
            for z in (-1, 1):
                t.append(tuple(index[(axis, x, y, z)] for axis in range(3)))
    return Mesh(p, n, uv, t)


def tube(path, radius, around=12, unit=2.0):
    """Along `path`, open at the ends."""
    path = np.asarray(path, float)
    forward = np.gradient(path, axis=0)
    forward /= np.linalg.norm(forward, axis=1, keepdims=True)
    side = np.cross(forward[0], [0, 1, 0] if abs(forward[0][1]) < 0.9 else [1, 0, 0])
    angle = np.linspace(0, TAU, around + 1)
    run = np.concatenate([[0], np.cumsum(np.linalg.norm(np.diff(path, axis=0), axis=1))]) / unit
    p, n, uv, t = [], [], [], []
    for i, at in enumerate(path):
        side = side - forward[i] * (side @ forward[i])
        side /= np.linalg.norm(side)
        up = np.cross(forward[i], side)
        out = np.cos(angle)[:, None] * side + np.sin(angle)[:, None] * up
        p.append(at + out * radius)
        n.append(out)
        uv.append(np.stack([angle / TAU, np.full_like(angle, run[i])], axis=1))
        if i > 0:
            k = np.arange(around) + (i - 1) * (around + 1)
            m = k + around + 1
            t += [np.stack([k, k + 1, m + 1], axis=1), np.stack([k, m + 1, m], axis=1)]
    return Mesh(np.concatenate(p), np.concatenate(n), np.concatenate(uv), np.concatenate(t))


def ball(radius, around=64, rings=32, unit=3.0):
    a = np.linspace(0, math.pi, rings + 1)
    return lathe(np.stack([-radius * np.cos(a), np.maximum(radius * np.sin(a), 0)], axis=1), around, unit)


def arc(z, r, radius, start, stop, count):
    """Points of a circle about (z, r) in a profile, angles in degrees from +z towards +r."""
    a = np.radians(np.linspace(start, stop, count))
    return [(z + radius * math.cos(x), r + radius * math.sin(x)) for x in a]


# --- glTF ---------------------------------------------------------------------------------


class Gltf:
    def __init__(self, name):
        self.binary = bytearray()
        self.doc = {'asset': {'version': '2.0', 'generator': 'plato tools/models/make_explorer.py'},
                    'scene': 0, 'scenes': [{'name': name, 'nodes': []}], 'nodes': [], 'meshes': [],
                    'accessors': [], 'bufferViews': [], 'buffers': []}
        self.triangles = 0

    def accessor(self, data, component, kind, bounds=False, normalized=False):
        while len(self.binary) % 4:
            self.binary.append(0)
        data = np.ascontiguousarray(data)
        self.doc['bufferViews'].append({'buffer': 0, 'byteOffset': len(self.binary), 'byteLength': data.nbytes})
        self.binary += data.tobytes()
        made = {'bufferView': len(self.doc['bufferViews']) - 1, 'componentType': component,
                'count': len(data) if kind != 'SCALAR' else data.size, 'type': kind}
        if bounds:
            flat = data.reshape(made['count'], -1)
            made |= {'min': [float(x) for x in flat.min(axis=0)], 'max': [float(x) for x in flat.max(axis=0)]}
        if normalized:
            made['normalized'] = True
        self.doc['accessors'].append(made)
        return len(self.doc['accessors']) - 1

    def mesh(self, name, m, extra=None):
        small = len(m.p) < 65536
        attributes = {'POSITION': self.accessor(m.p.astype('<f4'), 5126, 'VEC3', bounds=True),
                      'NORMAL': self.accessor(m.n.astype('<f4'), 5126, 'VEC3'),
                      'TEXCOORD_0': self.accessor(m.uv.astype('<f4'), 5126, 'VEC2')}
        attributes |= extra or {}
        self.doc['meshes'].append({'name': name, 'primitives': [{
            'attributes': attributes,
            'indices': self.accessor(m.t.astype('<u2' if small else '<u4'), 5123 if small else 5125, 'SCALAR')}]})
        self.sizes = getattr(self, 'sizes', []) + [len(m.t)]
        return len(self.doc['meshes']) - 1

    def place(self, mesh, at=(0, 0, 0), turn=(0, 0, 0, 1), scale=None):
        node = {'mesh': mesh, 'translation': [round(float(x), 5) for x in at]}
        if tuple(turn) != (0, 0, 0, 1):
            node['rotation'] = [float(x) for x in turn]
        if scale is not None:
            node['scale'] = [float(x) for x in scale]
        self.doc['nodes'].append(node)
        self.doc['scenes'][0]['nodes'].append(len(self.doc['nodes']) - 1)
        self.triangles += self.sizes[mesh]

    def write(self, path):
        while len(self.binary) % 4:
            self.binary.append(0)
        self.doc['buffers'] = [{'byteLength': len(self.binary)}]
        text = json.dumps(self.doc, separators=(',', ':')).encode()
        text += b' ' * (-len(text) % 4)
        path.write_bytes(struct.pack('<4sII', b'glTF', 2, 28 + len(text) + len(self.binary)) +
                         struct.pack('<I4s', len(text), b'JSON') + text +
                         struct.pack('<I4s', len(self.binary), b'BIN\0') + self.binary)
        print(f'{path.name}: {self.triangles} triangles placed, {path.stat().st_size} bytes')


def about_z(angle):
    return (0, 0, math.sin(angle / 2), math.cos(angle / 2))


def on_hull(angle, radius, z):
    """Standing at `angle` round the ship: local y is out from it, z along it."""
    return (radius * math.cos(angle), radius * math.sin(angle), z), about_z(angle - TAU / 4)


# --- The ship -----------------------------------------------------------------------------

HAB, SPINE, TANKS, ENGINES = (-17.0, -7.0), (-7.0, 13.0), (-1.0, 9.0), (13.0, 18.0)


def make_hab(out):
    g = Gltf('hab')
    unit = 3.4
    nose = lathe([(-22.6, 1.25), (-22.4, 1.32), *arc(-18.6, 0.6, 2.9, 165, 96, 28), (-17.6, 3.45)], 192, unit, 3)
    g.place(g.mesh('command module', nose))
    body = lathe([(-17.3, 3.45), *arc(-17.15, 3.4, 0.25, 160, 90, 8), *arc(-7.2, 3.4, 0.25, 90, 10, 8)], 192, unit, 3)
    g.place(g.mesh('habitat', body))
    g.write(out / 'explorer_hab.glb')


def make_hull(out):
    g = Gltf('hull')
    rings = [lathe([(-23.3, 0.55), (-23.3, 1.0), (-23.1, 1.1), (-22.5, 1.1), (-22.5, 1.35), (-22.3, 1.4)], 96),
             lathe([(-17.62, 3.4), (-17.62, 3.62), (-17.55, 3.7), (-17.38, 3.7), (-17.3, 3.62), (-17.3, 3.4)], 192),
             lathe([(-7.05, 3.55), (-6.9, 3.55), (-6.5, 2.6), (-5.6, 1.9), (-5.6, 0.2)], 128)]
    g.place(g.mesh('rings', joined(*rings)))
    tank = lathe([(TANKS[0] - 0.9, 0.02), *[(TANKS[0] - 0.9 * math.cos(a), 1.35 * math.sin(a)) for a in np.linspace(0.05, TAU / 4, 18)],
                  *[(TANKS[1] + 0.9 * math.sin(a), 1.35 * math.cos(a)) for a in np.linspace(0, TAU / 4 - 0.05, 18)], (TANKS[1] + 0.9, 0.02)], 96)
    long_tank = g.mesh('long tank', tank)
    for i in range(4):
        a = TAU * i / 4
        g.place(long_tank, (2.75 * math.cos(a), 2.75 * math.sin(a), 0))
    # The engine block: eight-sided, with frames.
    block = [(ENGINES[0] - 0.8, 0.4), (ENGINES[0] - 0.8, 1.6), (ENGINES[0], 3.0)]
    for k in range(5):
        z = ENGINES[0] + k * 1.0
        block += [(z + 0.08, 3.0), (z + 0.1, 3.12), (z + 0.26, 3.12), (z + 0.28, 3.0)]
    block += [(ENGINES[1], 3.0), (ENGINES[1] + 0.5, 2.6), (ENGINES[1] + 0.5, 0.1)]
    g.place(g.mesh('engine block', lathe(block, 160)))
    # Radiators' frames.
    beam, rib = g.mesh('beam', box(8.6, 0.14, 0.2)), g.mesh('rib', box(0.12, 0.2, 8.4))
    for side in (-1, 1):
        for z in (0.0, 8.4):
            g.place(beam, (side * 8.6, 0, z))
        for k in range(5):
            g.place(rib, (side * (4.4 + 2.1 * k), 0, 4.2))
    # Boxes all over: hatches, instruments, junctions.
    kinds = []
    for k in range(14):
        sx, sy, sz = rng.uniform(0.18, 0.95), rng.uniform(0.06, 0.32), rng.uniform(0.2, 1.3)
        parts = [box(sx, sy, sz, 0.02)]
        for _ in range(rng.integers(1, 5)):
            parts.append(moved(box(sx * rng.uniform(0.15, 0.6), sy, sz * rng.uniform(0.1, 0.5), 0.012),
                               (sx * rng.uniform(-0.2, 0.2), sy * rng.uniform(0.2, 0.6), sz * rng.uniform(-0.25, 0.25))))
        kinds.append(g.mesh(f'box {k}', joined(*parts)))
    for low, high, radius, count in ((-16.6, -7.8, 3.67, 46), (13.4, 17.6, 3.04, 60), (-6.2, -5.7, 2.1, 10)):
        for _ in range(count):
            at, turn = on_hull(rng.uniform(0, TAU), radius, rng.uniform(low, high))
            g.place(kinds[rng.integers(len(kinds))], at, turn, rng.uniform(0.6, 1.15, 3))
    # Thruster blocks.
    quad = g.mesh('thruster block', box(0.6, 0.45, 0.6, 0.08))
    for z in (-8.2, 14.6):
        for i in range(4):
            g.place(quad, *on_hull(TAU * (i + 0.5) / 4, 3.8 if z < 0 else 3.3, z))
    g.write(out / 'explorer_hull.glb')


def bell(length, throat, mouth, wall=0.03, around=120, steps=56, hoop=0.028):
    """An engine bell opening towards +z, with cooling channels round it and hoops."""
    z = np.linspace(0, 1, steps)
    r = throat + (mouth - throat) * (1 - (1 - z) ** 1.9)
    outside = [(length * a, b + wall + (hoop if i % 9 == 4 else 0.0)) for i, (a, b) in enumerate(zip(z, r))]
    inside = [(length * a, b) for a, b in zip(z[::-1], r[::-1])]
    dome = [(-2.2 * throat, 0.02), (-2.1 * throat, throat), (-1.3 * throat, 1.25 * throat),
            (-0.9 * throat, 0.9 * throat), (-0.35 * throat, throat + wall)]
    return lathe([*dome, *outside, (length + 0.02, mouth + wall / 2), *inside, (0.0, 0.02)], around, 1.0, 8, 60)


def make_metal(out):
    g = Gltf('metal')
    # The spine: a square truss.
    half, bay = 1.0, 2.0
    strut = g.mesh('strut', tube([(0, 0, z) for z in np.linspace(0, bay, 3)], 0.07, 16))
    cross = g.mesh('cross', tube([(x, 0, 0) for x in np.linspace(-half, half, 3)], 0.05, 14))
    slope = math.hypot(bay, 2 * half)
    brace = g.mesh('brace', tube([(0, 0, z) for z in np.linspace(0, slope, 3)], 0.035, 12))
    node = g.mesh('node', ball(0.13, 24, 12))
    lean = math.atan2(2 * half, bay) / 2
    for k in range(10):
        z = SPINE[0] + 0.6 + k * bay
        for sx, sy in ((-1, -1), (1, -1), (1, 1), (-1, 1)):
            g.place(strut, (sx * half, sy * half, z))
            g.place(node, (sx * half, sy * half, z))
        for s in (-1, 1):
            g.place(cross, (0, s * half, z))
            g.place(cross, (s * half, 0, z), about_z(TAU / 4))
            g.place(brace, (-half, s * half, z), (0, math.sin(lean), 0, math.cos(lean)))
            g.place(brace, (s * half, half, z), (math.sin(lean), 0, 0, math.cos(lean)))
    # Pipes along it, that swerve.
    for k in range(12):
        a, r = TAU * k / 12 + 0.13, rng.uniform(0.35, 0.8)
        z = np.linspace(SPINE[0] - 0.2, SPINE[1] + 0.2, 110)
        swerve = 0.12 * np.tanh(4 * np.sin(z * rng.uniform(0.6, 1.4) + k))
        g.place(g.mesh(f'pipe {k}', tube(np.stack([r * np.cos(a + swerve), r * np.sin(a + swerve), z], axis=1), rng.uniform(0.03, 0.08), 12)))
    # Radiators: slats across tubes.
    slat = g.mesh('slat', box(2.0, 0.025, 0.24, 0.01, 2.0))
    feed = g.mesh('feed', tube([(0, 0, z) for z in np.linspace(0.1, 8.3, 12)], 0.05, 16))
    for side in (-1, 1):
        for k in range(4):
            for s in range(32):
                g.place(slat, (side * (5.45 + 2.1 * k), 0, 0.27 + s * 0.2537))
            for off in (-0.55, 0.55):
                g.place(feed, (side * (5.45 + 2.1 * k) + off, 0, 0))
    arm = g.mesh('radiator arm', tube([(x, 0, 0) for x in np.linspace(0, 3.6, 4)], 0.12, 20))
    for z in (0.6, 7.8):
        g.place(arm, (0.9, 0, z))
        g.place(arm, (-4.5, 0, z))
    # Engines.
    main = g.mesh('bell', bell(3.4, 0.34, 1.12))
    for i in range(4):
        a = TAU * (i + 0.5) / 4
        g.place(main, (1.55 * math.cos(a), 1.55 * math.sin(a), ENGINES[1] + 0.95))
        for k in range(3):
            b = a + TAU * k / 3
            path = [(1.55 * math.cos(a) + 0.42 * math.cos(b) * w, 1.55 * math.sin(a) + 0.42 * math.sin(b) * w, ENGINES[1] + 0.3 + 1.2 * v)
                    for v, w in zip(np.linspace(0, 1, 20), 1 + 0.25 * np.sin(np.linspace(0, math.pi, 20)))]
            g.place(g.mesh(f'feed {i}{k}', tube(path, 0.06, 14)))
    small = g.mesh('small bell', bell(0.34, 0.035, 0.12, 0.008, 40, 16, 0.004))
    for z in (-8.2, 14.6):
        for i in range(4):
            a, r = TAU * (i + 0.5) / 4, 4.0 if z < 0 else 3.5
            at = (r * math.cos(a), r * math.sin(a), z)
            g.place(small, (at[0], at[1], z + 0.34))
            g.place(small, (at[0], at[1], z - 0.34), (0, 1, 0, 0))
    # Handrails.
    bend = [(0, 0, -0.5), (0, 0.03, -0.5), (0, 0.07, -0.485), (0, 0.09, -0.45), *[(0, 0.09, z) for z in np.linspace(-0.4, 0.4, 5)],
            (0, 0.09, 0.45), (0, 0.07, 0.485), (0, 0.03, 0.5), (0, 0, 0.5)]
    rail = g.mesh('handrail', tube(bend, 0.016, 12))
    for z in np.arange(-16.4, -7.8, 1.25):
        for i in range(6):
            g.place(rail, *on_hull(TAU * i / 6 + 0.35, 3.65, z))
    for z in (13.9, 15.4, 16.9):
        for i in range(10):
            g.place(rail, *on_hull(TAU * i / 10, 3.0, z))
    # The dish, on a mast.
    curve = np.linspace(0, 1, 26)
    face = [(0.42 * a * a, 1.5 * a + 0.01) for a in curve]
    dish = lathe([*[(z + 0.03, r) for z, r in face], *face[::-1]], 128, 1.0, 6, 60)
    g.place(g.mesh('dish', dish), (0, 6.4, -9.5), (math.sin(0.55), 0, 0, math.cos(0.55)))
    g.place(g.mesh('mast', joined(tube([(0, y, -9.6) for y in np.linspace(3.5, 6.35, 8)], 0.09, 20),
                                  tube([(0, 6.4, -9.5), (0, 6.0, -9.15), (0, 5.7, -8.9)], 0.04, 12))))
    g.write(out / 'explorer_metal.glb')


def make_foil(out):
    g = Gltf('foil')
    tank = g.mesh('tank', ball(1.05, 96, 48, 2.2))
    for z in (-4.0, 11.2):
        for i in range(4):
            a = TAU * (i + 0.5) / 4
            g.place(tank, (2.2 * math.cos(a), 2.2 * math.sin(a), z))
    wrap = lathe([(-2.8, 1.52), *[(z, 1.56 + 0.02 * math.sin(z * 17)) for z in np.linspace(-2.75, -2.0, 24)], (-1.95, 1.52)], 96, 2.2)
    g.place(g.mesh('collar', wrap))
    g.write(out / 'explorer_foil.glb')


def make_boom(out):
    """Eight joints along +y, a metre apart, each vertex between two of them; the last holds a
    camera's head without bending it."""
    g = Gltf('boom')
    joints, height = 8, 8.0
    z = np.linspace(0, height, 241)
    ribs = 0.13 + 0.022 * (np.sin(z * TAU * 4) > 0.2)
    body = lathe([(0, 0.24), (0.12, 0.24), (0.14, 0.15), *zip(z[5:], ribs[5:])], 48, 1.0, 2)
    head = joined(moved(box(0.5, 0.42, 0.5, 0.05, 1.0), (0, 0, height + 0.2)),
                  lathe([(height + 0.4, 0.2), (height + 0.62, 0.2), (height + 0.64, 0.17), (height + 0.5, 0.14), (height + 0.5, 0.01)], 48, 1.0, 1))
    upright = np.array([[1, 0, 0], [0, 0, 1], [0, -1, 0]])  # +z to +y
    body, head = moved(body, turn=upright), moved(head, turn=upright)
    m = joined(body, head)
    at = np.clip(m.p[:, 1] - 0.5, 0, joints - 1)
    at[len(body.p):] = joints - 1
    low = np.minimum(np.floor(at), joints - 2).astype(int)
    share = np.round((at - low) * 255).astype(int)
    j, w = np.zeros((len(m.p), 4), np.uint8), np.zeros((len(m.p), 4), np.uint8)
    j[:, 0], j[:, 1], w[:, 0], w[:, 1] = low, low + 1, 255 - share, share
    mesh = g.mesh('boom', m, {'JOINTS_0': g.accessor(j, 5121, 'VEC4'),
                              'WEIGHTS_0': g.accessor(w, 5121, 'VEC4', normalized=True)})
    g.triangles = len(m.t)
    for k in range(joints):
        node = {'name': f'joint {k}', 'translation': [0, 1.0 if k else 0.0, 0]}
        if k + 1 < joints:
            node['children'] = [k + 1]
        g.doc['nodes'].append(node)
    g.doc['nodes'].append({'name': 'boom', 'mesh': mesh, 'skin': 0})
    g.doc['scenes'][0]['nodes'] = [0, joints]
    bind = np.tile(np.eye(4, dtype='<f4'), (joints, 1, 1))
    bind[:, 3, 1] = -np.arange(joints)  # columns: what was here is the last one's y
    g.doc['skins'] = [{'joints': list(range(joints)), 'inverseBindMatrices': g.accessor(bind.reshape(joints, 16), 5126, 'MAT4')}]
    length, keys = 16.0, 49
    times = np.linspace(0, length, keys).astype('<f4')
    clock = g.accessor(times, 5126, 'SCALAR', bounds=True)
    channels, samplers = [], []
    for k in range(joints):
        phase = TAU * times / length
        bow = (0.24 if k else 0.1) * (1 + 0.55 * np.sin(phase + 0.35 * k))  # over its base, and further
        sway = 0.13 * np.sin(2 * phase - 0.6 * k)
        a, b = bow / 2, sway / 2
        turn = np.stack([np.sin(a) * np.cos(b), np.sin(a) * np.sin(b) * -1, np.cos(a) * np.sin(b), np.cos(a) * np.cos(b)], axis=1)
        samplers.append({'input': clock, 'output': g.accessor(turn.astype('<f4'), 5126, 'VEC4'), 'interpolation': 'LINEAR'})
        channels.append({'sampler': k, 'target': {'node': k, 'path': 'rotation'}})
    g.doc['animations'] = [{'name': 'sweep', 'channels': channels, 'samplers': samplers}]
    g.write(out / 'explorer_boom.glb')


# --- Textures -----------------------------------------------------------------------------


def noise(h, w, scale, seed):
    """Smooth, repeating, mean 0, deviation 1: features about `scale` pixels large."""
    white = np.random.default_rng(seed).normal(size=(h, w))
    fy, fx = np.fft.fftfreq(h)[:, None], np.fft.rfftfreq(w)[None, :]
    made = np.fft.irfft2(np.fft.rfft2(white) * np.exp(-(fx * fx + fy * fy) * (scale * 2.2) ** 2), (h, w))
    return made / made.std()


def blurred(a, radius):
    """Round the edges too, as the texture repeats."""
    pad = int(radius * 4) + 1
    wide = np.pad(a, pad, mode='wrap')
    kernel = np.exp(-0.5 * (np.arange(-pad + 1, pad) / radius) ** 2)
    kernel /= kernel.sum()
    for _ in range(2):  # down, then across
        wide = sum(k * np.roll(wide, i - pad + 1, axis=0) for i, k in enumerate(kernel)).T
    return wide[pad:-pad, pad:-pad]


def normals(height, strength):
    """From a height map, x to the right and y up in the picture (glTF's)."""
    dx = (np.roll(height, -1, 1) - np.roll(height, 1, 1)) * 0.5 * strength
    down = (np.roll(height, -1, 0) - np.roll(height, 1, 0)) * 0.5 * strength
    n = np.stack([-dx, down, np.ones_like(dx)], axis=2)
    return n / np.linalg.norm(n, axis=2, keepdims=True)


def picture(a):
    return Image.fromarray(np.clip(np.round(a * 255), 0, 255).astype(np.uint8), 'RGB')


def save(path, a, quality):
    """`a`: 0-1. As JPEG without thinning colour, which would blur normals."""
    picture(a).save(path, quality=quality, subsampling=0, optimize=True)
    print(f'{path.name}: {a.shape[1]}x{a.shape[0]}, {path.stat().st_size} bytes')


def plates(w, h, seed, smallest):
    """Cuts the picture into rectangles: x0, y0, x1, y1."""
    random = np.random.default_rng(seed)
    done, todo = [], [(0, 0, w, h)]
    while todo:
        x0, y0, x1, y1 = todo.pop()
        dx, dy = x1 - x0, y1 - y0
        if max(dx, dy) < smallest * 2 or (max(dx, dy) < smallest * 5 and random.random() < 0.3):
            done.append((x0, y0, x1, y1))
        elif dx > dy:
            cut = x0 + int(round(dx * random.choice([0.33, 0.5, 0.5, 0.67]) / 16)) * 16
            todo += [(x0, y0, cut, y1), (cut, y0, x1, y1)]
        else:
            cut = y0 + int(round(dy * random.choice([0.33, 0.5, 0.5, 0.67]) / 16)) * 16
            todo += [(x0, y0, x1, cut), (x0, cut, x1, y1)]
    return done


def panelled(w, h, seed, smallest, windows=False):
    """Colour, height, roughness, metalness and light of plated hull."""
    random = np.random.default_rng(seed)
    white, dark, accent = np.array([0.80, 0.795, 0.775]), np.array([0.36, 0.37, 0.39]), np.array([0.78, 0.33, 0.08])
    color = np.ones((h, w, 3)) * white
    height, rough, metal = np.zeros((h, w)), np.full((h, w), 0.45), np.zeros((h, w))
    light = np.zeros((h, w, 3))
    marks = Image.new('L', (w, h), 0)
    pen = ImageDraw.Draw(marks)
    seams = Image.new('L', (w, h), 0)
    seam = ImageDraw.Draw(seams)
    for x0, y0, x1, y1 in plates(w, h, seed, smallest):
        at = np.s_[y0:y1, x0:x1]
        kind = random.random()
        tone = dark if kind < 0.07 else (accent if kind > 0.99 else white * random.uniform(0.86, 1.05))
        color[at] = tone
        rough[at] = random.uniform(0.32, 0.58) if kind >= 0.07 else 0.62
        if 0.07 <= kind < 0.12:  # bare
            metal[at], color[at], rough[at] = 1.0, np.array([0.6, 0.6, 0.62]), 0.38
        height[at] = random.uniform(-0.8, 0.8)
        for inset in (0, 1):
            seam.rectangle([x0 + inset, y0 + inset, x1 - 1 - inset, y1 - 1 - inset], outline=255)
        if random.random() < 0.6 and min(x1 - x0, y1 - y0) > 60:  # rivets
            for x in np.arange(x0 + 12, x1 - 8, 24):
                for y in (y0 + 11, y1 - 12):
                    pen.ellipse([x - 2.5, y - 2.5, x + 2.5, y + 2.5], fill=255)
            for y in np.arange(y0 + 35, y1 - 30, 24):
                for x in (x0 + 11, x1 - 12):
                    pen.ellipse([x - 2.5, y - 2.5, x + 2.5, y + 2.5], fill=255)
        if random.random() < 0.25 and min(x1 - x0, y1 - y0) > 110:  # a hatch
            pad = 30
            seam.rounded_rectangle([x0 + pad, y0 + pad, x1 - pad, y1 - pad], 14, outline=255, width=3)
    seams_at, rivets = np.asarray(seams) / 255.0, np.asarray(marks) / 255.0
    if windows:
        glass = Image.new('L', (w, h), 0)
        frame = Image.new('L', (w, h), 0)
        g, f = ImageDraw.Draw(glass), ImageDraw.Draw(frame)
        lit = np.zeros((h, w, 3))
        for k in range(14):
            cx, cy = int((k + 0.5) * w / 14), h // 2
            f.rounded_rectangle([cx - 50, cy - 66, cx + 50, cy + 66], 30, fill=255)
            g.rounded_rectangle([cx - 36, cy - 52, cx + 36, cy + 52], 22, fill=255)
            if random.random() < 0.72:
                warm = np.array([1.0, 0.78, 0.5]) if random.random() < 0.8 else np.array([0.7, 0.86, 1.0])
                y = np.linspace(0, 1, 104)[:, None, None]
                x = np.linspace(-1, 1, 72)[None, :, None]
                lit[cy - 52:cy + 52, cx - 36:cx + 36] = warm * random.uniform(0.45, 1.0) * (0.45 + 0.55 * (1 - y)) * (1 - 0.35 * x * x)
        glass, frame = np.asarray(glass) / 255.0, np.asarray(frame) / 255.0
        rim = frame * (1 - glass)
        for a, value in ((height, 0.0), (metal, 0.0), (rough, 0.35)):
            a[:] = a * (1 - frame) + value * frame
        height += 3.0 * rim - 3.0 * glass
        color[:] = color * (1 - frame[..., None]) + frame[..., None] * np.array([0.16, 0.165, 0.18])
        color[:] = color * (1 - glass[..., None]) + glass[..., None] * 0.02
        rough[:] = rough * (1 - glass) + glass * 0.06
        seams_at, rivets = seams_at * (1 - frame), rivets * (1 - frame)
        light = lit * glass[..., None]
    grime = blurred(seams_at, 9.0)
    grime = np.clip(grime / 0.35, 0, 1) * np.clip(0.5 + 0.35 * noise(h, w, 70, seed + 1), 0, 1)
    worn = noise(h, w, 24, seed + 2)
    keep = (1 - 0.32 * grime) * (1 + 0.012 * worn)
    color *= keep[..., None]
    color *= (1 - 0.6 * seams_at)[..., None]
    rough = np.clip(rough + 0.16 * grime + 0.022 * worn, 0.04, 1.0)
    occlusion = np.clip(1 - 0.55 * blurred(seams_at, 2.5) / 0.5, 0.3, 1.0)
    height = blurred(height - 2.6 * seams_at + 1.3 * rivets, 0.8)
    return color, height, np.stack([occlusion, rough, metal], axis=2), light


def make_textures(out):
    color, height, surface, _ = panelled(2048, 2048, 11, 64)
    save(out / 'explorer_hull_color.jpg', color, 88)
    save(out / 'explorer_hull_normal.jpg', normals(height, 0.55) * 0.5 + 0.5, 90)
    save(out / 'explorer_hull_surface.jpg', surface, 85)
    color, height, surface, light = panelled(2048, 1024, 23, 64, windows=True)
    save(out / 'explorer_hab_color.jpg', color, 88)
    save(out / 'explorer_hab_normal.jpg', normals(height, 0.55) * 0.5 + 0.5, 90)
    save(out / 'explorer_hab_surface.jpg', surface, 85)
    save(out / 'explorer_hab_light.jpg', light, 85)
    # Bare metal: turned, with bands.
    n = 1024
    across = np.random.default_rng(5).normal(size=(n, 1)) * np.ones((1, n))
    turned = 0.35 * blurred(across, 1.2) + 0.25 * noise(n, n, 40, 6)
    bands = (np.arange(n) % 256 < 5)[:, None] * np.ones((1, n))
    shade = np.clip(0.93 + 0.03 * turned - 0.35 * blurred(bands, 1.5), 0, 1)
    save(out / 'explorer_metal_surface.jpg', np.stack([np.clip(1 - 0.5 * blurred(bands, 3.0), 0, 1), np.clip(0.72 + 0.11 * turned, 0.2, 1), shade], axis=2), 85)
    save(out / 'explorer_metal_normal.jpg', normals(0.12 * turned - 2.0 * blurred(bands, 1.2), 0.6) * 0.5 + 0.5, 88)
    # Foil: creases are where one flat piece meets another.
    random = np.random.default_rng(8)
    y, x = np.mgrid[0:n, 0:n].astype(np.float32)
    crinkled = np.full((n, n), -1e9, np.float32)
    for _ in range(420):
        cx, cy, a, b = *random.uniform(0, n, 2), *random.normal(0, 0.16, 2)
        dx, dy = (x - cx + n / 2) % n - n / 2, (y - cy + n / 2) % n - n / 2
        crinkled = np.maximum(crinkled, a * dx + b * dy - 0.006 * (dx * dx + dy * dy))
    save(out / 'explorer_foil_normal.jpg', normals(blurred(crinkled, 1.0), 1.1) * 0.5 + 0.5, 88)


def main():
    out = Path(sys.argv[1])
    out.mkdir(parents=True, exist_ok=True)
    for make in (make_hab, make_hull, make_metal, make_foil, make_boom, make_textures):
        make(out)


if __name__ == '__main__':
    main()
