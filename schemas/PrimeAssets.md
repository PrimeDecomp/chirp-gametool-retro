# Prime 1 project documents

The Retro adapter reads and writes the following CHIRM document types. Each binary section
uses CHIRB's selected byte order. The native Prime 1 cooker uses big endian. All offsets
and array sizes in these formats come from the authored fields or array lengths.

| CHIRM | CHIRB section | Text sections, in order |
| --- | --- | --- |
| retro_ancs | RACS | character_set, animation_set |
| retro_ancs_part | RPRT | component |
| chirp_armature (CINF) | CJNT, CSKN, CUSR | joints, skin, Retro fields |
| [retro_cmdl](PrimeCmdl.md) | RCMD | model_header, material_sets, positions, normals, colors, uvs, optional short_uvs, surfaces |
| retro_cskr | RCSK | vertex_groups, footer |
| retro_evnt | REVT | events |
| retro_dgrp | RDGP | members |
| retro_pak | Text manifest | named_resources |

Standalone cookers write the logical payload. The PAK writer aligns the stored buffers to 32-byte boundaries. Older documents with nativeAlignment remain readable. A mapped child reference contains
only its project-relative CHIRM filename, including the native extension. For example:

```text
("animation", "$/Characters/Samus/cooked/B_ready_samus.ani.chirm")
```

The cooker removes the last `.chirm`, folds ASCII letters to lowercase and computes Prime CRC32
with initial register 0xffffffff and no final XOR. An unmapped child is its original numeric asset ID. Its default
document is `$/assets/<FourCC>/<8-digit-hex-ID>.chirm`. If an ID uses a named or shared
document, a `retro_resource_paths` text index supplies its path. Rows contain FourCC, ID
and CHIRM path. The PAK manifest's optional `resourcePaths` property points to this index.
Single-asset projects use `$/resource_paths.chirm` if they need an index. Distinct IDs
can resolve to the same editable payload.
PAK and DGRP entries also use a single path or ID. The cooked filename extension identifies the
native FourCC when possible. For a numeric ID or an ambiguous filename, the section's
`referenceTypes` property lists (zero-based link ordinal, FourCC) pairs. Ordinals follow row
order and include each member of inline groups. An inline group's own identity is not a link.
The writer omits the document identity for a canonical path and writes an `assetID` property
for an unmapped Prime document. Imported legacy three-field references remain readable.
In nullable ANCS fields, null denotes 0xffffffff and integer zero denotes native zero.

RPRT 0.1 stores a NUL-terminated component kind and one typed value. Value tags 0 through 5
select null, Boolean byte, signed 64-bit integer, IEEE binary64, NUL-terminated string and
counted tuple. The two 32-bit words of each 64-bit scalar are high word first, each in the
CHIRB byte order. RACS 0.2 stores document identity, native alignment and the two NUL-terminated
set references. RACS 0.3 stores inline sets. RDGP and REVT 0.2 add reference kind 4 for a
single path and kind 5 for an unsigned 32-bit asset ID. Kind 1 carries a numeric ID and path, kind 2 a legacy cooked path and document
path, kind 0 null and kind 3 native zero. Readers also accept the original section revisions.

## Character, skeleton and skin

An inline character row is an ordered record of (field name, value) pairs. It contains the
character ID, revision, name, model, skin, skeleton, animation names, PAS database, particle
references and flags. Character revisions 2–6 also carry bounds and effects, revisions 4–6
add frozen model and skin, revisions 5–6 add animation IDs, and revision 6 adds particle flags.
The animation_set row contains the table count, named meta-animation trees, transitions and
default transition. Tables 2, 3 and 4 add additive settings, half transitions and ANIM/EVNT
pairs respectively. Each root section references its component document. A component has one row containing its kind and value. A repeated populated record or list may be replaced by its component path. Empty sets belong to their individual ANCS, and empty nested records stay inline. Each ANIM child has a zero-byte CHIRM.

CINF uses the standard CHIRP armature schema. Joint row zero corresponds to Prime 1's
`CSegId::Root()` (3). Joint row `i` corresponds to segment `i + 3`. The runtime values
Null (0), Character (2) and Invalid (255) have no authoring joints. A root parent is 65535 in CHIRP.

The ordered `@retro.bodyPartsToKeep` list names the segments in the native body-part list.
The conversion follows `CHierarchyPoseBuilder::BuildIntoHeirarchy` by visiting parents before
their children and prepending each new child to its parent's sibling chain. CINF supplies
absolute unrotated bind origins. Joint translations are parent-relative, and CSKN inverse
bind matrices retain the original absolute rest positions at float precision.

When a segment is missing between two IDs, the joint table retains its slot. The uncooker
uses stored names, parent IDs and connected-part records. It also checks CINFs in the supplied
PAKs for a rig whose surviving names, IDs and parent chains agree. A compatible rig can
supply a pruned joint's name, parent and rest position. An unresolved slot is named `Segment_N`
and placed at its inferred parent's origin, or at the root when there is no recorded edge.
The cooker collapses unkept ancestors when rebuilding ordinary CINF parent links. Exceptional
native record order, adjacency, name aliases and references to absent parents are represented
with the optional editable fields `cinfNodeOrder`, `cinfConnections`, `cinfNames` and `cinfParents`.

CSKR vertex groups store ordered bone-name/weight pairs and a vertex run length. Their
`armature` reference comes from the ANCS character's skin/skeleton pair and also applies to
its frozen skin. During cooking, a name selects the corresponding armature joint and native
segment. A standalone skin with no available CINF uses `Segment_N` names. RCSK revision
0.2 carries the armature reference and influence names. Legacy RCIN and numeric RCSK
files remain readable. The footer row contains the two native footer tables. A 0xffffffff
table count selects a single value, otherwise each entry has three words.

EVNT has one record with its revision and ordered Boolean, integer and particle events,
plus sound events in revision 2. Particle entries use child references.

## PAK and dependency groups

Each named_resources row starts with its unique, case-preserved PAK directory name. Row order
and resource table offsets have no bearing on identity. A reference row contains the name,
the string "reference" and a child reference. An inline group row contains the name,
"group", its identity, its ordered tuple of member references. A
standalone DGRP stores one member reference per row. The PAK manifest contains only named
roots. Referenced documents supply the dependency graph.

The uncooker indexes each archive by FourCC and asset ID before visiting the data. Physical
seek copies contribute one logical entry. The project-wide preprocessing pass compares
decompressed native bytes using seed-zero XXH64 within each eligible resource type and confirms
every hash match by comparing the original bytes. Each unique parent contributes its outgoing
edges once. References from another PAK also record that PAK as an owner. The write pass starts
after all candidate paths and DGRP owners have been determined.

Canonical files retain their paths. Distinct empty resources retain their identities. An EVNT
with no events is empty in both revisions, including native alignment bytes. DGRPs without
members and PAS databases with zero states and the unset default also have no authored
contents. Populated anim clips are compared before their zero-byte authoring placeholders are
written. A root-level named DGRP used by a single archive is inline. A shared DGRP is a
standalone file, including at project root. PAK manifests list only named resources.
