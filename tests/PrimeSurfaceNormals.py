"""Compare surface-normal bytes cooked from canonical CHIRM against a set of retail PAKs."""
import argparse
import hashlib
import struct
import subprocess
import sys
import tempfile
from pathlib import Path

from PrimeCanonicalModel import split_cmdl

repo = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(repo / "tools"))
sys.path.insert(0, str(repo / "examples"))
from analyze_materials import read_materials, resources
from samus_project import quote, section, userdata


def triangle_corners(opcode, vertices):
    if opcode == 0x90:
        if len(vertices) % 3:
            raise ValueError("Incomplete GX triangle list")
        yield from vertices
    elif opcode in (0x98, 0xa0):
        for i in range(2, len(vertices)):
            if opcode == 0xa0:
                yield from (vertices[0], vertices[i - 1], vertices[i])
            elif i % 2:
                yield from (vertices[i - 1], vertices[i - 2], vertices[i])
            else:
                yield from vertices[i - 2:i + 1]
    else:
        raise ValueError(f"Unexpected GX primitive {opcode:#x}")


def position_batches(surface, material):
    textures, = struct.unpack_from(">I", material, 4)
    descriptor, = struct.unpack_from(">I", material, 8 + 4 * textures)
    selectors = (descriptor >> 24).bit_count()
    modes = [(descriptor >> (2 * i)) & 3 for i in range(12)]
    assert modes[0], "Surface requires a position field"
    corner = struct.Struct(">" + "B" * selectors + "".join("H" if m == 3 else "B" for m in modes if m))
    extra, = struct.unpack_from(">I", surface, 28)
    offset = (44 + extra + 31) & ~31
    while offset < len(surface) and surface[offset]:
        opcode, count = struct.unpack_from(">BH", surface, offset)
        offset += 3
        end = offset + count * corner.size
        vertices = [v[selectors] for v in corner.iter_unpack(surface[offset:end])]
        yield [(i, 0, 0) for i in triangle_corners(opcode & 0xf8, vertices)]
        offset = end


def check(tool, fixture, root, data, target):
    flags, sets, chunks = split_cmdl(data)
    surfaces = chunks[sets + 5 + bool(flags & 4):]
    if not surfaces:
        return 0
    materials = read_materials(chunks[0])[1]
    position_bytes = chunks[sets]
    positions = list(struct.iter_unpack(">3f", position_bytes[:len(position_bytes) // 12 * 12]))

    # Only positions, winding and primitive boundaries from the retail geometry enter the source.
    # The fixture supplies a single material with valid normal and UV indices.
    attributes = [
        (quote("Position"), quote("PositionXyz"), quote("Float"), 0, positions),
        (quote("Normal"), quote("NormalXyz"), quote("Float"), 0, [(0, 0, 1)]),
        (quote("TexCoord0"), quote("TexCoordSt"), quote("Float"), 0, [(0, 0)]),
    ]
    layout = [(a[0], quote("Index16")) for a in attributes]
    meshes = []
    for i, surface in enumerate(surfaces):
        slot, = struct.unpack_from(">I", surface, 12)
        batches = list(position_batches(surface, materials[slot]["raw"]))
        meshes.append((quote(f"Surface_{i}"), quote("0"), (0, 0, 0), (0, 0, 0), layout, batches))

    source, output = root / "model.chirm", root / "model.cmdl"
    source.write_text(userdata("chirp_model", materialSets=[quote("$/Default.chirm")])
                      + section("vertex_attributes", attributes) + section("meshes", meshes))
    output.unlink(missing_ok=True)
    subprocess.run([tool, "cook", source, output, "--project-root", fixture, "--target", target], check=True)
    flags, sets, cooked = split_cmdl(output.read_bytes())
    for i, (expected, actual) in enumerate(zip(surfaces, cooked[sets + 5 + bool(flags & 4):], strict=True)):
        if actual[32:44] != expected[32:44]:
            raise ValueError(f"Surface {i} expected {expected[32:44].hex()}, cooked {actual[32:44].hex()}")
    return len(surfaces)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("tool", type=Path)
    parser.add_argument("paks", nargs="+", type=Path)
    parser.add_argument("--target", choices=["gamecube", "trilogy"], default="gamecube")
    args = parser.parse_args()
    fixture = repo / "examples/material-sets"
    models = set()
    total = 0
    with tempfile.TemporaryDirectory() as temp:
        for pak in args.paks:
            for kind, asset, data in resources(pak):
                if kind != b"CMDL":
                    continue
                key = (asset, hashlib.sha256(data).digest())
                if key in models:
                    continue
                try:
                    total += check(args.tool.resolve(), fixture, Path(temp), data, args.target)
                except (ValueError, subprocess.CalledProcessError) as exc:
                    raise RuntimeError(f"{pak.name} CMDL {asset:08X}") from exc
                models.add(key)
    print(f"{args.target}: matched {total} surface normals in {len(models)} CMDLs")
