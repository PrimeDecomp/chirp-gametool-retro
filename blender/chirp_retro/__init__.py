from . import provider


def register():
    try:
        import chirp_blender_api as api
    except ModuleNotFoundError as error:
        raise RuntimeError("Enable CHIRM Model I/O before Retro CHIRM Materials") from error
    api.register_provider("retro", provider)
    provider.base = api.model


def unregister():
    if provider.base:
        provider.base.PROVIDERS.pop("retro", None)
        provider.base = None
