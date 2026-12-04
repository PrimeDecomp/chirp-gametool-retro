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

    # The same native material in a model and an area must read the external catalog.
    record = word(0, 0, 0, 0, 1, 0, 0, 0, 4, 0)
    material_set = word(0, 1, len(record)) + record
    sections = [material_set.ljust((len(material_set) + 31) & ~31, b"\0"), b"", b"", b"", b"", bytes(32)]
    header = word(0xDEADBABE, 2) + bytes(28) + word(len(sections), 1, *map(len, sections))
    cmdl = header.ljust((len(header) + 31) & ~31, b"\0") + b"".join(sections)
    mrea = (word(0xDEADBEEF, 15) + bytes(52) + word(1, 0) + bytes(28) + word(len(material_set))).ljust(128, b"\0") + material_set
    materials_pak = work / "Materials.pak"
    archive(materials_pak, [], [(("CMDL", 1), cmdl, True), (("MREA", 2), mrea, False)])
    catalog = work / "catalog.json"
    catalog.write_text(json.dumps({"1A2DEA9AD7FFD27D": "Authored # name"}))
    for kind, asset in [("CMDL", 1), ("MREA", 2)]:
        dest = work / kind
        run("uncook-asset", dest, materials_pak, kind, f"{asset:08X}", "--material-names", catalog)
        binding = next(dest.rglob("0 Authored _ name.chirm"))
        assert 'name = "Authored # name"  #' in binding.read_text()
        formatted = work / "binding.chirm"
        run("format", binding, formatted)
        assert formatted.read_bytes() == binding.read_bytes()
        binary = work / "binding.chirb"
        run("produce", binding, binary, "--project-root", dest)
        run("consume", binary, formatted)
        assert 'name = "Authored # name"  #' in formatted.read_text()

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
    assert all(reference in (project / (pak + ".resource_paths.chirm")).read_text() for pak in ("A.pak","B.pak"))
    assert left.count('"group"') == 1 and '"group"' not in right
    assert left.count('"$/DGRP_Test"') == 1 and 'ANIM' not in left
    source = project / "assets/ANCS/00000011.chirm"
    files = [p for p in project.rglob("*.chirm") if not p.stat().st_size]
    assert len(files) == 3 and any(p.name == "Idle.ani.chirm" for p in files)
    members = shared[0].read_text()
    assert members.count(path + ".chirm") == 1
    assert '"ANIM", "' not in members and '"ANIM", 9' not in members
    assert 'referenceTypes = ((1, "ANIM"), (2, "ANIM"))' in members
    assert "# " in members
    animation_set = next(project.glob("components/ANCS/AnimationSet/*.chirm")).read_text()
    assert '"' + path + '.chirm"' in animation_set
    assert '"' + path + '"' not in animation_set and '"ANIM"' not in animation_set
    assert any('("animation", "' + path + '.chirm"),  # ' in line
               for line in animation_set.splitlines())
    assert "# animation:" not in animation_set
    assert '("animations", (  # ' in animation_set
    formatted = work / "formatted.chirm"
    run("format", next(project.glob("components/ANCS/AnimationSet/*.chirm")), formatted)
    assert formatted.read_text() == animation_set
    for endian in ("little", "big"):
        for doc, ext, expected in [(source, "ANCS", ancs), (shared[0], "DGRP", deps)]:
            binary = work / f"{ext}-{endian}.chirb"
            text = binary.with_suffix(".chirm")
            cooked = binary.with_suffix("." + ext)
            run("produce", doc, binary, "--endian", endian)
            assert b"CUSR" not in binary.read_bytes()
            run("consume", binary, text, "--endian", endian)
            run("cook", text, cooked, "--project-root", project)
            assert cooked.read_bytes() == expected
    for doc in (project / "components").rglob("*.chirm"):
        for endian in ("little", "big"):
            binary = work / "component.chirb"
            decoded = work / "component.chirm"
            run("produce", doc, binary, "--endian", endian)
            run("consume", binary, decoded, "--endian", endian)
            assert decoded.read_bytes() == doc.read_bytes()

    # Older components repeat the type and cooked filename for a canonical link.
    original = next(project.glob("components/ANCS/AnimationSet/*.chirm"))
    legacy = work / "legacy.chirm"
    legacy.write_text(original.read_text().replace('"' + path + '.chirm"',
                      '("ANIM", "' + path + '", "' + path + '.chirm")'))
    binary = work / "legacy.chirb"
    decoded = work / "normalized.chirm"
    run("produce", legacy, binary)
    run("consume", binary, decoded)
    assert decoded.read_bytes() == original.read_bytes()

    # Seek copies, aliases and cross-PAK copies of one complete ANCS have one set of children.
    duplicate = work / "World1.pak"
    another = work / "World2.pak"
    seek = [(("ANCS", 17), ancs, False), (("ANCS", 17), ancs, True)]
    archive(duplicate, [("Character", ("ANCS", 17)), ("Alias", ("ANCS", 18))],
            [*seek, (("ANCS", 18), ancs, True), *anims])
    archive(another, [("Shared", ("ANCS", 17))], [*seek, *anims])
    def contents(folder):
        return {f.relative_to(folder): f.read_bytes() for f in folder.rglob("*.chirm")}
    for order, mounts in enumerate(((duplicate, another), (another, duplicate))):
        target = work / f"worlds-{order}"
        run("uncook-paks", target, *mounts, "--name-map", names)
        assert len(list(target.glob("assets/ANCS/*.chirm"))) == 1
        assert len(list(target.glob("components/ANCS/*/*.chirm"))) == 2
    assert contents(work / "worlds-0") == contents(work / "worlds-1")

    # Change only the character name. The two distinct character definitions share a PAS.
    # Their identical animation set is traversed once, leaving its children inline.
    variation = ancs.replace(b"Test\0", b"Else\0", 1)
    archive(another, [("Other", ("ANCS", 22))], [(("ANCS", 22), variation, True), *anims])
    varied = work / "variation"
    run("uncook-paks", varied, duplicate, another)
    assert len(list(varied.glob("components/ANCS/PASDatabase/*.chirm"))) == 1
    assert len(list(varied.glob("components/ANCS/AnimationSet/*.chirm"))) == 1
    assert not list(varied.glob("components/ANCS/NamedAnimation/*.chirm"))
    pas = next(varied.glob("components/ANCS/PASDatabase/*.chirm"))
    pas.write_text(pas.read_text().replace('"defaultState", 0', '"defaultState", 1'))
    for doc in varied.glob("assets/ANCS/*.chirm"):
        native = work / (doc.stem + ".ANCS")
        run("cook", doc, native, "--project-root", varied)
        expected = variation if doc.stem == "00000016" else ancs
        assert native.read_bytes() == expected.replace(b"PAS4" + word(1, 0), b"PAS4" + word(1, 1))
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

    # Empty typed documents preserve identity even when their native headers occupy bytes.
    events = work / "Events.pak"
    empty_event = word(2, 0, 0, 0, 0)
    event_ids = [("EVNT", i) for i in (10, 11)]
    empty_anims = [("ANIM", i) for i in (20, 21)]
    archive(events, [(str(i), tag) for i, tag in enumerate(event_ids + empty_anims)],
            [(tag, empty_event if i else empty_event.ljust(32, b"\xff"), bool(i)) for i, tag in enumerate(event_ids)] +
            [(tag, b"", bool(i)) for i, tag in enumerate(empty_anims)])
    empty = work / "empty-assets"
    run("uncook-paks", empty, events)
    assert len(list(empty.glob("assets/EVNT/*.chirm"))) == 2
    assert len(list(empty.glob("assets/ANIM/*.chirm"))) == 2
    for doc in empty.glob("assets/EVNT/*.chirm"):
        cooked = work / (doc.stem + ".EVNT")
        run("cook", doc, cooked)
        assert cooked.read_bytes() == empty_event
        assert "nativeAlignment" not in doc.read_text()
        legacy = work / "padded-legacy.chirm"
        legacy.write_text(doc.read_text().replace("%events%", "%events%\nnativeAlignment = 32"))
        run("format", legacy, work / "formatted-event.chirm")
        assert "nativeAlignment" not in (work / "formatted-event.chirm").read_text()
        run("cook", legacy, work / (doc.stem + "-legacy.EVNT"))
        assert (work / (doc.stem + "-legacy.EVNT")).read_bytes() == empty_event

    # Container padding and compression do not change a populated resource's content key.
    aligned = work / "aligned.pak"
    payload = group(("ANIM", 9))
    archive(aligned, [("groups/A", ("DGRP", 31)), ("groups/B", ("DGRP", 32))],
            [(("DGRP", 31), payload, True), (("DGRP", 32), payload.ljust(32, b"\xff"), False),
             (("ANIM", 9), b"clip", True)])
    aliased = work / "aligned"
    run("uncook-paks", aliased, aligned)
    assert len(list(aliased.glob("groups/*.chirm"))) == 1

    # Canonical names each retain a document, and unnamed aliases share only with other unnamed assets.
    cp = ["$/one.ani", "$/two.ani"]
    ids = [zlib.crc32(x.encode()) ^ 0xffffffff for x in cp] + [88, 89]
    mapped = work / "canonical.json"
    mapped.write_text(json.dumps({p: f"{i:08x}" for p, i in zip(cp, ids)}))
    tagged = [("ANIM", i) for i in ids]
    archive(events, [(f"Name{i}", t) for i, t in enumerate(tagged)],
            [(t, b"the same nonempty clip", i % 2) for i, t in enumerate(tagged)])
    clean = work / "canonical"
    run("uncook-paks", clean, events, "--name-map", mapped)
    assert all((clean / (p[2:] + ".chirm")).is_file() for p in cp)
    assert len(list(clean.glob("assets/ANIM/*.chirm"))) == 1

    # One archive can depend on a group stored in another through a nested group.
    indirect = work / "Indirect.pak"
    archive(indirect, [("$/DGRP_Outer", ("DGRP", 55))],
            [(("DGRP", 55), group(("DGRP", 4)), False)])
    cross = work / "cross"
    run("uncook-paks", cross, a, indirect)
    assert (cross / "DGRP_Test.chirm").is_file()
    assert '"$/DGRP_Test.chirm"' in (cross / "Indirect.pak.resource_paths.chirm").read_text()


if __name__ == "__main__":
    with tempfile.TemporaryDirectory() as directory:
        test(sys.argv[1], Path(directory))
