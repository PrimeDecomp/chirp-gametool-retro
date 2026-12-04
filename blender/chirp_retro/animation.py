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
