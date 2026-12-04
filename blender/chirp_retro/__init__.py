from importlib import import_module

import bpy

from . import provider


def register():
    importer = bpy.types.Operator.bl_rna_get_subclass_py("IMPORT_SCENE_OT_chirm")
    if importer is None:
        raise RuntimeError("Enable CHIRM Model I/O before Retro CHIRM Materials")
    api = import_module(importer.__module__)
    api.register_provider("retro", provider)
    provider.base = api.model


def unregister():
    if provider.base:
        provider.base.PROVIDERS.pop("retro", None)
        provider.base = None
