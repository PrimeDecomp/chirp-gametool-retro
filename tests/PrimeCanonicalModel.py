"""Compile edited standard CHIRP triangles and linked GX programs without a native layout."""
import math
import shutil
import struct
import subprocess
import sys
import tempfile
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))
from analyze_materials import read_materials


def split_cmdl(data):
    flags = struct.unpack_from(">I", data, 8)[0]
    count, variants = struct.unpack_from(">II", data, 36)
    cursor = (44 + 4 * count + 31) & ~31
    sections = []
    for length in struct.unpack_from(f">{count}I", data, 44):
        sections.append(data[cursor:cursor + length])
        cursor += length
    assert cursor == len(data)
    return flags, variants, sections


def test(tool, root):
    shutil.copytree(Path(__file__).resolve().parents[1] / "examples/material-sets", root)
    # Removing bundled game outputs makes accidental dependence on the originals visible.
    shutil.rmtree(root / "native")
    model = root / "Panel.chirm"

    def cook(label, source=model, *options):
        out = root / f"{label}.CMDL"
        subprocess.run([tool, "cook", source, out, "--project-root", root, *options], check=True)
        return split_cmdl(out.read_bytes())

    def edit(path, before, after):
        text = path.read_text()
        assert before in text
        path.write_text(text.replace(before, after, 1))

    flags, sets, orig = cook("original")
    assert flags == 0 and sets == 2
    _, materials = read_materials(orig[0])
    assert materials[0]["animations"][0] == (2, (0.0, 0.0, 0.25, -0.5))
    assert [s[64] for s in orig[sets+5:]] == [0x90, 0x90]

    # Decode the native draws independently. Each panel corner has three u16 indices.
    template = model.read_text()
    a, b, c, d = [(i, 0, i) for i in range(4)]
    original_batch = "(((0, 0, 0), (1, 0, 1), (2, 0, 2)))"

    def check_draws(label, batches, expected):
        source = root / (label + ".chirm")
        encoded = ", ".join("(" + ", ".join(map(str, batch)) + ")" for batch in batches)
        source.write_text(template.replace(original_batch, "(" + encoded + ")", 1))
        _, variants, sections = cook(label, source)
        surface = sections[variants + 5]
        offset = 64
        commands = []
        while offset < len(surface) and surface[offset]:
            opcode, count = struct.unpack_from(">BH", surface, offset)
            offset += 3
            vertices = list(struct.iter_unpack(">HHH", surface[offset:offset + 6 * count]))
            offset += 6 * count
            commands.append((opcode, vertices))
        assert commands == expected, label

    check_draws("strip", [[a, b, c], [c, b, d, c, d, a, a, d, b]], [(0x98, [a, b, c, d, a, b])])
    check_draws("fan", [[a, b, c, a, c, d, a, d, b]], [(0xa0, [a, b, c, d, b])])
    seam = (c[0], c[1], b[2])
    check_draws("uv-seam", [[a, b, c, a, seam, d]], [(0x90, [a, b, c, a, seam, d])])
    check_draws("mixed", [[a, b, c, a, c, d, b, c, a, a, c, d]],
                [(0xa0, [a, b, c, d]), (0x98, [b, c, a, d])])
    # The embedded two-face fan saves six unpadded bytes but adds two draws.
    # Both encodings occupy 640 bytes of GX FIFO storage after alignment.
    residual = [a, b, c] * 11 + [a, b, c, a, c, d] + [a, b, c] * 22
    check_draws("aligned-list", [residual], [(0x90, residual)])
    # Equal-size strip/fan encodings retain the caller's triangle boundary.
    strip = [a, b, c, c, b, d, c, d, a, a, d, b]
    fan = [a, b, d, a, d, c, a, c, b]
    check_draws("authored-boundary", [strip, fan],
                [(0x98, [a, b, c, d, a, b]), (0xa0, [a, b, d, c, b])])
    full_list = [a, b, c] * 21845
    check_draws("draw-limit", [full_list, [a, b, c]], [(0x90, full_list), (0x90, [a, b, c])])

    # One material surface with two perpendicular faces of unequal area.
    # Their shared edge has a UV seam at both ends. All six attribute tuples
    # contribute to the center, and both faces contribute to the normal.
    folded = root / "folded.chirm"
    folded.write_text(template.replace("(0, 1, 0))", "(0, 0, 4))", 1).replace(
        original_batch, "(((0, 0, 0), (1, 0, 1), (2, 0, 2), (0, 0, 1), (3, 0, 3), (1, 0, 0)))", 1))
    _, variants, sections = cook("folded", folded)
    lower = sections[variants + 5]
    assert lower[:12] == struct.pack(">3f", 3/6, 1/6, 4/6)
    assert all(math.isclose(x, y, abs_tol=1e-7) for x, y in
               zip(struct.unpack_from(">fff", lower, 32), (0.0, 2**-0.5, 2**-0.5)))

    # Two authoring meshes can pack to the same normal table and GX draws.
    # Counting the distinct authored corner at A changes only the surface center.
    fixed = template.replace("materialSets =", "modelFlags = CMDL.FixedPointNormals\n    materialSets =", 1)
    for target in ("gamecube", "trilogy"):
        cooked = []
        for seam in (False, True):
            label = f"precision-{target}-{seam}"
            path = root / (label + ".chirm")
            triangles = f"(((0, 0, 0), (1, 0, 1), (2, 0, 2), (0, {int(seam)}, 0), (2, 0, 2), (3, 0, 3)))"
            normals = "((0, 0, 1), (0.00005, 0, 1))" if seam else "((0, 0, 1))"
            path.write_text(fixed.replace(original_batch, triangles, 1).replace("((0, 0, 1))", normals, 1))
            _, variants, sections = cook(label, path, "--target", target)
            assert sections[variants + 1] == struct.pack(">hhh", 0, 0, 16384).ljust(32, b"\0")
            surface = sections[variants + 5]
            center = 0.4 if seam else 0.5
            assert surface[:12] == struct.pack(">3f", center, center, 0)
            sections[variants + 5] = surface[12:]
            cooked.append(sections)
        assert cooked[0] == cooked[1]

    # The edge subtractions, squared length and final rounding differ by target.
    skewed = root / "skewed.chirm"
    skewed.write_text(folded.read_text().replace(
        "((0, 0, 0), (1, 0, 0), (1, 1, 0), (0, 0, 4))",
        "((7, -7, 7.2), (-0.1, -3.8, 6.3), (-6.8, -5.4, -2.1), (1.5, -1.3, -1.3))", 1))
    repeated = root / "repeated.chirm"
    repeated.write_text(skewed.read_text().replace(
        "(3, 0, 3), (1, 0, 0)))", "(3, 0, 3), (1, 0, 0), (3, 0, 3), (1, 0, 0), (1, 0, 0)))", 1))
    for target, regular, degenerate in (
        ("gamecube", "bd9eeb7a 3dda5dc6 3f7dc3aa", "bd9eeb7a 3dda5dc7 3f7dc3a9"),
        ("trilogy", "bd9eeb6d 3dda5dc9 3f7dc3ab", "bd9eeb6d 3dda5dc8 3f7dc3ab"),
    ):
        for source, normal in ((skewed, regular), (repeated, degenerate)):
            _, variants, sections = cook(source.stem + "-" + target, source, "--target", target)
            assert sections[variants + 5][32:44] == bytes.fromhex(normal)
    assert cook("default-skewed", skewed) == cook("explicit-skewed", skewed, "--target", "gamecube")

    # Pass through canonical CHIRB. The two variants and their links survive.
    for endian in ("big", "little"):
        binary = root / f"panel-{endian}.chirb"
        decoded = binary.with_suffix(".chirm")
        subprocess.run([tool, "produce", model, binary, "--project-root", root, "--endian", endian], check=True)
        subprocess.run([tool, "consume", binary, decoded, "--project-root", root, "--endian", endian], check=True)
        assert cook("through-" + endian, decoded) == (flags, sets, orig)

    # The file refers to an old optional layout that does not exist, exercising existing exports.
    edit(model, "materialSets =", 'nativeModel = "$/missing.layout.chirm"\n    materialSets =')
    assert cook("legacy") == (flags, sets, orig)
    edit(model, 'nativeModel = "$/missing.layout.chirm"', "modelFlags = CMDL.FixedPointNormals")
    edit(model, "((0, 0, 0), (1, 0, 0)", "((0.5, 0, 0), (1, 0, 0)")
    edit(root / "materials/Slate.chirm", "0.25, -0.5", "0.375, -0.5")
    edit(root / "materials/SampleTexture.chirm", '"TexColor"', '"Color_One"')
    flags, sets, changed = cook("edited")
    assert flags == 2 and struct.unpack_from(">fff", changed[sets]) == (0.5, 0, 0)
    assert struct.unpack_from(">hhh", changed[sets+1]) == (0, 0, 16384)
    assert [s[64] for s in changed[sets+5:]] == [0x91, 0x91]
    _, materials = read_materials(changed[0])
    assert materials[0]["animations"][0] == (2, (0.0, 0.0, 0.375, -0.5))
    assert materials[0]["stages"][0][0] >> 15 & 31 == 12  # GX_CC_ONE
    assert changed[0] != orig[0] and changed[1] != orig[1]

    # Format 2 reads S16.14 normals and U16.15 UV0. An unsigned value above 32767
    # distinguishes the packed coordinate from the legacy signed interpretation.
    edit(model, "modelFlags = CMDL.FixedPointNormals", "modelFlags = CMDL.FixedPointNormals | CMDL.PackedUVs")
    edit(model, "((0, 0), (1, 0), (1, 1), (0, 1))", "((1.5, 0), (1, 0), (1, 1), (0, 1))")
    for name in ("Slate", "Chalk", "ChalkSingleUV"):
        edit(root / f"materials/{name}.chirm", '"TexCoord0", "Index16", "TexCoordSt", "Float", 0',
             '"TexCoord0", "Index16", "TexCoordSt", "Uint16", 15')
    flags, sets, packed = cook("packed")
    assert flags == 6 and struct.unpack_from(">HH", packed[sets+4]) == (49152, 0)
    assert [s[64] for s in packed[sets+6:]] == [0x92, 0x92]


if __name__ == "__main__":
    with tempfile.TemporaryDirectory() as directory:
        test(sys.argv[1], Path(directory) / "project")
