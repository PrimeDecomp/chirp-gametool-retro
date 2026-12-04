# Prime 1 project documents

The Retro adapter reads and writes the following CHIRM document types. Each binary section
uses CHIRB's selected byte order. The native Prime 1 cooker uses big endian. All offsets
and array sizes in these formats come from the authored fields or array lengths.

| CHIRM | CHIRB section 0.1 | Text sections, in order |
| --- | --- | --- |
| retro_ancs | RACS | character_set, animation_set |
| retro_cinf | RCIN | bones, bone_directory |
| retro_cskr | RCSK | vertex_groups, footer |
| retro_evnt | REVT | events |
| retro_dgrp | RDGP | members |
| retro_pak | Text manifest | named_resources |

The first section of each standalone binary asset has a nativeAlignment property of 1 or 32.
A resource exported from a PAK also has a resourceIdentity property. A known identity is the
original cooked path, including the dollar sign, slash and native extension. An unknown identity
is the original unsigned 32-bit ID. The cooker calculates the Prime CRC32 over the ASCII-lowercased
UTF-8 bytes of a cooked path, with initial value 0xffffffff and no final XOR. An authoring filename
may differ from the cooked path.

A child reference is a tuple of (FourCC, identity, project CHIRM path). References to the same
CHIRM may have different identities. In nullable ANCS fields, null represents native 0xffffffff
and integer 0 represents native zero. The native cooker preserves both spellings.
CHIRB reference kinds are byte 0 for null, 1 for a 32-bit ID, 2 for a cooked path, and 3 for
native zero. Kinds 1 and 2 are followed by their identity and a NUL-terminated CHIRM path.
The dedicated section payload starts with a document identity kind (0 absent, 1 ID, 2 path)
and the corresponding value. The final byte specifies native alignment. Strings are
NUL-terminated, FourCCs occupy four bytes, and the Prime records between those fields follow
their native field order with typed child references.

## Character, skeleton and skin

Each character_set row is an ordered record of (field name, value) pairs. It contains the
character ID, revision, name, model, skin, skeleton, animation names, PAS database, particle
references and flags. Character revisions 2–6 also carry bounds and effects, revisions 4–6
add frozen model and skin, revisions 5–6 add animation IDs, and revision 6 adds particle flags.
The animation_set row contains the table count, named meta-animation trees, transitions and
default transition. Tables 2, 3 and 4 add additive settings, half transitions and ANIM/EVNT
pairs respectively. ANCS owns these records. Each ANIM child has a zero-byte CHIRM.

A CINF bone row contains its ID, parent, position and linked bone IDs. The bone_directory row
contains build order and name-to-bone entries. Each CSKR vertex group has ordered bone/weight
pairs and a run length. The footer row contains the two native footer tables. A 0xffffffff
table count selects a single value, otherwise each entry has three words.

EVNT has one record with its revision and ordered Boolean, integer and particle events,
plus sound events in revision 2. Particle entries use child references.

## PAK and dependency groups

Each named_resources row starts with its unique, case-preserved PAK directory name. Row order
and resource table offsets have no bearing on identity. A reference row contains the name,
the string "reference" and a child reference. An inline group row contains the name,
"group", its identity, its ordered tuple of member references and native alignment. A
standalone DGRP stores one member reference per row. The PAK manifest contains only named
roots. Referenced documents supply the dependency graph.

Across the PAKs supplied to one export, resources are bucketed by FourCC and XXH64 of their
decompressed native bytes with seed zero. Contents must compare equal before paths are shared.
Named, project-root DGRPs used in one PAK are inline. A DGRP shared across PAKs gets a
standalone CHIRM even at the project root. Nested DGRPs are referenced by file. Empty ANIM
output is generated after deduplication, which keeps distinct animations separate.
