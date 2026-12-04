"""Retro texture-coordinate animation in Blender's vertically flipped UV space."""

def clock(tree):
    node = tree.nodes.get("Retro animation seconds")
    if node:
        return node.outputs[0]
    import bpy
    node = tree.nodes.new("ShaderNodeValue")
    node.name = "Retro animation seconds"
    driver = node.outputs[0].driver_add("default_value").driver
    for name, path in (("start", "frame_start"), ("fps", "render.fps"), ("base", "render.fps_base")):
        var = driver.variables.new()
        var.name = name
        var.targets[0].id_type = "SCENE"
        var.targets[0].id = bpy.context.scene
        var.targets[0].data_path = path
    driver.expression = "((frame - start) * base / fps) % 900"
    return node.outputs[0]


def scalar(tree, operation, *values):
    node = tree.nodes.new("ShaderNodeMath")
    node.operation = operation
    for socket, value in zip(node.inputs, values):
        if isinstance(value, (int, float)):
            socket.default_value = value
        else:
            tree.links.new(value, socket)
    return node.outputs[0]


def animate_uv(tree, vector, mode, params):
    seconds = clock(tree)
    if mode == 3:  # UVRotation about (0.5, 0.5) in source UV space.
        angle = scalar(tree, "MULTIPLY_ADD", seconds, -params[1], -params[0])
        rotation = tree.nodes.new("ShaderNodeVectorRotate")
        rotation.rotation_type = "Z_AXIS"
        rotation.inputs["Center"].default_value = (.5, .5, 0)
        tree.links.new(angle, rotation.inputs["Angle"])
        tree.links.new(vector, rotation.inputs["Vector"])
        return rotation.outputs["Vector"]

    delta = tree.nodes.new("ShaderNodeCombineXYZ")
    if mode == 2:  # UVScroll
        for axis, sign in ((0, 1), (1, -1)):
            offset = scalar(tree, "MULTIPLY_ADD", seconds, sign * params[axis+2], sign * params[axis])
            tree.links.new(offset, delta.inputs[axis])
    else:  # HorizontalFilmstrip or VerticalFilmstrip
        rate, frames, step, phase = params
        phase_time = scalar(tree, "ADD", seconds, phase)
        cycle = scalar(tree, "MULTIPLY", phase_time, rate * step)
        fraction = scalar(tree, "MODULO", cycle, 1)
        frame = scalar(tree, "TRUNC", scalar(tree, "MULTIPLY", frames, fraction))
        offset = scalar(tree, "MULTIPLY", frame, step if mode == 4 else -step)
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
    if source in (0, 1):
        if source == 0 and mode != 1:
            vector = shift(vector, origin, "SUBTRACT")
        if source == 1 and mode == 1:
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
            scale = params[0]*.5
            loc = split(transform((0, 0, 0), "POINT", "CAMERA", "WORLD"))
            du = scalar(tree, "MODULO", scalar(tree, "MULTIPLY", scalar(
                tree, "ADD", loc[0], loc[1]), .025*params[1]), 1)
            dv = scalar(tree, "MODULO", scalar(tree, "MULTIPLY", loc[2], .05*params[1]), 1)
    uv = tree.nodes.new("ShaderNodeCombineXYZ")
    tree.links.new(scalar(tree, "MULTIPLY_ADD", u, scale, du), uv.inputs[0])
    tree.links.new(scalar(tree, "SUBTRACT", 1, scalar(tree, "MULTIPLY_ADD", v, scale, dv)), uv.inputs[1])
    return uv.outputs[0]
