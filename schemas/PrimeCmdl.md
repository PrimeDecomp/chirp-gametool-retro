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

The surface center is the arithmetic mean of its referenced position indices.
Each index contributes once, in first-corner order, even across UV seams.
The surface normal gives each triangle equal weight. For vertices A, B and C,
the cooker rounds B − A to f32, keeps C − A in f64 through the cross product,
then rounds the cross product to f32. Normalization rounds the squared length
to f32 before taking its square root and dividing in f64. Both the center and
the mean of the unit face normals accumulate in f32. The cooker normalizes
the mean direction twice, rounding the components after each normalization.
An empty surface or a mean with every component below f32 epsilon in absolute
value uses the positive X axis.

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
