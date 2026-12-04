from functools import partial
from pathlib import Path
from tempfile import TemporaryDirectory

import bpy

from . import _retro
from .animation import animation_node
from .material_names import describe_material, slot_names

base = None


def surface_records(doc):
    user = dict(base.rows(doc, "userdata"))
    retro = dict(user.get("retro", []))
    return {int(key): dict(fields) for key, fields in retro.get("surfaceRanges", [])}


def accepts(doc):
    return "materialSets" in doc["namespaces"].get("retro", {}) or bool(surface_records(doc))


def index_records(doc):
    records = surface_records(doc)
    geometry = base.rows(doc, "meshes")
    indexed = {}
    for source, record in records.items():
        mesh, first, count = (record[k] for k in ("mesh", "firstPrimitive", "primitiveCount"))
        if not 0 <= mesh < len(geometry) or min(first, count) < 0 or first + count > len(geometry[mesh][5]):
            raise ValueError(f"Invalid Retro primitive range for surface {source}")
        for prim in range(first, first + count):
            if (mesh, prim) in indexed:
                raise ValueError("Overlapping Retro surface ranges")
            indexed[mesh, prim] = (source, record)
    if records and len(indexed) != sum(len(row[5]) for row in geometry):
        raise ValueError("Incomplete Retro surface ranges")
    return indexed


def named_material_set(path, root):
    materials = []
    labels = []
    enum = base.gx_nodes.enum
    for setup, bindings in _retro.samples(path, str(root)):
        row = base.rows(base._chirp.parse(setup), "materials")[0]
        stages = [(tuple(enum("TevColorArg", a) for a in color[:4]), enum("TevOp", color[4]))
                  for color, _, _, _ in row[1]]
        mode, src, dst, _ = row[7][5]
        blend = (mode in (1, "Blend"), enum("BlendFactor", src), enum("BlendFactor", dst))
        labels.append(describe_material(stages, bindings, blend))
        materials.append((row, bindings))
    return [(row, bindings, label) for (row, bindings), label in zip(materials, slot_names(labels))]


class ModelMaterials:
    def __init__(self, doc, root):
        self.root = root
        self.doc = doc
        self.ranges = index_records(doc)
        self.images = {}
        self.masks = {}
        paths = doc["namespaces"].get("retro", {}).get("materialSets", [])
        self.set_names = list(paths)
        self.sets = [named_material_set(path, root) for path in paths]
        self.renderer = base.MaterialRenderer()
        for _, record in self.ranges.values():
            slot = record["materialIndex"]
            self.masks[slot] = self.masks.get(slot, 0) | record["lightmapChannels"]
            if record["lightmapChannels"] and not self.sets:
                raise ValueError(f"Surface uses a lightmap but material set for slot {slot} is missing")

    def model_groups(self, name):
        records = surface_records(self.doc)
        if not any("worldModel" in record for record in records.values()):
            return None
        # Each output row is one connected component from the native uncooker.
        # A row spanning two world models is evidence of a verified shared edge.
        worlds_by_row = [set() for _ in base.rows(self.doc, "meshes")]
        for record in records.values():
            if "worldModel" not in record:
                raise ValueError("Missing world model for a Retro surface")
            worlds_by_row[record["mesh"]].add(record["worldModel"])

        parents = {}
        def root(world):
            parents.setdefault(world, world)
            while parents[world] != world:
                parents[world] = parents[parents[world]]
                world = parents[world]
            return world

        for worlds in worlds_by_row:
            if not worlds:
                raise ValueError("Missing world model for a Retro mesh")
            first = min(worlds)
            for world in worlds:
                a, b = root(first), root(world)
                parents[max(a, b)] = min(a, b)
        groups = {}
        for row, worlds in enumerate(worlds_by_row):
            world = root(min(worlds))
            groups.setdefault(f"{name}.WorldModel.{world}", []).append(row)
        return groups

    def binding(self, mesh, prim, default):
        if self.ranges:
            return str(self.ranges[mesh, prim][1]["materialIndex"])
        return default

    def material(self, binding):
        return self.material_for_set(binding, 0)

    def material_for_set(self, binding, index):
        slot = int(binding)
        samples = []
        if self.sets:
            materials = self.sets[index]
            if not 0 <= slot < len(materials):
                raise ValueError(f"Unbound Retro material slot {slot}")
            row, bindings, label = materials[slot]
            for binding in bindings:
                if binding is None:
                    samples.append(None)
                    continue
                reference, source, animation = binding
                if 4 <= source < 12:
                    channel = f"TexCoord{source-4}"
                elif source in (0,1):
                    channel = ("Position","Normal")[source]
                else:
                    raise ValueError(f"Unsupported Retro texgen source {source}")
                if reference not in self.images:
                    with TemporaryDirectory() as folder:
                        filename, wrap_s, wrap_t, mag = _retro.preview_image(reference, str(self.root), folder)
                        image = bpy.data.images.load(filename, check_existing=False)
                        try:
                            if min(image.size) == 0 or not image.has_data:
                                raise ValueError(f"Could not decode {reference}")
                            image.name = Path(reference).stem
                            image.colorspace_settings.name = "Non-Color"
                            image.alpha_mode = "CHANNEL_PACKED"
                            image.pack()
                            image.filepath_raw = "//" + image.name + Path(filename).suffix
                            image.packed_files[0].filepath = image.filepath_raw
                        except Exception:
                            bpy.data.images.remove(image)
                            raise
                    self.images[reference] = (image, wrap_s, wrap_t, mag)
                image, wrap_s, wrap_t, mag = self.images[reference]
                transform = None
                if animation:
                    mode, params = animation
                    transform = partial(animation_node, mode=mode, params=params, source=source)
                samples.append(base.TextureStage(image, channel, wrap_s, wrap_t, mag, transform))
            used = {b[1]-4 for b in bindings if b and 4 <= b[1] < 12}
            if any(self.masks.get(slot, 0) & (1 << ch) and ch not in used for ch in range(8)):
                raise ValueError(f"Material {slot} has no texture stage for its lightmap channel")
            return self.renderer.gx_material(label, row, samples)
        return self.renderer.material(f"Retro material {slot}", samples)


def open(doc, root):
    return ModelMaterials(doc, root)


def export_ranges(doc, primitives, updates):
    by_primitive = index_records(doc)
    if not by_primitive:
        # Each authored mesh still has one material unless the user reassigned faces.
        for mesh_index, mesh in enumerate(updates["meshes"]):
            bindings = {slot for _, _, dst, _, slot in primitives if dst == mesh_index}
            if len(bindings) > 1:
                break
        else:
            return
    masks = {}
    for _, record in by_primitive.values():
        masks.setdefault(record["materialIndex"], set()).add(record["lightmapChannels"])
    groups = []
    for src_mesh, src_prim, mesh, prim, binding in primitives:
        if not isinstance(binding, str) or not binding.isdecimal():
            raise ValueError("Assign an existing Retro material slot before export")
        slot = int(binding)
        old_id, old = by_primitive.get((src_mesh, src_prim), (None, {}))
        if old.get("materialIndex") == slot:
            mask = old["lightmapChannels"]
        else:
            choices = masks.get(slot, {0})
            if len(choices) != 1:
                raise ValueError(f"Ambiguous lightmap channel for material slot {slot}")
            mask = next(iter(choices))
        identity = (src_mesh, old_id, mesh, slot, mask)
        if groups and groups[-1][0] == identity and groups[-1][1]["firstPrimitive"] + groups[-1][1]["primitiveCount"] == prim:
            groups[-1][1]["primitiveCount"] += 1
        else:
            record = dict(old)
            record.update(mesh=mesh, firstPrimitive=prim, primitiveCount=1,
                          materialIndex=slot, lightmapChannels=mask)
            groups.append((identity, record))
    user = dict(base.rows(doc, "userdata"))
    retro = dict(user.get("retro", []))
    # Keep cooked surface IDs across connected components and multi-primitive surfaces.
    next_id = max((source for source, _ in by_primitive.values()), default=-1) + 1
    records = {}
    for identity, record in groups:
        source = identity[1]
        if source is None or source in records:
            source = next_id
            next_id += 1
        records[source] = list(record.items())
    retro["surfaceRanges"] = [(str(i), r) for i, r in sorted(records.items())]
    user["retro"] = list(retro.items())
    updates["userdata"] = list(user.items())
