#pragma once

#include "libchirp/math/ChirpAabb.hpp"

#include <optional>
#include <span>
#include <vector>

namespace retro {
// Absolute distance in model or area coordinates used to reconstruct cooked seams.
inline constexpr double kSurfaceJoinTolerance = 1.e-5;

struct SMreaSurface {
  u32 worldModel;
  u32 surface;
};

// Echoes stores two tables after the last surface of each cooked world model.
struct SMreaGroupTables {
  std::span< const u8 > ids;
  std::span< const u8 > lookup;
};

class CMreaSpatialIndex {
  using Box = chirp::math::ChirpAabb;
  using Point = chirp::math::ChirpVector3;
  struct SNode {
    u16 bitmap;
    u16 axes;
    std::array< u16, 8 > children{};
  };
  struct SGroup {
    Box bounds;
    u32 worldModel;
    u32 localGroup;
  };
  std::vector< SNode > m_nodes;
  std::vector< u32 > m_bitmaps;
  Box m_bounds;
  u32 m_bits;
  size_t m_words;
  std::vector< u32 > m_modelFlags;
  std::vector< SGroup > m_groups;
  std::vector< std::vector< u16 > > m_surfaceGroups;

  CMreaSpatialIndex(std::span< const u8 > octree, std::span< const u32 > modelFlags);
  unsigned AtPoint(u16 node, const Box& bounds, const Point& point, u32 first, u32 second) const;

public:
  // Pass the original MREA visor flags and geometry transformed into the same area space.
  static CMreaSpatialIndex ReadPrime(std::span< const u8 > octree,
                                     std::span< const u32 > modelFlags);
  static CMreaSpatialIndex ReadEchoes(std::span< const u8 > octree,
                                      std::span< const u32 > modelFlags,
                                      std::span< const SMreaGroupTables > tables,
                                      std::span< const u8 > groupBounds);
  u32 RenderGroup(SMreaSurface surface) const;
  bool HasSurfaceGroups() const { return !m_surfaceGroups.empty(); }
  bool SupportsJoin(SMreaSurface first, SMreaSurface second, const Point& edgeMidpoint) const;
};
} // namespace retro
