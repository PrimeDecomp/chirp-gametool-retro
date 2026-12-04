"""Prime texture-coordinate generators for the Blender Shader Editor."""
import bpy
from bpy.props import EnumProperty


def scalar(tree, operation, *values):
    node = tree.nodes.new("ShaderNodeMath")
    node.operation = operation
    for socket, value in zip(node.inputs, values):
        if isinstance(value, (int, float)):
            socket.default_value = value
        else:
            tree.links.new(value, socket)
    return node.outputs[0]


def negative(tree, value):
    return scalar(tree, "MULTIPLY", value, -1)


def animated_coordinates(tree, vector, mode, params, seconds):
    if mode == 3:  # UVRotation about (0.5, 0.5) in source UV space.
        angle = scalar(tree, "MULTIPLY_ADD", seconds, negative(tree, params[1]), negative(tree, params[0]))
        rotation = tree.nodes.new("ShaderNodeVectorRotate")
        rotation.rotation_type = "Z_AXIS"
        rotation.inputs["Center"].default_value = (.5, .5, 0)
        tree.links.new(angle, rotation.inputs["Angle"])
        tree.links.new(vector, rotation.inputs["Vector"])
        return rotation.outputs["Vector"]

    delta = tree.nodes.new("ShaderNodeCombineXYZ")
    if mode == 2:  # UVScroll
        for axis in (0, 1):
            value, speed = params[axis], params[axis + 2]
            if axis == 1:
                value, speed = negative(tree, value), negative(tree, speed)
            offset = scalar(tree, "MULTIPLY_ADD", seconds, speed, value)
            tree.links.new(offset, delta.inputs[axis])
    else:  # HorizontalFilmstrip or VerticalFilmstrip
        rate, frames, step, phase = params
        phase_time = scalar(tree, "ADD", seconds, phase)
        cycle = scalar(tree, "MULTIPLY", phase_time, scalar(tree, "MULTIPLY", rate, step))
        fraction = scalar(tree, "MODULO", cycle, 1)
        frame = scalar(tree, "TRUNC", scalar(tree, "MULTIPLY", frames, fraction))
        offset = scalar(tree, "MULTIPLY", frame, step if mode == 4 else negative(tree, step))
        tree.links.new(offset, delta.inputs[0 if mode == 4 else 1])
    translate = tree.nodes.new("ShaderNodeVectorMath")
    translate.operation = "ADD"
    tree.links.new(vector, translate.inputs[0])
    tree.links.new(delta.outputs[0], translate.inputs[1])
    return translate.outputs[0]


def projected_uv(tree, vector, mode, params, source):
    """Apply Prime's 3x4 environment matrix and post-matrix in Blender UV space."""
    def transform(v, kind, origin, target):
        n = tree.nodes.new("ShaderNodeVectorTransform")
        n.vector_type = kind
        n.convert_from = origin
        n.convert_to = target
        if isinstance(v, tuple):
            n.inputs[0].default_value = v
        else:
            tree.links.new(v, n.inputs[0])
        return n.outputs[0]

    def split(v):
        n = tree.nodes.new("ShaderNodeSeparateXYZ")
        tree.links.new(v, n.inputs[0])
        return n.outputs

    def shift(v, delta, operation):
        n = tree.nodes.new("ShaderNodeVectorMath")
        n.operation = operation
        tree.links.new(v, n.inputs[0])
        tree.links.new(delta, n.inputs[1])
        return n.outputs[0]

    origin = tree.nodes.new("ShaderNodeObjectInfo").outputs["Location"]
    if source in ("POSITION", "NORMAL"):
        if source == "POSITION" and mode != 1:
            vector = shift(vector, origin, "SUBTRACT")
        if source == "NORMAL" and mode == 1:
            vector = shift(vector, origin, "ADD")
    else:
        # Convert authored UVs back to GX orientation before multiplying by the model matrix.
        c = split(vector)
        n = tree.nodes.new("ShaderNodeCombineXYZ")
        tree.links.new(c[0], n.inputs[0])
        tree.links.new(scalar(tree, "SUBTRACT", 1, c[1]), n.inputs[1])
        n.inputs[2].default_value = 1
        vector = transform(n.outputs[0], "POINT" if mode == 1 else "VECTOR", "OBJECT", "WORLD")
    scale = .5
    if mode == 6:
        c = split(vector)
        o = split(origin)
        u, v = c[0], c[2]
        du, dv = scalar(tree, "MULTIPLY", o[0], .05), scalar(tree, "MULTIPLY", o[1], .05)
    else:
        c = split(transform(vector, "POINT" if mode == 1 else "VECTOR", "WORLD", "CAMERA"))
        u, v = c[0], c[1]
        du = dv = .5
        if mode == 7:
            scale = scalar(tree, "MULTIPLY", params[0], .5)
            loc = split(transform((0, 0, 0), "POINT", "CAMERA", "WORLD"))
            horizontal = scalar(tree, "ADD", loc[0], loc[1])
            u_scale = scalar(tree, "MULTIPLY", .025, params[1])
            v_scale = scalar(tree, "MULTIPLY", .05, params[1])
            du = scalar(tree, "MODULO", scalar(tree, "MULTIPLY", horizontal, u_scale), 1)
            dv = scalar(tree, "MODULO", scalar(tree, "MULTIPLY", loc[2], v_scale), 1)
    uv = tree.nodes.new("ShaderNodeCombineXYZ")
    tree.links.new(scalar(tree, "MULTIPLY_ADD", u, scale, du), uv.inputs[0])
    tree.links.new(scalar(tree, "SUBTRACT", 1, scalar(tree, "MULTIPLY_ADD", v, scale, dv)), uv.inputs[1])
    return uv.outputs[0]


def drive_seconds(socket, scene):
    driver = socket.driver_add("default_value").driver
    for name, path in (("start", "frame_start"), ("fps", "render.fps"), ("base", "render.fps_base")):
        var = driver.variables.new()
        var.name = name
        var.targets[0].id_type = "SCENE"
        var.targets[0].id = scene
        var.targets[0].data_path = path
    driver.expression = "((frame - start) * base / fps) % 900"


class UVAnimation:
    """One shared shader group per generator and coordinate space, with per-node inputs."""
    bl_width_default = 215
    parameters = ()
    timed = False

    @classmethod
    def poll(cls, tree):
        return tree.bl_idname == "ShaderNodeTree"

    def set_group(self, context):
        source = getattr(self, "coordinate_source", "UV")
        key = f".Retro UV v1 {self.bl_idname} {source}"
        group = bpy.data.node_groups.get(key)
        if group is None:
            group = bpy.data.node_groups.new(key, "ShaderNodeTree")
            group.interface.new_socket(name="Coordinates", in_out="INPUT", socket_type="NodeSocketVector").hide_value = True
            if self.timed:
                group.interface.new_socket(name="Seconds", in_out="INPUT", socket_type="NodeSocketFloat")
            for name, default in self.parameters:
                socket = group.interface.new_socket(name=name, in_out="INPUT", socket_type="NodeSocketFloat")
                socket.default_value = default
            group.interface.new_socket(name="UV", in_out="OUTPUT", socket_type="NodeSocketVector")
            inputs = group.nodes.new("NodeGroupInput").outputs
            params = [inputs[name] for name, _ in self.parameters]
            if self.timed:
                uv = animated_coordinates(group, inputs["Coordinates"], self.mode, params, inputs["Seconds"])
            else:
                uv = projected_uv(group, inputs["Coordinates"], self.mode, params, source)
            group.links.new(uv, group.nodes.new("NodeGroupOutput").inputs["UV"])
            # Give the underlying math a readable layout when opened as a node group.
            depths = {}
            heights = {}
            def column(node):
                if node not in depths:
                    depths[node] = max((column(link.from_node) + 1 for socket in node.inputs
                                        for link in socket.links), default=0)
                return depths[node]

            for node in group.nodes:
                depth = column(node)
                node.location = (depth * 200, -heights.get(depth, 0))
                heights[depth] = heights.get(depth, 0) + 130 + len(node.inputs) * 22
        self.node_tree = group

    def init(self, context):
        self.set_group(context)
        if self.timed:
            drive_seconds(self.inputs["Seconds"], bpy.context.scene)


class Projection(UVAnimation):
    coordinate_source: EnumProperty(
        name="Source", items=(("UV", "UV Map", ""), ("POSITION", "World Position", ""),
                              ("NORMAL", "World Normal", "")),
        update=UVAnimation.set_group)

    def draw_buttons(self, context, layout):
        layout.prop(self, "coordinate_source", text="")


class ViewProjectionNoTranslation(Projection, bpy.types.ShaderNodeCustomGroup):
    bl_idname = "ShaderNodeRetroViewProjectionNoTranslation"
    bl_label = "Retro View Projection (No Translation)"
    mode = 0


class ViewProjection(Projection, bpy.types.ShaderNodeCustomGroup):
    bl_idname = "ShaderNodeRetroViewProjection"
    bl_label = "Retro View Projection"
    mode = 1


class Scroll(UVAnimation, bpy.types.ShaderNodeCustomGroup):
    bl_idname = "ShaderNodeRetroUVScroll"
    bl_label = "Retro UV Scroll"
    mode = 2
    timed = True
    parameters = (("U Offset", 0.), ("V Offset", 0.), ("U Speed", 0.), ("V Speed", 0.))


class Rotation(UVAnimation, bpy.types.ShaderNodeCustomGroup):
    bl_idname = "ShaderNodeRetroUVRotation"
    bl_label = "Retro UV Rotation"
    mode = 3
    timed = True
    parameters = (("Angle (rad)", 0.), ("Speed (rad/s)", 0.))


class Filmstrip(UVAnimation):
    timed = True
    parameters = (("Rate", 1.), ("Frame Count", 1.), ("UV Step", 1.), ("Phase (s)", 0.))


class HorizontalFilmstrip(Filmstrip, bpy.types.ShaderNodeCustomGroup):
    bl_idname = "ShaderNodeRetroHorizontalFilmstrip"
    bl_label = "Retro Horizontal Filmstrip"
    mode = 4


class VerticalFilmstrip(Filmstrip, bpy.types.ShaderNodeCustomGroup):
    bl_idname = "ShaderNodeRetroVerticalFilmstrip"
    bl_label = "Retro Vertical Filmstrip"
    mode = 5


class ModelProjection(Projection, bpy.types.ShaderNodeCustomGroup):
    bl_idname = "ShaderNodeRetroModelProjection"
    bl_label = "Retro Model Projection"
    mode = 6


class CylinderEnvironment(Projection, bpy.types.ShaderNodeCustomGroup):
    bl_idname = "ShaderNodeRetroCylinderEnvironment"
    bl_label = "Retro Cylinder Environment"
    mode = 7
    parameters = (("Scale", 1.), ("Camera Offset Scale", 1.))


GENERATORS = (ViewProjectionNoTranslation, ViewProjection, Scroll, Rotation, HorizontalFilmstrip,
              VerticalFilmstrip, ModelProjection, CylinderEnvironment)


def animation_node(tree, vector, mode, params, source):
    cls = GENERATORS[mode]
    node = tree.nodes.new(cls.bl_idname)
    if isinstance(node, Projection):
        node.coordinate_source = {0: "POSITION", 1: "NORMAL"}.get(source, "UV")
    for (name, _), value in zip(cls.parameters, params, strict=True):
        node.inputs[name].default_value = value
    tree.links.new(vector, node.inputs["Coordinates"])
    return node.outputs["UV"]


class RetroUVMenu(bpy.types.Menu):
    bl_idname = "NODE_MT_retro_uv_animation"
    bl_label = "Retro UV Animation"

    def draw(self, context):
        for cls in GENERATORS:
            op = self.layout.operator("node.add_node", text=cls.bl_label.removeprefix("Retro "))
            op.type = cls.bl_idname
            op.use_transform = True


def draw_add(menu, context):
    if context.space_data.tree_type == "ShaderNodeTree":
        menu.layout.menu(RetroUVMenu.bl_idname)


def register():
    for cls in (*GENERATORS, RetroUVMenu):
        bpy.utils.register_class(cls)
    bpy.types.NODE_MT_add.append(draw_add)


def unregister():
    bpy.types.NODE_MT_add.remove(draw_add)
    for cls in reversed((*GENERATORS, RetroUVMenu)):
        bpy.utils.unregister_class(cls)
