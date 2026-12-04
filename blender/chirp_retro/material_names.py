"""Name the appearance of a resolved GX material without changing its render state."""
import re
from pathlib import PurePosixPath


def describe_material(stages, bindings, blend):
    """Stages contain the numeric RGB A/B/C/D inputs and operation, in draw order."""
    reflected = emissive = organic = crystal = plastic = metallic = False
    motion = ""
    region = ""
    has_texture = False
    if len(stages) != len(bindings):
        raise ValueError("Each TEV stage requires a matching binding entry")
    for (inputs, operation), binding in zip(stages, bindings):
        if binding is None or not any(arg in (8, 9) for arg in inputs):
            continue
        has_texture = True
        reference, source, animation = binding
        name = PurePosixPath(reference).name.lower().split(".")[0]
        words = set(re.split(r"[^a-z0-9]+", name))
        projected = source == 1 and animation and animation[0] in (0, 1, 7)
        reflected |= bool(projected)
        metallic |= bool(projected and ("metal" in words or inputs == (15, 6, 8, 0)))
        crystal |= "crystal" in words
        plastic |= "plastic" in words
        organic |= bool(words & {"skin", "face", "flesh"})
        if not region:
            region = " ".join(w.title() for w in re.split(r"[^a-z0-9]+", name)
                              if w in {"head", "chest", "face", "torso", "arms", "arm", "legs", "gun"})
        adds_texture = operation == 0 and inputs[3] == 0
        emissive |= adds_texture and any(t in name for t in ("incan", "glow", "emiss"))
        if animation:
            mode, params = animation
            if mode == 2 and any(params[2:4]):
                motion = "Scrolling"
            elif mode == 3 and params[1]:
                motion = "Rotating"
            elif mode in (4, 5) and params[0] and params[2]:
                motion = "Filmstrip"

    blend_mode, src, dst = blend
    if blend_mode == 1 and (src, dst) == (1, 1):
        surface = "Additive Glow"
    elif blend_mode == 1 and (src, dst) == (4, 5):
        surface = "Translucent Reflective" if reflected else "Translucent"
    elif crystal and reflected:
        surface = "Reflective Crystal"
    elif plastic:
        surface = "Glossy Plastic" if reflected else "Plastic"
    elif metallic:
        surface = "Metallic"
    elif reflected:
        surface = "Reflective"
    elif organic:
        surface = "Organic"
    elif motion and emissive:
        surface = "Energy"
    else:
        surface = "Matte Diffuse" if has_texture else "Untextured"
    emission = "Emissive" if emissive and surface not in ("Energy", "Additive Glow") else ""
    return " ".join(word for word in (motion, surface, emission, region) if word)


def slot_names(labels):
    """Keep duplicate labels distinct using their stable native material slot."""
    used = set()
    for index, label in enumerate(labels):
        if label in used:
            label += f" {index}"
        used.add(label)
        yield label
