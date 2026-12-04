# CHIRP Retro Game Tools

The C++ library adapts CHIRM documents to CHIRB sections using CHIRP's registered binary types and generated format schemas. Link the CMake target `chirp::retro` and include `retro/Adapters.hpp`. Call `chirp::Init()` before using the adapters.

`retro::Consume(source, projectRoot)` validates a CHIRM project, resolves its includes, and builds a `ChirpBinary`. `retro::Produce(binary, projectRoot)` extracts referenced images and returns a CHIRM document. Use `retro::WriteDocument` to write the resulting text.

Document factories are declared in `retro/DocumentFactory.hpp`. `GetRetroDocumentFactory()` provides the built-in formats. A game tool can copy it and register additional producers with their identifying and optional section types. Automatic detection returns an empty name when no unique format matches.

| CHIRB sections | CHIRM to CHIRB | CHIRB to CHIRM |
| --- | --- | --- |
| CVAT, CGEO, CJNT, CSKN, CTEX, CUSR | Supported | Supported |
| CMAT | Awaiting the upstream material writer | Supported |

The adapters use CHIRP’s texture converter. It produces hardware-ready GX image and palette bytes in both little-endian and big-endian CHIRB containers.

CTEX reads CMPR textures from DDS files, including the mip chain. CHIRP exports BC1/DXT1 when possible and uses straight-alpha RGBA8 DDS when a transparent texel has nonzero RGB. Other formats use TGA. Indexed textures take their color map from the TGA. For a mipmapped `image.tga`, additional levels go in `image_mips/image_01.tga`, `image_mips/image_02.tga`, and so on. A path starting with `$/` resolves against the project root.

Configure with CMake 3.25 or later and a C++23 compiler. CMake fetches the pinned CHIRP revision. To use a local checkout, configure with `-DCHIRP_SOURCE_DIR=/path/to/CHIRP`.

## Command line

```sh
cmake -S . -B build
cmake --build build
ctest --test-dir build --output-on-failure
build/retro-chirp produce project/armature.chirm armature.chirb --project-root project
build/retro-chirp consume armature.chirb extracted/armature.chirm --project-root extracted
```

Pass `--endian little` (the default) or `--endian big` on both commands to select the CHIRB byte order. Create the output directory first. By default, `produce` resolves paths relative to the input document's directory. `consume` writes images under the output document's directory. Use `--project-root` to select a different root. Automatic Model detection requires a CGEO mesh section or a CVAT vertex attribute section. Userdata alone does not identify a format. To choose the document type explicitly, pass `--format Model`, `Texture`, `Armature`, or `Material` to `consume`.
