# Prime 1 CMDL

The `retro_cmdl` CHIRM describes a complete revision 2 native CMDL. Its companion CSKR uses the existing `retro_cskr` schema. CSKR vertex runs consume positions in their stored order. Changing a position in place preserves its weight assignment. Reordering or inserting positions also requires updating the skin runs and affected draw indices.

## Cooking an authoring model

The Samus project uses a canonical `chirp_model` for each character model. Its
vertex tables supply positions in the CSKR weight order. Mesh rows supply the
triangles, corner attributes and material slots. The cooker resolves
`@retro.materialSets` to compile the GX materials, rebuilds the bounds, and emits
GX triangle lists, strips and fans. When the mesh supplies a sequence of strip
or fan batches with an optional final triangle list, the cooker retains their
boundaries. For other meshes it compares authored batches with repacked runs,
choosing the smaller 32-byte-aligned display list. Ties favor fewer commands,
then fewer unpadded bytes, then the authored batches. Both encodings preserve
triangle order, winding and enabled corner attributes.

The surface center is the arithmetic mean of the positions of distinct authored
corners. Visit the triangles in order and count the first occurrence of each
tuple of enabled attribute indices. A split normal or UV can make one position
contribute more than once. Add each component in f32. GameCube divides the
component sum by the count. Trilogy multiplies it by the f32 reciprocal of the
count. An empty surface has center (0, 0, 0).

The cooker counts corners before packing normals. Converting a float normal to
S16.14 truncates each component towards zero. Distinct float normals can pack
to the same slot and erase a seam from the native display list. In that case
the packed mesh alone does not identify the original corner weights.

### Recovering corner normals from companion models

`data/prime1-model-companions.json` links six fixed-normal CMDLs to float-normal
versions of the same mesh or part. `models` identifies each decompressed CMDL by
asset ID, canonical CHIRM path and SHA-256 through the end of the last declared
section. `targets` lists zero-based target surfaces and alternative donor links
in preference order. Each link identifies the source surfaces and the transform
from donor space to target space. For row vectors, compute
`p_target = scale * (p_donor * rotation) + translation` and
`n_target = f32(n_donor * rotation)`.

For example, to recover the Mines crane, use the same name map for uncooking
that you normally use for Prime assets.

```sh
retro-chirp uncook-asset Crane metroid5.pak CMDL 8C795329 --name-map mp_resource_names_confirmed.json
python3 tools/model_companions.py 8C795329 Crane/Recovered.chirm --project-root Crane --pak metroid5.pak
retro-chirp cook Crane/Recovered.chirm Crane/Recovered.CMDL --project-root Crane
```

The resulting authoring model links the existing materials and contains editable
float normals. `--pak` accepts several archives when the donor lives in another
PAK. With a different project layout, pass `--material-set '$/path/to/Default.chirm'`
for each variant in order. The reader matches triangles in either winding, checks
all available correspondences for each reused corner and requires the transformed
float normal to truncate to the target's exact S16.14 words. A missing or ambiguous
corner leaves the corresponding packed corner group intact. Recovery uses the
mesh attributes alone. The native center bytes are read only by the verification.

For surface normals, each triangle contributes its unit face normal. A triangle
with a repeated vertex contributes zero to the sum and still counts towards
the average. The cooker accumulates in draw order and normalizes the mean
twice, rounding the components to f32 after each normalization. An empty
surface or a mean with every component below f32 epsilon in absolute value
uses the positive X axis.

The `cook` command defaults to `--target gamecube`. Use `--target trilogy`
for assets authored for the Trilogy release, including the new RS5 interface
models. The target also applies to canonical models reached through a PAK
manifest. The same CHIRM can be cooked for either target.

| Calculation | GameCube | Trilogy |
| --- | --- | --- |
| Edges of the triangle (A, B, C) | Round X and Y of B − A to f32. Keep its Z component and all of C − A in f64 through the determinant. | Round both edge vectors to f32 before evaluating the determinant in f64. |
| Unit direction | Round the cross product to f32. Sum the component squares in f64, round the squared length to f32, and divide by its f64 square root. | Round the cross product to f32. Accumulate X², Y² and Z² using two fused multiply-adds, take the f32 square root and multiply by its f32 reciprocal. |
| Mean face normal | Divide the f32 component sums by the triangle count. | Multiply the f32 component sums by the f32 reciprocal of the triangle count. |

To compare the geometry-derived normals against local PAKs, run the corpus test
once for each target. It reads the native normals only for the byte comparison.

```sh
python3 tests/PrimeSurfaceNormals.py ./retro-chirp --target gamecube Metroid1.pak Metroid2.pak
python3 tests/PrimeSurfaceNormals.py ./retro-chirp --target trilogy RS5.pak
```

Model flags can be edited directly in the canonical CHIRM. For example, the
Varia Suit uses `modelFlags = 0x1 | 0x4`. The Retro reader also recognizes
`CMDL.Skinned | CMDL.PackedUVs`. Integer-only expressions work in the base
CHIRP reader without loading a game extension.

## Sections

Sections occur in the following order. Each array section contains one row with a single list of tuples.

| Section | Contents |
| --- | --- |
| `model_header` | One row with a u32 flag expression (for example `CMDL.Skinned | CMDL.PackedUVs`), minimum XYZ and maximum XYZ (f32 triples). An optional `assetID` or `resourceIdentity` property preserves the model identity. |
| `material_sets` | One row per variant with its TXTR references and its material records in slot order. A known TXTR uses its CHIRM path. An unmapped TXTR uses its designated u32 ID. The two native sentinels use zero and null. |
| `positions` | Model-space XYZ f32 values in native index order. |
| `normals` | XYZ f32 values, or signed 16-bit components with 14 fractional bits when model flag 0x2 is set. |
| `colors` | RGBA tuples, each component u8. |
| `uvs` | Texture coordinate pairs (S, T), f32. All ordinary texture coordinate indices address this table. |
| `short_uvs` | Present when model flag 0x4 is set. Each pair contains two unsigned 16-bit components with 15 fractional bits. TexCoord0 addresses this table for a material with flag 0x2000. |
| `surfaces` | One row per native surface. Fields are center XYZ, material slot, u16 mantissa, u32 parent pointer storage, u32 next pointer storage, normal XYZ, optional bounds (empty or six f32 values), and GX draws. Bounds contain minimum XYZ followed by maximum XYZ. |

The header flag names are `CMDL.Skinned` (0x1), `CMDL.FixedPointNormals` (0x2), and `CMDL.PackedUVs` (0x4). Unrecognized bits retain their hexadecimal mask. A numeric mask remains valid.

Each draw contains its u8 GX opcode, including the low three vertex format bits, and an ordered list of corners. The first material set supplies the surface descriptor. Matrix selectors enabled by descriptor bits 24–31 come first as u8 values. The remaining corner fields follow Position, Normal, Color0, Color1 and TexCoord0–7, skipping disabled attributes. Modes 1 and 2 use u8 fields and mode 3 uses u16 fields. The draw opcode and original index order preserve strips, fans and degenerate triangles.

## Native material fields

Each material record is an ordered list of named fields. Optional fields appear only when the corresponding material flag is set.

| Field | Contents |
| --- | --- |
| `materialFlags` | Native u32 feature flags. |
| `textureIndices` | u32 indices into this set's TXTR reference table. |
| `vertexAttributeFlags` | Descriptor bits controlling each GX corner field. |
| `sortGroup` | Native u32 material group index. |
| `konstColors` | RGBA8 constant colors, present for flag 0x8. |
| `blendDestination`, `blendSource` | u16 GX blend factors in native order. |
| `indirectTextureSlot` | u32 indirect reflection texture slot, present for flag 0x400. |
| `channelFlags` | u32 lighting channel configurations. |
| `tevStages` | Each stage contains four u32 words (RGB inputs, alpha inputs, RGB operation, alpha operation), four u8 fields (reserved, konst alpha, konst RGB, raster channel), the reserved u16 texture-order field, the u8 texture map and the u8 texture coordinate. |
| `texGenFlags` | u32 GX texture coordinate generator settings. |
| `uvAnimations` | Each entry contains its native mode and its f32 parameters in order. Modes 0 through 8 have 0, 0, 4, 2, 4, 4, 0, 2 and 9 parameters respectively. |

## RCMD section

A standalone CHIRB stores a single `RCMD` section at revision 0.1 and element count 1. Its numeric fields follow the enclosing CHIRB endianness. The payload starts with a one-byte document identity discriminator (0 absent, 1 u32 ID, 2 string path), followed by the selected value. Strings are a u32 byte length and UTF-8 bytes.

The model flags, bounds, section count and material set count follow. RCMD then stores the explicit vertex-array element counts in section order. The section-length table and 32-byte-aligned material, array, surface directory and surface sections follow the Prime CMDL layout described above. In the material texture table, each reference is tagged separately (0 null, 1 string CHIRM path, 2 u32). All section offsets and sizes are in bytes.

Native cooking regenerates the revision 2 header, table counts, offsets, display list sizes and zero alignment bytes. Each surface section length gives the full display-list extent. Its native u16 display size stores the low 16 bits of the aligned length. On uncook, native array sections only provide their padded size. The reader keeps each indexed record and every nonzero unused record, then strips up to 31 trailing zero alignment bytes. RCMD's explicit counts also preserve intentionally authored unreferenced zero records.
