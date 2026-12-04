"""Verify the retail Varia CMDL and CSKR after editing a generated Samus project in Blender."""
import argparse
import struct
import subprocess
import sys
import tempfile
from pathlib import Path

import bpy

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'examples'))
from samus_project import crc, descriptors, model, mount


def read_triangles(sections, materials):
    """Expand GX draw runs and resolve UV values independently of the CMDL cooker."""
    uvs = list(struct.iter_unpack('>ff', sections[4]))
    for surface in sections[7:]:
        slot = struct.unpack_from('>I', surface, 12)[0]
        layout = descriptors(materials[slot]['attribute_flags'])
        vertex = struct.Struct('>' + ''.join('H' if mode == 'Index16' else 'B' for _, mode in layout))
        pos = 64
        faces = []
        while pos < len(surface) and surface[pos]:
            opcode, count = struct.unpack_from('>BH', surface, pos)
            pos += 3
            corners = list(vertex.iter_unpack(surface[pos:pos + vertex.size * count]))
            pos += vertex.size * count
            primitive = opcode & 0xf8
            if primitive == 0x90:
                indices = ((i-2, i-1, i) for i in range(2, count, 3))
            elif primitive == 0x98:
                indices = ((i-1, i-2, i) if i % 2 else (i-2, i-1, i) for i in range(2, count))
            elif primitive == 0xa0:
                indices = ((0, i-1, i) for i in range(2, count))
            else:
                raise ValueError(f'Unexpected Varia primitive {opcode:#x}')
            for indices_in_face in indices:
                triangle = [corners[i] for i in indices_in_face]
                if len({v[0] for v in triangle}) == 3:
                    for v in triangle:
                        faces.append({name: uvs[index] if name.startswith('TexCoord') else index
                                      for (name, _), index in zip(layout, v)})
        yield faces


def check(project, pak, tool, output):
    basename = 'Characters/Samus/cooked/variasuit_high_rez_bound'
    original = mount(pak)
    model_file = project / (basename + '.cmdl.chirm')
    skin_file = project / (basename + '.cskr.chirm')
    expected_model = original('CMDL', crc('$/' + basename + '.cmdl'))
    expected_skin = original('CSKR', crc('$/' + basename + '.cskr'))

    def cook(source, name):
        dest = output / name
        subprocess.run([tool, 'cook', source, dest, '--project-root', project], check=True)
        return dest.read_bytes()

    bpy.ops.wm.read_homefile(use_empty=True)
    assert bpy.ops.import_scene.chirm(filepath=str(model_file), project_root=str(project)) == {'FINISHED'}
    assert sum(obj.type == "MESH" for obj in bpy.context.scene.objects) == 1
    mesh = bpy.context.active_object.data
    clean = output / 'clean.chirm'
    assert bpy.ops.export_scene.chirm(filepath=str(clean)) == {'FINISHED'}
    game_clean = cook(clean, 'clean.CMDL')
    assert game_clean == cook(model_file, 'source.CMDL')
    assert game_clean == expected_model, 'Blender round trip changed the retail Varia CMDL'
    assert 'nativeModel' not in model_file.read_text()
    assert not list(project.rglob('*.layout.chirm'))
    orig, _, orig_mats = model(expected_model)
    regen, _, regen_mats = model(game_clean)
    assert orig[:7] == regen[:7], "Clean export changed a Varia material or vertex array section"
    assert [surface[64:] for surface in orig[7:]] == [surface[64:] for surface in regen[7:]], (
        "Clean export changed a Varia GX display list"
    )
    assert list(read_triangles(orig, orig_mats)) == list(read_triangles(regen, regen_mats))
    assert cook(skin_file, 'clean.CSKR') == expected_skin

    face = mesh.polygons[0]
    point = face.vertices[0]
    corner = face.loop_start
    native_index = mesh.attributes['chirm_position'].data[point].value - 1
    layer = next(x for x in mesh.uv_layers if mesh.attributes['chirm_' + x.name].data[corner].value)
    mesh.vertices[point].co.x += 1 / 32
    layer.data[corner].uv.x += 1 / 8
    mesh.update()
    edited = output / 'edited.chirm'
    assert bpy.ops.export_scene.chirm(filepath=str(edited)) == {'FINISHED'}
    cooked = cook(edited, 'edited.CMDL')
    before, _, old_mats = model(expected_model)
    after, _, new_mats = model(cooked)
    surfaces = list(zip(before[7:], after[7:], strict=True))
    assert any(old[:12] != new[:12] for old, new in surfaces), "Vertex edit left all surface centers unchanged"
    assert any(old[32:44] != new[32:44] for old, new in surfaces), "Vertex edit left all surface normals unchanged"
    positions = bytearray(before[1])
    struct.pack_into('>3f', positions, 12 * native_index, *mesh.vertices[point].co)
    assert after[1] == positions
    assert all(before[i] == after[i] for i in (0, 2, 3, 5))
    differences = []
    for old, new in zip(read_triangles(before, old_mats), read_triangles(after, new_mats), strict=True):
        for left, right in zip(old, new, strict=True):
            assert left.keys() == right.keys()
            differences.extend((name, left[name], right[name]) for name in left if left[name] != right[name])
    assert len(differences) == 1
    name, old_uv, new_uv = differences[0]
    assert name == layer.name and new_uv[0] == layer.data[corner].uv.x
    assert abs(new_uv[1] - old_uv[1]) < 1e-7
    print(f'Verified Varia CMDL/CSKR and edits to native vertex {native_index} and one {name} corner.')


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('project', type=Path)
    parser.add_argument('pak', type=Path)
    parser.add_argument('tool', type=Path)
    args = parser.parse_args(sys.argv[sys.argv.index('--') + 1:])
    with tempfile.TemporaryDirectory() as temp:
        check(args.project.resolve(), args.pak, args.tool.resolve(), Path(temp))
