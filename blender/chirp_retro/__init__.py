from importlib import import_module

import bpy

from . import animation, provider


def register():
    importer = bpy.types.Operator.bl_rna_get_subclass_py("IMPORT_SCENE_OT_chirm")
    if importer is None:
        raise RuntimeError("Enable CHIRM Model I/O before Retro CHIRM Materials")
    api = import_module(importer.__module__)
    if not hasattr(getattr(api, "MaterialRenderer", None), "gx_material"):
        raise RuntimeError("Retro CHIRM Materials requires CHIRM Model I/O 0.2.0 or newer")
    animation.register()
    api.register_provider("retro", provider)
    provider.base = api.model


def unregister():
    if provider.base:
        provider.base.PROVIDERS.pop("retro", None)
        provider.base = None
    animation.unregister()
