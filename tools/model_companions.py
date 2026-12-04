"""Recover editable Prime CMDL corner normals from catalogued companion models."""
import argparse
from collections import defaultdict
from dataclasses import dataclass
from functools import lru_cache
import hashlib
from itertools import permutations, product
import json
import math
import os
from pathlib import Path
import struct
import subprocess
import sys
import tempfile

from analyze_materials import read_materials

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "examples"))
from samus_project import components, descriptors, mount, quote, section, userdata


def triangles(opcode, vertices):
    kind = opcode & 0xf8
    if kind == 0x90 and len(vertices) % 3 == 0:
        return vertices
    result = []
    if kind not in (0x98, 0xa0):
        raise ValueError(f"Unsupported GX primitive {opcode:#x}")
    for i in range(2, len(vertices)):
        if kind == 0xa0:
            result.extend((vertices[0], vertices[i-1], vertices[i]))
        elif i % 2:
            result.extend((vertices[i-1], vertices[i-2], vertices[i]))
        else:
            result.extend(vertices[i-2:i+1])
    return result


@dataclass
class Surface:
    slot: int
    layout: list
    batches: list

    def corners(self):
        return [corner for batch in self.batches for corner in batch]


class Model:
    def __init__(self, data):
        magic, version, self.flags = struct.unpack_from(">III", data)
        if (magic, version) != (0xdeadbabe, 2):
            raise ValueError("Expected a Prime revision 2 CMDL")
        count, self.sets = struct.unpack_from(">II", data, 36)
        offset = (44 + count*4 + 31) & ~31
        chunks = []
        for size in struct.unpack_from(f">{count}I", data, 44):
            chunks.append(data[offset:offset+size])
            offset += size
        materials = read_materials(chunks[0])[1]
        self.surfaces = []
        needed = defaultdict(int)
        for chunk in chunks[self.sets + 5 + bool(self.flags & 4):]:
            slot, = struct.unpack_from(">I", chunk, 12)
            material = materials[slot]["raw"]
            textures, = struct.unpack_from(">I", material, 4)
            vat, = struct.unpack_from(">I", material, 8 + 4*textures)
            layout = descriptors(vat)
            if vat >> 24 or [name for name, _ in layout[:2]] != ["Position", "Normal"]:
                raise ValueError("Unsupported corner layout for a catalogued CMDL")
            vertex = struct.Struct(
                ">" + "".join("H" if mode == "Index16" else "B" for _, mode in layout))
            offset = (44 + int.from_bytes(chunk[28:32], "big") + 31) & ~31
            batches = []
            while offset < len(chunk) and chunk[offset]:
                op, length = struct.unpack_from(">BH", chunk, offset)
                if op & 7 == 2:
                    raise ValueError("Catalogued models must use float texture coordinates")
                offset += 3
                end = offset + vertex.size * length
                vertices = list(vertex.iter_unpack(chunk[offset:end]))
                batches.append(triangles(op, vertices))
                for j, (name, _) in enumerate(layout):
                    needed[name] = max(needed[name], 1 + max(v[j] for v in vertices))
                offset = end
            self.surfaces.append(Surface(slot, layout, batches))

        def table(i, fmt, minimum):
            chunk = chunks[self.sets+i]
            row = struct.Struct(">" + fmt)
            n = len(chunk) // row.size
            while n > minimum:
                last = (n - 1) * row.size
                if len(chunk) - last >= 32 or any(chunk[last:n * row.size]):
                    break
                n -= 1
            return list(row.iter_unpack(chunk[:n*row.size]))

        self.positions = table(0, "3f", needed["Position"])
        self.normals = table(1, "3h" if self.flags & 2 else "3f", needed["Normal"])
        if self.flags & 2:
            self.normals = [tuple(x/16384 for x in row) for row in self.normals]
        self.colors = table(2, "4B", max(needed["Color0"], needed["Color1"]))
        self.uvs = table(3, "2f", max((n for k, n in needed.items()
                         if k.startswith("TexCoord")), default=0))


FLOAT3 = struct.Struct(">3f")
ORDERS = tuple(permutations(range(3)))
NEIGHBORS = tuple(product((-1, 0, 1), repeat=3))


def recovered_corners(target, surface, donor, link):
    """Return only splits whose every occurrence has unambiguous float normals."""
    corners = surface.corners()
    points = [target.positions[c[0]] for c in corners]
    tolerance = max(4e-6, 6e-5 * max(max(axis)-min(axis) for axis in zip(*points)))
    rotation = list(zip(*link["rotation"]))
    scale, translation = link["scale"], link["translation"]

    def rotate(v):
        return tuple(sum(x*y for x, y in zip(v, column)) for column in rotation)

    def cell(triangle):
        return tuple(math.floor(sum(axis)/(3*tolerance)) for axis in zip(*triangle))

    def close(a, b, limit):
        return all(abs(x - y) <= limit for x, y in zip(a, b))

    spatial = defaultdict(list)
    for i in link["donorSurfaces"]:
        source = donor.surfaces[i].corners()
        for j in range(0, len(source), 3):
            tri = source[j:j+3]
            p = [tuple(scale*x+y for x, y in zip(rotate(donor.positions[c[0]]), translation))
                 for c in tri]
            n = [FLOAT3.unpack(FLOAT3.pack(*rotate(donor.normals[c[1]]))) for c in tri]
            spatial[cell(p)].append((p, n))
    groups = defaultdict(list)
    for i, corner in enumerate(corners):
        groups[corner].append(i)
    observed = {}
    for j in range(0, len(corners), 3):
        p = points[j:j+3]
        normal = [target.normals[c[1]] for c in corners[j:j+3]]
        key = cell(p)
        candidates = [set(), set(), set()]
        for delta in NEIGHBORS:
            for q, n in spatial.get(tuple(x+y for x, y in zip(key, delta)), ()):
                for order in ORDERS:
                    if not all(close(p[k], q[l], tolerance) for k, l in enumerate(order)):
                        continue
                    if not all(close(normal[k], n[l], 0.00024) for k, l in enumerate(order)):
                        continue
                    for k, l in enumerate(order):
                        candidates[k].add(n[l])
        for k, options in enumerate(candidates):
            if len(options) == 1:
                value, = options
                if all(math.trunc(x*16384) == y*16384 for x, y in zip(value, normal[k])):
                    observed[j+k] = value
    result = {}
    for indices in groups.values():
        if all(i in observed for i in indices) and len({observed[i] for i in indices}) > 1:
            result.update((i, observed[i]) for i in indices)
    return result


def model_source(model, recovered, material_sets):
    normals = list(model.normals)
    indices = {}
    meshes = []
    channels = set()
    for i, surface in enumerate(model.surfaces):
        changes = recovered.get(i, {})
        offset = 0
        batches = []
        for batch in surface.batches:
            modified = []
            for j, corner in enumerate(batch):
                n = changes.get(offset + j)
                if n is not None and n != model.normals[corner[1]]:
                    key = (corner[1], n)
                    if key not in indices:
                        indices[key] = len(normals)
                        normals.append(n)
                    corner = (corner[0], indices[key], *corner[2:])
                modified.append(corner)
            offset += len(batch)
            batches.append(modified)
        coords = [model.positions[c[0]] for b in batches for c in b]
        layout = [(quote(k), quote(v)) for k, v in surface.layout]
        channels.update(k for k, _ in surface.layout)
        meshes.append((quote(f"Surface_{i}"), quote(str(surface.slot)), tuple(map(min, zip(*coords))),
                       tuple(map(max, zip(*coords))), layout, batches))
    attrs = {"Position": model.positions, "Normal": normals}
    if model.colors:
        attrs["Color0"] = model.colors
    for k in sorted(channels):
        if k.startswith("TexCoord"):
            attrs[k] = model.uvs
        if k.startswith("Color"):
            attrs[k] = model.colors
    rows = [(quote(k), *map(quote, components(k)), 0, a) for k, a in attrs.items()]
    return (userdata("chirp_model", modelFlags=model.flags, materialSets=list(map(quote, material_sets)))
            + section("vertex_attributes", rows) + section("meshes", meshes))


def run(args):
    db = json.loads(args.database.read_text())
    if db["version"] != 1:
        raise ValueError("Unsupported companion database version")
    aid = f"{int(args.asset_id, 16):08X}"
    if aid not in db["targets"]:
        raise ValueError(f"No verified companion for {aid}")
    target_entry = db["targets"][aid]
    mounts = [mount(p) for p in args.pak]

    @lru_cache(maxsize=None)
    def fetch(key):
        for read in mounts:
            try:
                data = read("CMDL", int(key, 16))
            except KeyError:
                continue
            if len(data) < 44 or data[:8] != bytes.fromhex("DEADBABE00000002"):
                continue
            count = int.from_bytes(data[36:40], "big")
            header = 44 + count * 4
            if header > len(data):
                continue
            size = ((header + 31) & ~31) + sum(struct.unpack_from(f">{count}I", data, 44))
            if size <= len(data) and hashlib.sha256(data[:size]).hexdigest() == db["models"][key]["sha256"]:
                return Model(data)
        return None

    target = fetch(aid)
    if target is None:
        raise ValueError(f"Missing catalogued target payload {aid}")
    changes = {}
    for s in target_entry:
        for link in s["companions"]:
            peer = fetch(link["assetID"])
            if peer is not None:
                changes[s["surface"]] = recovered_corners(
                    target, target.surfaces[s["surface"]], peer, link)
                if not changes[s["surface"]]:
                    raise ValueError(f"Companion yielded no split for surface {s['surface']}")
                break
        else:
            raise ValueError(f"Missing companion payload for surface {s['surface']}")
    default_folder = db["models"][aid]["source"].removesuffix(".chirm")+".materials"
    sets = args.material_set or [default_folder +
                                 (f"/Set {i}" if i else "") + "/Default.chirm" for i in range(target.sets)]
    valid_sets = all(p.startswith("$/") and (args.project_root / p[2:]).is_file() for p in sets)
    if len(sets) != target.sets or not valid_sets:
        raise ValueError("Supply the uncooked material sets under --project-root, or use --material-set")
    if args.output.exists():
        raise FileExistsError(args.output)
    with tempfile.TemporaryDirectory(dir=args.output.parent) as td:
        tmp = Path(td)
        source = tmp/"model.chirm"
        source.write_text(model_source(target, changes, sets))
        formatted = tmp/"formatted.chirm"
        subprocess.run([args.tool, "format", source, formatted,
                       "--project-root", args.project_root], check=True)
        # Publish the complete document without replacing a concurrently created one.
        os.link(formatted, args.output)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("asset_id", help="Eight-digit Prime CMDL asset ID")
    parser.add_argument("output", type=Path, help="New canonical model CHIRM")
    parser.add_argument("--pak", type=Path, nargs="+", required=True)
    parser.add_argument("--project-root", type=Path, required=True)
    parser.add_argument("--material-set", action="append",
                        help="Project-relative $/ material set CHIRM, in slot order")
    parser.add_argument("--database", type=Path, default=ROOT/"data/prime1-model-companions.json")
    parser.add_argument("--tool", default="retro-chirp")
    try:
        run(parser.parse_args())
    except (OSError, ValueError, subprocess.CalledProcessError) as error:
        parser.exit(1, f"{error}\n")
