"""Build an editable Prime 1 material-name catalog from GameCube PAKs.

Run: python tools/analyze_materials.py OUT.json PAK... --name-map NAMES.json
NAMES.json maps confirmed cooked resource paths to hexadecimal asset IDs.
The scanner requires libxxhash and writes a stable hash-to-label JSON object.
"""
import argparse
import ctypes
import ctypes.util
import json
import re
import struct
import zlib
from collections import Counter
from pathlib import Path, PurePosixPath


UV_PARAMETER_COUNTS = (0, 0, 4, 2, 4, 4, 0, 2, 9)


class Reader:
    def __init__(self, b):
        self.b = b
        self.n = 0

    def read(self, format_value):
        format_value = '>' + format_value
        a = struct.unpack_from(format_value, self.b, self.n)
        self.n += struct.calcsize(format_value)
        return a

    def word(self):
        return self.read('I')[0]

    def words(self):
        return self.read(str(self.word()) + 'I')


def read_materials(section):
    material_data = Reader(section)
    tex = material_data.words()
    ends = material_data.words()
    start = material_data.n
    materials = []
    for end in ends:
        begin = material_data.n
        flags = material_data.word()
        indices = material_data.words()
        material_data.read('II')  # Vertex attributes and unique group ID
        if flags & 8:
            material_data.words()  # Konst color table
        blend = material_data.read('HH')
        if flags & 1024:
            material_data.word()  # Indirect texture slot
        material_data.words()  # Color channel controls
        stages = [material_data.read('IIII4B') for i in range(material_data.word())]
        orders = [material_data.read('HBB') for _ in stages]
        gen = material_data.words()
        material_data.word()  # UV animation section size
        animations = []
        for _ in range(material_data.word()):
            mode = material_data.word()
            if mode >= len(UV_PARAMETER_COUNTS):
                raise ValueError(f"unknown Prime UV animation mode {mode}")
            params = material_data.read(f"{UV_PARAMETER_COUNTS[mode]}f")
            animations.append((mode, params))
        if material_data.n - start != end:
            raise ValueError(f"material {len(materials)} does not end at declared offset {end}")
        materials.append(dict(raw=section[begin:material_data.n], flags=flags,
                              indices=indices, blend=blend, stages=stages,
                              orders=orders, gen=gen, animations=animations))
    return tex, materials


# Texture basenames provide physical clues that the GX pipeline alone cannot
# distinguish. Only inspect a live, non-lightmap, non-effect color binding.
SURFACES = (
    ("Glass", r"glass|stainedpane"),
    ("Crystal", r"crystal|quartz"),
    ("Phazon", r"pha[sz]on"),
    ("Lava", r"lava|magma|molten"),
    ("Snow", r"snow|frost"),
    ("Ice", r"(?:^|[0-9_])ice|icesheet|icicle|frozen|blackice"),
    ("Water", r"water|ripple|caustic|waterfall"),
    ("Sand", r"sand"),
    ("Mud", r"mud"),
    ("Rock", r"rock|stone|boulder|cliff|stalag|stalac"),
    ("Concrete", r"concrete|concwall|conctile|conccrack|(?:^|_)conc(?:_|c$)"),
    ("Soil", r"soil|ground|dirt|earth|sediment"),
    ("Wood", r"wood|bark|trunk|roots?"),
    ("Foliage", r"leaf|leaves|fern|foliage|grass|moss|vine|flower|petal|plant|fungi"),
    ("Organic", r"flesh|skin|(?:^|_)face(?:[._0-9]|$)|tendon|sinew|muscle|vein|organic|carapace|chitin"),
    ("Plastic", r"plastic|polymer"),
    ("Rubber", r"rubber"),
    ("Fabric", r"fabric|cloth|leather"),
    ("Rusted Metal", r"rust|corrod"),
    ("Metallic", r"metal|metel|steel|iron|copper|bronze|alumin|chrome|rebar"),
    ("Grating", r"grating|grate|grill"),
    ("Pipe", r"pipe|tube|hose|spout|faucet"),
    ("Cable", r"cable|wire"),
    ("Console", r"console|computer|monitor|display|screen"),
    ("Lamp", r"lamp|lightbox|bulb|upperlight|(?:^|_)light[0-9]"),
    ("Vent", r"venthole|ventsha|sidevent|(?:^|_)vent[0-9c_]"),
    ("Machinery", r"machine|generator|genreator|hardrive|heater|gearbox"),
    ("Container", r"canister|cannister|crate"),
    ("Hardware", r"latch|lockfront|lock_front|hinge|bolt|rivet"),
    ("Plate", r"plate[0-9c_s]|^plates?$"),
    ("Trim", r"trim|edging|(?:^|_)rim(?:c|med|[0-9_])"),
    ("Tile", r"tile"),
    ("Panel", r"panel|panl"),
    ("Floor", r"floor|walkway"),
    ("Wall", r"wall"),
    ("Ceiling", r"ceiling"),
    ("Door", r"door|hatch"),
    ("Support", r"brace|truss|guardrail|rail[0-9]|railing|girder|support|strut|pillar"),
)
SURFACES = tuple((label, re.compile(pattern)) for label, pattern in SURFACES)
BODY_PARTS = {"head", "chest", "face", "torso", "arm", "arms", "leg", "legs", "gun"}


def tev_inputs(word):
    return tuple((word >> shift) & 31 for shift in (0, 5, 10, 15))


def contributing_args(inputs, operation, alpha):
    """Simplify the fixed selectors in D +/- mix(A, B, C)."""
    a, b, c, d = inputs
    zero = 7 if alpha else 15
    if operation >= 8:  # Compare modes add C to D when the comparison passes.
        return (d,) if c == zero else inputs
    if c == zero or a == b:
        return (a, d)
    if not alpha and c == 12:  # GX_CC_ONE
        return (b, d)
    return inputs


def active_samples(stages):
    """Follow live RGB and alpha register dependencies back from the final TEV output."""
    if not stages:
        return []
    # GX outputs the RGB and alpha destinations of the last stage.
    live = {(stages[-1][2] >> 9 & 3, False), (stages[-1][3] >> 9 & 3, True)}
    samples = []
    for stage in reversed(stages):
        dependencies = set()
        outputs = set()
        color_sample = alpha_sample = False
        for alpha in (False, True):
            op = stage[2 + alpha]
            output = (op >> 9 & 3, alpha)
            if output not in live:
                continue
            outputs.add(output)
            args = contributing_args(tev_inputs(stage[alpha]), op & 15, alpha)
            for arg in args:
                if alpha:
                    if arg < 4:
                        dependencies.add((arg, True))
                    elif arg == 4:
                        alpha_sample = True
                elif arg < 8:
                    dependencies.add((arg // 2, bool(arg & 1)))
                elif arg == 8:
                    color_sample = True
                elif arg == 9:
                    alpha_sample = True
        live.difference_update(outputs)
        live.update(dependencies)
        samples.append((color_sample, alpha_sample))
    return list(reversed(samples))


def uv_motion(animation):
    if animation:
        mode, params = animation
        if mode == 2 and any(params[2:4]):
            return "Scrolling"
        if mode == 3 and params[1]:
            return "Rotating"
        if mode in (4, 5) and params[0] and abs(params[1]) > 1 and params[2]:
            return "Filmstrip"
    return ""


def material_label(data, textures, names):
    physical = region = ""
    motion = []
    reflected = metallic_mask = emissive = textured = lightmapped = alpha_texture = False
    for stage, (_, tex, coord), (rgb, alpha) in zip(
            data["stages"], data["orders"], active_samples(data["stages"])):
        if tex == 255 or coord == 255 or not (rgb or alpha):
            continue
        gen = data["gen"][coord]
        matrix = gen >> 9 & 31
        animation = None if matrix == 30 else data["animations"][matrix // 3]
        effect = uv_motion(animation)
        if effect and effect not in motion:
            motion.append(effect)
        alpha_texture |= alpha
        if not rgb:
            continue
        textured = True
        texture_id = textures[data["indices"][tex]]
        stem = PurePosixPath(names.get(texture_id, "")).stem.lower()
        args = tev_inputs(stage[0])
        additive_layer = (stage[2] & 15) == 0 and args in ((15, 8, 12, 0), (15, 12, 8, 0))
        if "lightmap" in stem or (data["flags"] & 0x800 and args == (15, 4, 8, 10)):
            lightmapped = True
            continue
        if gen >> 4 & 31 == 1 and animation and animation[0] in (0, 1, 7):
            reflected = True
            metallic_mask |= args == (15, 6, 8, 0)
            continue
        if additive_layer:
            # Adds a texture directly to the prior color without raster lighting.
            emissive = True
            continue
        # A reflectivity mask in a scratch register modulates a later layer.
        if "reflectiv" in stem or "reflected" in stem:
            continue
        if not physical:
            physical = next((label for label, pattern in SURFACES if pattern.search(stem)), "")
        if not region:
            region = " ".join(word.title() for word in re.split(r"[^a-z0-9]+", stem)
                              if word in BODY_PARTS)

    dst, src = data["blend"]
    additive = (src, dst) == (1, 1)
    translucent = (src, dst) == (4, 5)
    if additive:
        base = physical or "Glow"
    elif physical:
        base = physical
    elif metallic_mask and region and not translucent:
        base = "Metallic"
    elif reflected:
        base = "Reflective"
    elif translucent:
        base = "Surface"
    elif textured:
        base = "Diffuse"
    else:
        base = "Alpha Mask" if alpha_texture else "Untextured"

    words = motion.copy()
    if lightmapped:
        words.append("Lightmapped")
    if additive:
        words.append("Additive")
    elif translucent:
        words.append("Translucent")
    if reflected and base not in ("Metallic", "Reflective"):
        words.append("Glossy" if base == "Plastic" else "Reflective")
    words.append(base)
    if emissive and not additive:
        words.append("Emissive")
    if region:
        words.append(region)
    return " ".join(words)


def sections(tag, data):
    if tag == b"CMDL":
        if struct.unpack_from(">II", data) != (0xDEADBABE, 2):
            raise ValueError("unsupported CMDL")
        count, sets = struct.unpack_from(">II", data, 36)
        table, first = 44, 0
    else:
        if struct.unpack_from(">II", data) != (0xDEADBEEF, 15):
            raise ValueError("unsupported MREA")
        count, first = struct.unpack_from(">II", data, 60)
        table, sets = 96, 1
    sizes = struct.unpack_from(f">{count}I", data, table)
    if first + sets > count:
        raise ValueError("material set outside section table")
    offset = ((table + 4 * count + 31) & ~31) + sum(sizes[:first])
    for size in sizes[first:first + sets]:
        if offset + size > len(data):
            raise ValueError("material section extends beyond resource")
        yield data[offset:offset + size]
        offset += size


def resources(pak):
    with pak.open("rb") as f:
        def word():
            return struct.unpack(">I", f.read(4))[0]
        if (word(), word()) != (0x30005, 0):
            raise ValueError(f"unsupported PAK {pak}")
        for _ in range(word()):
            f.read(8)
            size = word()
            f.seek(size, 1)
        count = word()
        file_size = pak.stat().st_size
        if f.tell() + 20 * count > file_size:
            raise ValueError(f"{pak}: invalid or unsupported Prime 1 resource table")
        entries = [struct.unpack(">I4sIII", f.read(20)) for _ in range(count)]
        seen = set()
        for compressed, tag, asset, size, offset in entries:
            if tag not in (b"CMDL", b"MREA") or (tag, asset, offset) in seen:
                continue
            seen.add((tag, asset, offset))
            if offset + size > file_size:
                raise ValueError(f"{pak}: {tag.decode()} {asset:08X} extends beyond PAK")
            f.seek(offset)
            raw = f.read(size)
            if compressed:
                expected, = struct.unpack_from(">I", raw)
                raw = zlib.decompress(raw[4:])
                if len(raw) != expected:
                    raise ValueError("bad compressed size")
            yield tag, asset, raw


def analyze(paks, names):
    # Seed-zero XXH64 over the native material record followed by the big-endian
    # asset IDs bound to its local texture indices, in binding order.
    lib = ctypes.CDLL(ctypes.util.find_library("xxhash") or "libxxhash.so.0")
    hash64 = lib.XXH64
    hash64.argtypes = [ctypes.c_char_p, ctypes.c_size_t, ctypes.c_uint64]
    hash64.restype = ctypes.c_uint64
    records, catalog, counts, owners = {}, {}, Counter(), set()
    used_textures = set()
    asset_ids = set()
    for pak in sorted(paks):
        local = Counter()
        for tag, asset, raw in resources(pak):
            local[tag.decode()] += 1
            asset_ids.add((tag, asset))
            owner = tag, asset, hash64(raw, len(raw), 0)
            if owner in owners:
                continue
            owners.add(owner)
            counts[tag.decode()] += 1
            for index, section in enumerate(sections(tag, raw)):
                try:
                    textures, materials = read_materials(section)
                except (IndexError, ValueError, struct.error) as exc:
                    raise ValueError(f"{pak.name} {tag.decode()} {asset:08X} material set {index}: {exc}") from exc
                counts["sets"] += 1
                for mat in materials:
                    binding = [textures[i] for i in mat["indices"]]
                    used_textures.update(binding)
                    key = mat["raw"] + struct.pack(f">{len(binding)}I", *binding)
                    digest = f"{hash64(key, len(key), 0):016X}"
                    if digest in records and records[digest] != key:
                        raise ValueError(f"material hash collision at {digest}")
                    if digest not in records:
                        records[digest] = key
                        catalog[digest] = material_label(mat, textures, names)
                    counts["slots"] += 1
        print(f"{pak.name}: {local['CMDL']} CMDL, {local['MREA']} MREA")
    print(dict(counts), "distinct material keys", len(catalog), "distinct labels", len(set(catalog.values())))
    print(f"{len(asset_ids)} distinct (type, ID) pairs; {len(owners)} distinct (type, ID, content) records")
    print(f"{len(used_textures.intersection(names))}/{len(used_textures)} bound texture IDs have confirmed texture names")
    return dict(sorted(catalog.items()))


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("output", type=Path)
    parser.add_argument("paks", nargs="+", type=Path)
    parser.add_argument("--name-map", required=True, type=Path)
    args = parser.parse_args()
    names = {int(asset, 16): path for path, asset in json.loads(args.name_map.read_text()).items()
             if path.lower().endswith(".txtr")}
    result = analyze(args.paks, names)
    args.output.write_text(json.dumps(result, indent=2) + "\n")
