"""Exercise the Prime adapter using hand-built native resources and two PAK directories."""
import json
import struct
import subprocess
import sys
import tempfile
import zlib
from pathlib import Path


def word(*values):
    return struct.pack(">" + "I" * len(values), *values)


def tag(kind, asset):
    return kind.encode("ascii") + word(asset)


def group(*members):
    return word(len(members)) + b"".join(tag(*member) for member in members)


def archive(path, names, resources):
    header = word(0x30005, 0, len(names))
    for label, resource in names:
        name = label.encode("ascii")
        header += tag(*resource) + word(len(name)) + name
    header += word(len(resources))
    offset = len(header) + 20 * len(resources)
    payload = bytearray()
    for (kind, asset), data, compress in resources:
        stored = word(len(data)) + zlib.compress(data) if compress else data
        header += word(int(compress)) + tag(kind, asset) + word(len(stored), offset + len(payload))
        payload.extend(stored)
    path.write_bytes(header + payload)


def character_set(anim):
    # Prime revision 6 with one PAS signed parameter, one state and a named play.
    c = word(0) + struct.pack(">H", 6) + b"Test\0" + word(0xffffffff, 0xffffffff, 0xffffffff)
    c += word(1, 0) + b"\0Idle\0PAS4" + word(1, 0, 0, 1, 1)
    c += word(0, 0) + struct.pack(">fii", 1.0, -2, 8) + word(7, 0xffffffff)
    c += word(0, 0, 0, 0, 0, 0, 0, 0xffffffff, 0xffffffff, 0)
    play = word(0, anim, 7) + b"Idle\0" + struct.pack(">fI", 0.25, 0)
    aset = struct.pack(">H", 4) + word(1) + b"Idle\0" + play
    aset += word(0, 3, 0) + struct.pack(">ff", 0.25, 0.5) + word(0, 1, anim, 0xffffffff)
    return struct.pack(">HHI", 1, 1, 1) + c + aset


def test(tool, work):
    def run(*args):
        subprocess.run([tool, *map(str, args)], check=True)

    path = "$/Animations/Cooked/Idle.ani"
    known = zlib.crc32(path.lower().encode()) ^ 0xffffffff
    names = work / "names.json"
    names.write_text(json.dumps({path: f"{known:08x}"}))
    anims = [(("ANIM", known), b"animation one", True), (("ANIM", 9), b"animation one", False),
             (("ANIM", 12), b"animation two", False)]
    deps = group(("ANIM", known), ("ANIM", 9), ("ANIM", 12))
    local = group(("ANCS", 17))
    ancs = character_set(known)
    a, b = work / "A.pak", work / "B.pak"
    archive(a, [("$/DGRP_Test", ("DGRP", 4)), ("$/DGRP_Local", ("DGRP", 5))],
            [(("DGRP", 4), deps, False), (("DGRP", 5), local, False),
             (("ANCS", 17), ancs, True), *anims, anims[0]])
    archive(b, [("$/DGRP_Test", ("DGRP", 42))], [(("DGRP", 42), deps, True), *anims])
    project = work / "project"
    run("uncook-paks", project, b, a, "--name-map", names)
    left, right = [(project / name).read_text() for name in ("A.pak.chirm", "B.pak.chirm")]
    shared = list(project.glob("DGRP_Test.chirm"))
    assert len(shared) == 1
    reference = '"$/' + shared[0].relative_to(project).as_posix() + '"'
    assert left.count(reference) == right.count(reference) == 1
    assert left.count('"group"') == 1 and '"group"' not in right
    assert left.count('"$/DGRP_Test"') == 1 and 'ANIM' not in left
    source = project / "assets/ANCS/00000011.chirm"
    files = [p for p in project.rglob("*.chirm") if not p.stat().st_size]
    assert len(files) == 2 and any(p.name == "Idle.ani.chirm" for p in files)
    members = shared[0].read_text()
    assert members.count(path + ".chirm") == 2 and path in source.read_text()
    for endian in ("little", "big"):
        for doc, ext, expected in [(source, "ANCS", ancs), (shared[0], "DGRP", deps)]:
            binary = work / f"{ext}-{endian}.chirb"
            text = binary.with_suffix(".chirm")
            cooked = binary.with_suffix("." + ext)
            run("produce", doc, binary, "--endian", endian)
            assert b"CUSR" not in binary.read_bytes()
            run("consume", binary, text, "--endian", endian)
            run("cook", text, cooked)
            assert cooked.read_bytes() == expected
    native_anims = work / "native-anims"
    native_anims.mkdir()
    for (_, asset), data, _ in anims:
        (native_anims / f"{asset:08X}.ANIM").write_bytes(data)
    cooked_paks = work / "cooked"
    cooked_paks.mkdir()
    for filename in ("A.pak", "B.pak"):
        run("cook", project / (filename + ".chirm"), cooked_paks / filename,
            "--project-root", project, "--animation-source", native_anims)
    roundtrip = work / "roundtrip"
    run("uncook-paks", roundtrip, cooked_paks / "A.pak", cooked_paks / "B.pak", "--name-map", names)
    for doc in project.rglob("*.chirm"):
        assert doc.read_bytes() == (roundtrip / doc.relative_to(project)).read_bytes()
    single = work / "single"
    run("uncook-paks", single, a)
    assert (single / "A.pak.chirm").read_text().count('"group"') == 2

    # Seek optimization can repeat physical entries. The name table still has unique keys.
    malformed = work / "duplicate.pak"
    archive(malformed, [("SameName", ("ANIM", 9)), ("SameName", ("ANIM", 12))], anims)
    refused = work / "invalid"
    result = subprocess.run([tool, "uncook-paks", refused, malformed], capture_output=True)
    assert result.returncode and b"duplicate PAK resource name" in result.stderr and not refused.exists()

    # One archive can depend on a group stored in another through a nested group.
    indirect = work / "Indirect.pak"
    archive(indirect, [("$/DGRP_Outer", ("DGRP", 55))],
            [(("DGRP", 55), group(("DGRP", 4)), False)])
    cross = work / "cross"
    run("uncook-paks", cross, a, indirect)
    assert (cross / "DGRP_Test.chirm").is_file()
    assert '"$/DGRP_Test.chirm"' in (cross / "Indirect.pak.chirm").read_text()


if __name__ == "__main__":
    with tempfile.TemporaryDirectory() as directory:
        test(sys.argv[1], Path(directory))
