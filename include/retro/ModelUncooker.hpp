#pragma once

#include "libchirp/ChirpBinary.hpp"
#include "retro/MreaSpatialIndex.hpp"

#include <array>
#include <optional>
#include <vector>

namespace retro {
struct SCookedSurface {
  u32 materialIndex;
  // Bit n selects TexCoordN. Packed channels index the separate signed fixed-point UV table.
  u8 lightmapChannels = 0;
  u8 packedChannels = 0;
  // Different objects or local matrix palettes must have different spaces.
  std::optional< u32 > drawSpace;
  // Cooked model and local surface ordinals, independent of the coordinate space.
  std::optional< SMreaSurface > mrea;
};

struct SCookedModel {
  chirp::binary::ChirpBinary binary;
  // One entry per CGEO mesh, in cooked draw order.
  std::vector< SCookedSurface > surfaces;
  // Indexed by material slot, then material set. Each ID identifies all non-lightmap
  // material state in that set. An empty entry only matches the same material slot.
  std::vector< std::vector< u32 > > baseMaterials;
  std::vector< std::array< s16, 2 > > packedLightmapUVs;
  unsigned lightmapFractionalBits = 15;
  // Set only for a rigid model. A supplied CSKN takes precedence.
  bool rigid = false;
  // Title decoders rebase surface indices into one set of area-space attribute arrays.
  std::optional< CMreaSpatialIndex > spatialIndex;
};

// Produces CHIRB-ready geometry with the original material and UV bindings in CUSR.
chirp::binary::ChirpBinary UncookModel(SCookedModel model);
} // namespace retro
