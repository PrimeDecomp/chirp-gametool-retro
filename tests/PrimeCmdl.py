"""Round-trip a synthetic Prime 1 CMDL and its CSKR through the game-side CLI."""
import json
import struct
import subprocess
import sys
import tempfile
import zlib
from pathlib import Path

from PrimeProject import archive, word


def align(data):
    return data.ljust((len(data) + 31) & ~31, b"\0")


def model(texture):
    # Two material sets share a GX triangle descriptor. The first texcoord uses
    # signed packed lightmap UVs. The high descriptor bit enables a matrix index.
    material = word(0x2008, 1, 0, 0x0100032e, 11, 1, 0x905033ff)
    material += struct.pack(">HH", 0, 1)
    material += word(1, 12289, 1, 500047, 138471, 256, 256)
    material += struct.pack(">BBBBHBB", 0, 2, 3, 4, 0, 0, 0)
    material += word(0, 24, 1, 2) + struct.pack(">4f", 1, 0, -2, 0.5)
    binding = align(word(2, texture, 0x11223344, 1, len(material)) + material)
    positions = align(struct.pack(">9f", 2, 0, 0, 0, 1, 0, 0, 0, -1))
    normals = align(struct.pack(">9h", 0, -1, 16384, 0, 0, 16384, 0, 0, 16384))
    colors = align(bytes.fromhex("123456ff 789abcff def012ff"))
    st = align(struct.pack(">6h", -32768, 0, 16384, 255, 0, 32767))
    # Retail Ridley has a single list larger than 65535 bytes. Its u16 length wraps.
    corners = b"".join(struct.pack(">BBHBH", 6, i, i, i, i) for i in range(3))
    draws = align(struct.pack(">BH", 0x90, 9600) + corners * 3200)
    header = struct.pack(">3fIHHIII3f6f", 0, 0, 0, 0, 8, len(draws) & 0xffff, 0, 0, 24,
                         0, 0, 1, 0, 0, -1, 2, 1, 0)
    surface = align(header) + draws
    sections = [binding, binding, positions, normals, colors, b"", st,
                align(word(1, len(surface))), surface]
    header = word(0xdeadbabe, 2, 7) + struct.pack(">6f", 0, 0, -1, 2, 1, 0)
    header = align(header + word(len(sections), 2, *map(len, sections)))
    return header + b"".join(sections), len(header) + len(binding) * 2


def check(tool, root):
    def run(*args):
        subprocess.run([tool, *map(str, args)], check=True)

    texture = "$/Test/Surface.txtr"
    tex_id = zlib.crc32(texture.lower().encode()) ^ 0xffffffff
    cmdl, first_position = model(tex_id)
    skin = word(1, 1, 7) + struct.pack(">f", 1.0) + word(3, 0, 0)
    pak = root / "Pair.pak"
    archive(pak, [], [(("CMDL", 1), cmdl, True), (("CSKR", 2), skin, False)])
    names = root / "names.json"
    names.write_text(json.dumps({texture: f"{tex_id:08X}"}))
    for kind, asset_id, native in [("CMDL", 1, cmdl), ("CSKR", 2, skin)]:
        project = root / kind
        run("uncook-asset", project, pak, kind, f"{asset_id:08X}", "--name-map", names)
        source = project / "assets" / kind / f"{asset_id:08X}.chirm"
        text = source.read_text()
        assert "assetID =" in text and "@retro" not in text
        if kind == "CMDL":
            assert texture + ".chirm" in text and str(0x11223344) in text
            assert "vertexAttributeFlags" in text and "konstColors" in text
            assert '("uvAnimations", ' in text and "%short_uvs%" in text
        for endian in ("big", "little"):
            binary = root / f"{kind}-{endian}.chirb"
            decoded = binary.with_suffix(".chirm")
            cooked = binary.with_suffix("." + kind)
            run("produce", source, binary, "--endian", endian)
            run("consume", binary, decoded, "--endian", endian)
            assert decoded.read_text() == text
            run("cook", decoded, cooked, "--project-root", project)
            assert cooked.read_bytes() == native
        if kind == "CMDL":
            mask = "CMDL.Skinned | CMDL.FixedPointNormals | CMDL.PackedUVs"
            assert mask in text
            for expression, flags in [(mask + " | (1 << 31)", 0x80000007), ("7", 7),
                                      ("(0b111 & ~CMDL.Skinned)", 6)]:
                source.write_text(text.replace(mask, expression, 1))
                cooked = root / f"flags-{flags}.CMDL"
                run("cook", source, cooked, "--project-root", project)
                assert cooked.read_bytes() == native[:8] + word(flags) + native[12:]
            before, positions = text.split("%positions%", 1)
            assert "(2.0, 0.0, 0.0)" in positions
            edited = before + "%positions%" + positions.replace("(2.0, 0.0, 0.0)", "(1.5, 0.0, 0.0)", 1)
            expected = native[:first_position] + struct.pack(">f", 1.5) + native[first_position + 4:]
        else:
            assert '("bone", "Segment_7")' in text
            edited = text.replace('("bone", "Segment_7")', '("bone", "Segment_8")', 1)
            expected = native[:8] + word(8) + native[12:]
        source.write_text(edited)
        cooked = root / f"edited.{kind}"
        run("cook", source, cooked, "--project-root", project)
        assert cooked.read_bytes() == expected


if __name__ == "__main__":
    with tempfile.TemporaryDirectory() as directory:
        check(sys.argv[1], Path(directory))
