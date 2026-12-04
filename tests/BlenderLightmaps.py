"""Run with headless Blender. Arguments are the two package directories and the native test outputs."""
import shutil
import struct
import sys
from pathlib import Path

import bpy

base_dir, retro_dir, project = map(Path, sys.argv[sys.argv.index("--") + 1:])
sys.path[:0] = [str(base_dir), str(retro_dir)]
import chirp_io
import chirp_retro
from chirp_retro import animation

chirp_io.register()
chirp_retro.register()
model = chirp_io.model
examples = Path(__file__).resolve().parents[1] / "examples/material-sets"
shutil.copyfile(examples / "materials/SampleTexture.chirm", project / "Tev.chirm")
(project / "Pages.chirm").write_text('retro_material_set\n@retro { materials = ("$/A.chirm", "$/B.chirm") }\n')

def texture(name, left, right):
    # Both pages have an unmistakable guard color where this surface must never sample.
    colors = [left] * 4 + [right] * 4
    header = struct.pack("<BBBHHBHHHHBB", 0, 0, 2, 0, 0, 0, 0, 0, 8, 4, 24, 32)
    (project / (name + ".tga")).write_bytes(header + b"".join(bytes(reversed(c)) for c in colors) * 4)
    (project / (name + ".chirm")).write_text(f'''chirp_texture
%textures%
count 1
%{{ "{name}", 8, 4, 0, 1, RGBA8, IA8, Clamp, Clamp, Near, Near, Aniso_1,
    false, false, 0.0, 0.0, 0.0, "$/{name}.tga" }}%
''')

texture("Left", (0, 255, 0), (255, 0, 255))
texture("Right", (255, 0, 255), (0, 0, 255))
texture("Diffuse", (255, 255, 255), (255, 255, 255))
for slot, page in (("A", "Left"), ("B", "Right")):
    (project / (slot + ".chirm")).write_text(f'''retro_material
@retro {{
    TEV = "$/Tev.chirm"
    textures = ("$/{page}.chirm", "$/Diffuse.chirm")
    VAT = ((Position, Index16, PositionXyz, Float, 0),
           (TexCoord0, Index16, TexCoordSt, Float, 0),
           (TexCoord1, Index16, TexCoordSt, Float, 0))
    TCG = ()
    uvSlots = ((Mtx_2_4, Tex_1, null), (Mtx_2_4, Tex_0, null))
}}
''')

def render(project, name):
    scene = bpy.context.scene
    scene.render.engine = "CYCLES"
    for mat in bpy.data.materials:
        if mat.use_nodes and mat.node_tree.nodes.get("Principled BSDF"):
            mat.node_tree.nodes["Principled BSDF"].inputs["Specular IOR Level"].default_value = 0
    scene.cycles.samples = 4
    scene.cycles.use_denoising = False
    scene.view_settings.view_transform = "Standard"
    scene.render.film_transparent = True
    camera = bpy.data.cameras.new("Camera")
    camera.type = "ORTHO"
    camera.ortho_scale = 1.04
    scene.camera = bpy.data.objects.new("Camera", camera)
    scene.collection.objects.link(scene.camera)
    scene.camera.location = (0.5, 0.5, 2)
    sun = bpy.data.lights.new("Sun", "SUN")
    sun.energy = 3
    scene.collection.objects.link(bpy.data.objects.new("Sun", sun))
    scene.render.resolution_x = scene.render.resolution_y = 64
    scene.render.resolution_percentage = 100
    path = project / (name + ".png")
    scene.render.filepath = str(path)
    bpy.ops.render.render(write_still=True)
    image = bpy.data.images.load(str(path), check_existing=False)
    pixels = list(image.pixels)
    for y in range(4, 60):
        for x in range(4, 60):
            red, green, blue, alpha = pixels[4*(y*64+x):4*(y*64+x+1)]
            assert alpha > .99 and not (red > .35 and blue > .35 and green < .15), (name,x,y,red,green,blue)
            if x > y + 2:
                assert green > .4 and green > 3 * max(red, blue), (name,x,y,red,green,blue)
            if y > x + 2:
                assert blue > .4 and blue > 3 * max(red, green), (name,x,y,red,green,blue)
    bpy.data.images.remove(image)

for name in ("Model", "World"):
    bpy.ops.wm.read_factory_settings(use_empty=True)
    collection = model.import_model(project / (name + ".chirm"))
    mesh = collection.objects[0].data
    assert len(mesh.vertices) == 4 and len(mesh.polygons) == 2
    assert [p.material_index for p in mesh.polygons] == [0, 1]
    assert [uv.uv.x for uv in mesh.uv_layers["TexCoord0"].data] == [.25]*3 + [.75]*3
    assert all(node.image.packed_file for m in mesh.materials for node in m.node_tree.nodes if node.type == "TEX_IMAGE")
    bpy.ops.wm.save_as_mainfile(filepath=str(project / (name + ".blend")))
    bpy.ops.wm.open_mainfile(filepath=str(project / (name + ".blend")))
    collection = bpy.data.collections[name]
    render(project, name)
    destination = project / (name + "-round.chirm")
    model.export_model(destination, collection.objects, collection)
    restored = model.import_model(destination)
    mesh = restored.objects[0].data
    assert [m["chirm_binding"] for m in mesh.materials] == ["0", "1"]
    assert [uv.uv.x for uv in mesh.uv_layers["TexCoord0"].data] == [.25]*3 + [.75]*3
    mesh.polygons[0].material_index = 1
    mesh.uv_layers["TexCoord0"].data[0].uv = (.875,.625)
    model.export_model(destination, restored.objects, restored)
    if name == "World":
        records = chirp_retro.provider.surface_records(model.parse_model(destination.read_text()))
        assert [(r["worldModel"],r["worldSurface"],r["surfaceGroup"]) for r in records.values()] == [(0,0,0),(1,0,1)]
    edited = model.import_model(destination).objects[0].data
    assert all(edited.materials[p.material_index]["chirm_binding"] == "1" for p in edited.polygons)
    assert tuple(edited.uv_layers["TexCoord0"].data[0].uv) == (.875,.625)
print("CMDL and MREA fixtures passed the lightmap render and CHIRM round trip")

# One restored row spans worlds 0 and 1. A second row still belongs to world 1,
# and a third world uses the same geometry and materials without a verified join.
world_path = project / "World.chirm"
source = world_path.read_text()
doc = model.parse_model(source)
row, = model.rows(doc, "meshes")
user = dict(model.rows(doc, "userdata"))
retro = dict(user["retro"])
records = dict(retro["surfaceRanges"])
for mesh_index, world in ((1, 2), (2, 1)):
    records[str(mesh_index + 1)] = list(dict(
        dict(records["0"]), mesh=mesh_index, firstPrimitive=0, primitiveCount=len(row[5]),
        worldModel=world, worldSurface=1, surfaceGroup=world).items())
retro["surfaceRanges"] = list(records.items())
user["retro"] = list(retro.items())
multi = project / "WorldModels.chirm"
multi.write_text(model.write_sections(source, doc, {"meshes": [row, row, row], "userdata": list(user.items())}))
area = model.import_model(multi)
assert sorted(list(obj["chirm_meshes"]) for obj in area.objects) == [[0, 2], [1]]
out = project / "WorldModels-round.chirm"
model.export_model(out, area.objects, area)
again = model.import_model(out)
assert sorted(list(obj["chirm_meshes"]) for obj in again.objects) == [[0, 2], [1]]
original = chirp_retro.provider.surface_records(model.parse_model(multi.read_text()))
assert chirp_retro.provider.surface_records(model.parse_model(out.read_text())) == original

panel = model.import_model(examples / "Panel.chirm")
panel_name = panel.name
mesh = panel.objects[0].data
labels = panel["chirm_material_sets"]
assert [labels[str(i)]["name"] for i in range(2)] == ["$/Default.chirm", "$/Alternate.chirm"]
face_slots = [p.material_index for p in mesh.polygons]
default = list(mesh.materials)
assert len(default) == 2

def generators(material):
    return [n for n in material.node_tree.nodes if isinstance(n, animation.UVAnimation)]

assert {n.mode for mat in default for n in generators(mat)} == {2, 3}
assert all(n.type not in {"VECTOR_ROTATE", "MATH", "VALUE"} for mat in default for n in mat.node_tree.nodes)
scroll = next(n for n in generators(default[0]) if n.mode == 2)
assert scroll.inputs["Coordinates"].is_linked and scroll.outputs["UV"].is_linked
scene = bpy.context.scene
scene.render.fps = 24
scene.render.fps_base = 1.25
scene.frame_set(scene.frame_start + 24)
assert abs(scroll.inputs["Seconds"].default_value - 1.25) < 1e-6
scroll.inputs["U Speed"].default_value = .625
assert bpy.ops.chirm.select_material_set(collection=panel_name, index=1) == {"FINISHED"}
assert [p.material_index for p in mesh.polygons] == face_slots
assert all(a != b and a["chirm_binding"] == b["chirm_binding"] for a, b in zip(default, mesh.materials))
assert {n.mode for mat in mesh.materials for n in generators(mat)} == {2, 3, 6}
saved = project / "Panel-sets.blend"
bpy.ops.wm.save_as_mainfile(filepath=str(saved))
bpy.ops.wm.open_mainfile(filepath=str(saved))
panel = bpy.data.collections[panel_name]
assert panel["chirm_active_set"] == 1
model.export_model(project / "Panel-sets.chirm", panel.objects, panel)
round_doc = model.parse_model((project / "Panel-sets.chirm").read_text())
assert round_doc["namespaces"]["retro"]["materialSets"] == ["$/Default.chirm", "$/Alternate.chirm"]
assert [r[1] for r in model.rows(round_doc, "meshes")] == ["0", "1"]
assert bpy.ops.chirm.select_material_set(collection=panel_name, index=0) == {"FINISHED"}
assert [p.material_index for p in panel.objects[0].data.polygons] == face_slots

scroll = next(n for n in generators(panel.objects[0].data.materials[0]) if n.mode == 2)
assert scroll.inputs["U Speed"].default_value == .625
bpy.context.scene.frame_set(bpy.context.scene.frame_start + 48)
assert abs(scroll.inputs["Seconds"].default_value - 2.5) < 1e-6

# Projections share group implementations while retaining socket values per instance.
tree = bpy.data.materials.new("Projection test")
tree.use_nodes = True
tree = tree.node_tree
geometry = tree.nodes.new("ShaderNodeNewGeometry")
for mode in (0, 1, 6, 7):
    params = (.5, 2.) if mode == 7 else ()
    for source, label in ((0, "POSITION"), (1, "NORMAL"), (4, "UV")):
        node = animation.animation_node(tree, geometry.outputs["Normal"], mode, params, source).node
        assert node.coordinate_source == label
        assert node.inputs["Coordinates"].is_linked and node.node_tree.nodes.get("Group Output")
        if mode == 7:
            assert node.inputs["Camera Offset Scale"].default_value == 2.

for mode in (4, 5):
    node = animation.animation_node(tree, geometry.outputs["Position"], mode, (2., 4., .25, .5), 4).node
    assert [node.inputs[key].default_value for key, _ in node.parameters] == [2., 4., .25, .5]
    assert node.inputs["Coordinates"].is_linked
