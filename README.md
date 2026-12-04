# CHIRP Retro Game Tools

The C++ library adapts CHIRM documents to CHIRB sections using CHIRP's registered binary types and generated format schemas. Link the CMake target `chirp::retro` and include `retro/Adapters.hpp`. Call `chirp::Init()` before using the adapters.

`retro::Consume(source, projectRoot)` validates a CHIRM project, resolves its includes, and builds a `ChirpBinary`. `retro::Produce(binary, projectRoot)` extracts referenced images and returns a CHIRM document. Use `retro::WriteDocument` to write the resulting text.

Document factories are declared in `retro/DocumentFactory.hpp`. `GetRetroDocumentFactory()` provides the built-in formats. A game tool can copy it and register additional producers with their identifying and optional section types. Automatic detection returns an empty name when no unique format matches.

| CHIRB sections | CHIRM to CHIRB | CHIRB to CHIRM |
| --- | --- | --- |
| CVAT, CGEO, CJNT, CSKN, CTEX, CUSR | Supported | Supported |
| CMAT | Supported | Supported |

The adapters use CHIRP’s texture converter. It produces hardware-ready GX image and palette bytes in both little-endian and big-endian CHIRB containers.

CTEX reads CMPR textures from DDS files, including the mip chain. CHIRP exports BC1/DXT1 when possible and uses straight-alpha RGBA8 DDS when a transparent texel has nonzero RGB. Other formats use TGA. Indexed textures take their color map from the TGA. For a mipmapped `image.tga`, additional levels go in `image_mips/image_01.tga`, `image_mips/image_02.tga`, and so on. A path starting with `$/` resolves against the project root.

Configure with CMake 3.25 or later and a C++23 compiler. CMake fetches the pinned CHIRP revision. To use a local checkout, configure with `-DCHIRP_SOURCE_DIR=/path/to/CHIRP`.

## Command line

`retro-chirp format INPUT.chirm OUTPUT.chirm` adds a `#` comment beside each documented field and keeps a scalar reference with its key.
It works on individual documents without resolving a project and preserves empty animation placeholders.

```sh
cmake -S . -B build
cmake --build build
ctest --test-dir build --output-on-failure
build/retro-chirp produce project/armature.chirm armature.chirb --project-root project
build/retro-chirp consume armature.chirb extracted/armature.chirm --project-root extracted
```

Pass `--endian little` (the default) or `--endian big` on both commands to select the CHIRB byte order. Create the output directory first. By default, `produce` resolves paths relative to the input document's directory. `consume` writes images under the output document's directory. Use `--project-root` to select a different root. Automatic Model detection requires a CGEO mesh section or a CVAT vertex attribute section. A CUSR section identifies a Retro texture only when it contains the Retro texture reference record. To choose the document type explicitly, pass `--format Model`, `Texture`, `Armature`, `Material`, or `RetroTexture` to `consume`.

## Native Prime TXTR output

`retro-chirp cook` writes a native big-endian Prime TXTR from a CMPR `chirp_texture` or a
`retro_texture` binding. A binding can specify `storedImageBytes` for a short cooked payload.
Use a new output filename. The command leaves an existing output intact.

```sh
retro-chirp cook project/Texture.chirm output/Texture.TXTR --project-root project
```

## Retro textures

A `retro_texture` CHIRM references separate ordinary `chirp_texture` documents. `CTexture` supplies the GX image and its dimensions. For indexed images, `CGraphicsPalette` supplies a single IA8, RGB565, or RGB5A3 image with its own dimensions. Multiple textures can reference the same palette. The schema for the `@retro` fields is in `schemas/RetroTexture.json`. The complete projects in `examples/indexed` include their source TGAs.

The ordinary `chirp_texture` component owns its mip chain. Its file field accepts a whole-chain DDS/TGA path or one entry per level. A path supplies an authored level. `previous` samples the preceding level, and `root` samples level zero at the target resolution. `null` is accepted as an alias for `previous`. Retro compares complete GX bytes, including tile padding, when extracting legacy dense pyramids.

The reference CHIRB carries the component paths in CUSR. Distribute the referenced CHIRMs and image files with it. `retro::LoadRetroTexture` resolves the components for a game tool. `GetPaletteData()` returns the palette entries in row order.

`storedImageBytes` records a short cooked image's exact byte length, including a partial final tile. Dimensions and declared mip count stay intact. When recovering from a single-texture CTEX, supply the component definition to compare its rebuilt bytes with the stored image and infer the length. Supply the actual GX payload extent when extracting from a PAK. The original Metroid Prime cooker could truncate texture data. Echoes fixed that bug. Use the resource's logical extent where available and account for the PAK's alignment padding separately. Preserve an ambiguous in-image `0xFF` byte unless the original extent is known.

```sh
retro-chirp produce examples/indexed/Checker.chirm checker.chirb --project-root examples/indexed
retro-chirp consume checker.chirb checker.chirm --project-root examples/indexed
retro-chirp consume original-ctex.chirb recovered.chirm --texture-definition examples/indexed/Checker.chirm --project-root examples/indexed
```

Pass a prime-dehashing JSON map to restore an asset's original project path and casing. Use an output directory for this mode. The document keeps the original extension and adds `.chirm`. The ID defaults to the input filename stem. An unknown or ambiguous ID reports an error.

```sh
retro-chirp consume 7ed253fb.chirb extracted --name-map prime-dehashing/output_json/mp_resource_names_confirmed.json
```

The same option accepts the 16-digit Corruption IDs in `md5/md5_resources_confirmed.json`. To share palettes across loads, pass one `retro::SAssetPools` to `LoadRetroTexture`. Palette keys include the dimensions, GX format and hardware bytes.

## Retro material sets

A model lists its material sets in order with `materialSets = ("$/Default.chirm", "$/Alternate.chirm")` inside `@retro`. Each set lists its `retro_material` files in surface-slot order. Surface slots can share the same binding across sets.

Each binding references one standard `chirp_material` TEV setup and supplies its own texture paths, vertex descriptors and attribute formats (VAT). Its `TCG` table defines named UV animations. Each `uvSlots` entry specifies a GX generator type, coordinate source and local animation name. Multiple slots can use the same animation. Use `null` for a static slot. A TEV stage selects the UV slot and texture map independently.

```chirm
    TCG = (
        ("Drift", UVScroll, (0.5, 0.0, -0.125, 0.25)),
        ("Spin", UVRotation, (0.5, 0.125))
    )
    uvSlots = (
        (Mtx_3_4, Tex_1, "Spin"),
        (Mtx_3_4, Tex_0, "Drift")
    )
```

The full example under `examples/material-sets` contains a two-surface panel, two material sets, three bindings, one shared TEV setup and two textures. The native fixtures are a Prime version 2 CMDL and an Echoes version 4 CMDL with their TXTR dependencies. The following commands round-trip a material set. Both directions retain its external references.

```sh
retro-chirp produce examples/material-sets/Default.chirm default.chirb --project-root examples/material-sets
retro-chirp consume default.chirb default.chirm
```

Game adapters can call `LoadMaterialSet(path, projectRoot, pools)` to resolve the material graph. Reuse the same pools across loads to share matching bindings, TEV setups and palettes. The material-set test checks both native models' section extents, material offsets, texture slots, GX state and triangle indices against the resolved example.

## Disc resources and game decoders

Game tools mount a loose PAK with `OpenPakFile(path)` or a PAK in a disc's data partition with `OpenDiscPak(image, pakPath)`. The disc source uses encounter/nod and supports RVZ. The directory reader and decompressor are independent arguments to `CPakFactory::AddPak`. Tools can supply either function. When several mounted PAKs contain a resource, the first mount supplies it.

| Retail game | Directory reader | Decompressor |
| --- | --- | --- |
| Prime | `ReadPak35` | `DecompressZlib` |
| Echoes | `ReadPak35` | `DecompressLzo` |
| Corruption | `ReadPakV2` | `DecompressCmpd` |

The version 2 reader resolves 64-bit IDs and DATA-relative offsets. The CMPD decompressor uses the same segmented LZO implementation as Echoes and copies literal CMPD blocks. Uncompressed entries retain their recorded extent, including archive padding.

Register a shared decoder once and pass that registry to the game registries. A registration in a game registry overrides the inherited decoder for that FourCC. Game decoders receive the resource tag, payload and caller's parameter object. The payload span is valid for the duration of the call. The following example uses decoder functions supplied by the game tools.

```cpp
using namespace retro;
auto common = std::make_shared<CResourceDecoders>();
common->Register(chirp::FourCC("TXTR"), DecodeTexture);
auto echoes = std::make_shared<CResourceDecoders>(common);
echoes->Register(chirp::FourCC("CMDL"), DecodeEchoesModel);

auto factory = std::make_shared<CPakFactory>(echoes);
factory->AddPak(OpenDiscPak(image, "Metroid1.pak"), ReadPak35, DecompressLzo);
CObjectPool pool(factory);
auto token = pool.GetObj(modelTag);
const auto& model = std::any_cast<const Model&>(token.GetObj());
```

`IObjectStore` provides lookup by tag or PAK name, with optional parameters. Tokens for the same tag share a reference. `GetObj()` on the token locks the decoded object until the token unlocks or is destroyed. `HasObject` checks for a reference or a buildable resource. `ObjectIsLive` checks whether its decoded object is resident.

For a prebuilt encounter/nod installation, point `CMAKE_PREFIX_PATH` at the extracted libnod release. CMake otherwise builds the pinned nod source using Rust. The test image in `tests/fixtures/Mounts.rvz` contains synthetic Prime, Echoes and Corruption PAKs.

The Prime uncooker looks up each CMDL or MREA material in
`data/prime1-material-names.json` and writes the name into its binding CHIRM.
The catalog key is the uppercase seed-zero XXH64 of the native material record followed by
its bound TXTR IDs as big-endian words in slot order. An unknown key gets the name
`Material <hash>`. Pass `--material-names FILE.json` to either uncook command to use another
catalog. Blender reads the authored name and mesh bindings retain their native slot numbers.

Run `python3 tools/analyze_materials.py output.json *.pak --name-map names.json` to rebuild
the catalog from Prime 1 archives and verified texture names. The offline scan follows TEV
register use, texture-coordinate sources, UV animation and blending. The scanner needs
libxxhash. The compiled uncooker reads the resulting JSON directly.

### Restoring model surfaces in Blender

Game decoders register CMDL or world geometry with `CResourceDecoders::RegisterModel`. Supply the cooked surface order, material slot, lightmap channel mask and any packed UV array. Assign equal base material IDs only when the bindings across a material set agree apart from lightmap pages. Give independent world objects and local matrix palettes distinct draw spaces. The uncooker records each source surface and its original material in the model's `retro.surfaceRanges` userdata.

Build the `retro-blender` target with `-DRETRO_BUILD_BLENDER=ON`. Install `blender/chirp_retro.zip` on the same platform, with CHIRM Model I/O enabled. Import the model CHIRM and select its project root. The preview starts with the first material set. Select another under **Collection Properties → CHIRM Material Sets**. Each set resolves its texture stages through libchirp-retro and shares packed images across materials. UV scroll, rotation and horizontal and vertical filmstrips follow the Blender timeline and scene frame rate. Polygon material assignments and per-corner UV edits survive export.

To run the Blender render regression, set `CHIRP_BLENDER_PACKAGE_DIR` to the build directory containing CHIRP's `chirp_io` package and run CTest. The test checks skinned and world geometry after saving and reopening the blend file.

The Retro Blender plugin requires CHIRM Model I/O 0.2.0. It resolves each Retro material binding and supplies its complete TEV setup to the base extension, including untextured stages. View-relative normal projections use the Blender camera. The game tool retains ownership of native resource IDs, cooked layouts and texture encoding.

The Retro extension 0.2.1 adds **Retro UV Animation** to the Shader Editor's **Add** menu. An imported animated sample connects its coordinate source to one node and feeds the node's UV output to the image texture. Scroll, rotation and filmstrip nodes expose their parameters and scene-driven time in seconds. Projection nodes select UV, world position or world normal input. These controls are saved in the Blender scene. The source animation definitions are in the Retro binding's `TCG` table.

### Uncooking Prime 1 characters and PAK roots

Pass all PAKs in the project together so the exporter can identify shared dependency groups.
The output directory is created after a successful export. To extract one character set, use
its native ID and the PAK containing it. Additional PAKs supply child resources.

```sh
retro-chirp uncook-paks Project A.pak B.pak --name-map mp_resource_names_confirmed.json
retro-chirp uncook-asset Samus Metroid2.pak ANCS 77289A4A --name-map mp_resource_names_confirmed.json
retro-chirp produce character.chirm character.chirb --endian big
retro-chirp consume character.chirb restored.chirm --endian big
retro-chirp cook restored.chirm character.ANCS --project-root Samus
retro-chirp cook Project/A.pak.chirm rebuilt.pak --project-root Project --animation-source original-animations
```

To build the complete skinned Samus example, including the nine CMDLs, their GX materials and
the CMPR texture documents, run the example extractor with the same PAK and verified name map.

```sh
python3 examples/samus_project.py Metroid2.pak mp_resource_names_confirmed.json Samus --tool ./retro-chirp
```

The project keeps the Blender-facing `.cmdl.chirm` at the model's canonical path. Its
`@retro nativeModel` points to the adjacent `.cmdl.layout.chirm`, which describes the native
vertex tables, material records and GX primitive runs. Cook either document to a Prime 1 CMDL.
Unchanged draws retain their original strips and fans. A vertex or per-corner UV edit can be
cooked back into a Samus model with the same surface and draw grouping. Skin weights are
authored by bone name in the separate CSKR document. The CINF at the character’s canonical
path is a standard CHIRP armature. Its ordered `bodyPartsToKeep` list identifies the native
body parts. Segment gaps retain their joint slots when used by skins. Standalone native
cooking writes the logical resource length, and the PAK writer handles storage alignment.

For example, after enabling both Blender extensions, run the retail check from the repository:

```sh
blender -b --python-exit-code 1 --python tests/BlenderCmdlSkin.py -- Samus Metroid2.pak ./retro-chirp
```

ANCS, CMDL, CINF, CSKR, EVNT and DGRP support standalone text, binary and native conversion.
PAK manifests resolve named roots and recursively cook supported resource types. The ANIM
source directory supplies original game files named by eight-digit uppercase ID and the
extension .ANIM. Resources whose native adapter is unavailable retain their references in
the exported manifest. Their cooker must be supplied before such a PAK can be rebuilt.

[Prime asset schemas and reference encoding](schemas/PrimeAssets.md)
