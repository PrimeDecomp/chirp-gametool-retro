#include "retro/MreaSpatialIndex.hpp"

#include <algorithm>
#include <bit>
#include <cmath>
#include <numeric>
#include <stdexcept>

namespace retro {
namespace {
using Box = chirp::math::ChirpAabb;
using Point = chirp::math::ChirpVector3;

void Check(bool valid, const char* message) {
  if (!valid)
    throw std::runtime_error(message);
}

class CSection {
  std::span< const u8 > m_bytes;

public:
  explicit CSection(std::span< const u8 > bytes) : m_bytes(bytes) {}
  auto Take(size_t size) {
    Check(size <= m_bytes.size(), "truncated MREA spatial section");
    auto part = m_bytes.first(size);
    m_bytes = m_bytes.subspan(size);
    return part;
  }
  size_t Remaining() const { return m_bytes.size(); }
  u16 Short() {
    auto v = Take(2);
    return u16(u16(v[0]) << 8 | v[1]);
  }
  u32 Word() {
    auto hi = Short();
    return u32(hi) << 16 | Short();
  }
  Box Bounds() {
    Point lo, hi;
    for (auto* point : {&lo, &hi})
      for (unsigned axis = 0; axis < 3; ++axis) {
        float v = std::bit_cast< float >(Word());
        Check(std::isfinite(v), "invalid MREA spatial bounds");
        (*point)[axis] = v;
      }
    for (unsigned axis = 0; axis < 3; ++axis)
      Check(lo[axis] <= hi[axis], "inverted MREA spatial bounds");
    return {lo, hi};
  }
};

bool Contains(const Box& box, const Point& point) {
  for (unsigned axis = 0; axis < 3; ++axis)
    if (double(point[axis]) < double(box.GetMinimum()[axis]) - kSurfaceJoinTolerance ||
        double(point[axis]) > double(box.GetMaximum()[axis]) + kSurfaceJoinTolerance)
      return false;
  return true;
}
unsigned ChildCount(u16 axes) { return axes ? 1u << std::popcount(axes) : 0; }
} // namespace

CMreaSpatialIndex::CMreaSpatialIndex(std::span< const u8 > octree, std::span< const u32 > flags)
: m_modelFlags(flags.begin(), flags.end()) {
  CSection in(octree);
  auto magic = in.Take(4);
  Check(std::equal(magic.begin(), magic.end(), "AROT") && in.Word() == 1,
        "expected an AROT v1 section");
  u32 bitmapCount = in.Word();
  m_bits = in.Word();
  u32 count = in.Word();
  Check(count && count <= 65536 && bitmapCount && bitmapCount <= 65536,
        "invalid AROT node or bitmap count");
  m_bounds = in.Bounds();
  in.Take(20);
  m_words = (u64(m_bits) + 31) / 32;
  Check(u64(m_words) * bitmapCount <= in.Remaining() / 4, "truncated AROT bitmaps");
  m_bitmaps.resize(m_words * bitmapCount);
  for (auto& word : m_bitmaps)
    word = in.Word();
  std::vector< u32 > offsets(count);
  for (auto& offset : offsets)
    offset = in.Word();
  auto nodes = in.Take(in.Remaining());
  m_nodes.resize(count);
  for (size_t i = 0; i < count; ++i) {
    Check(offsets[i] <= nodes.size(), "AROT node offset outside section");
    CSection reader(nodes.subspan(offsets[i]));
    auto& node = m_nodes[i];
    node.bitmap = reader.Short();
    node.axes = reader.Short();
    Check(node.bitmap < bitmapCount && node.axes <= 7, "invalid AROT node header");
    for (unsigned j = 0; j < ChildCount(node.axes); ++j) {
      node.children[j] = reader.Short();
      Check(node.children[j] < count, "invalid AROT child");
    }
  }
  // Validate the tree once so a spatial query only visits the relevant branches.
  std::vector< bool > visited(count);
  auto visit = [&](auto& self, u16 i, unsigned depth) -> void {
    Check(!visited[i] && depth <= 64, "invalid AROT hierarchy");
    visited[i] = true;
    auto& node = m_nodes[i];
    for (unsigned j = 0; j < ChildCount(node.axes); ++j)
      self(self, node.children[j], depth + 1);
  };
  visit(visit, 0, 0);
}

CMreaSpatialIndex CMreaSpatialIndex::ReadPrime(std::span< const u8 > octree,
                                               std::span< const u32 > flags) {
  CMreaSpatialIndex index(octree, flags);
  Check(index.m_bits == flags.size(), "Prime AROT bitmap does not match the world model count");
  return index;
}

CMreaSpatialIndex CMreaSpatialIndex::ReadEchoes(std::span< const u8 > octree,
                                                std::span< const u32 > flags,
                                                std::span< const SMreaGroupTables > tables,
                                                std::span< const u8 > bounds) {
  CMreaSpatialIndex index(octree, flags);
  Check(tables.size() == flags.size(), "missing Echoes world model group tables");
  CSection boxes(bounds);
  u32 count = boxes.Word();
  Check(u64(count) == u64(index.m_bits) + 1 && count <= boxes.Remaining() / 32,
        "Echoes AABB group count does not match AROT");
  boxes.Take(32); // Root covering every group.
  for (u32 i = 1; i < count; ++i) {
    auto box = boxes.Bounds();
    u32 world = boxes.Short(), local = boxes.Short();
    boxes.Take(4); // Child and next-sibling indices.
    Check(world < flags.size(), "invalid world model in Echoes group bounds");
    index.m_groups.push_back({box, world, local});
  }
  for (size_t model = 0; model < tables.size(); ++model) {
    CSection ids(tables[model].ids), lookup(tables[model].lookup);
    auto surfaceCount = ids.Short(), groupCount = lookup.Short();
    std::vector< u16 > ends(groupCount);
    for (auto& end : ends)
      end = lookup.Short();
    auto& areaGroups = index.m_surfaceGroups.emplace_back(surfaceCount);
    for (auto& group : areaGroups) {
      auto local = ids.Short();
      group = ids.Short();
      Check(group < index.m_groups.size() && local < groupCount &&
                index.m_groups[group].worldModel == model &&
                index.m_groups[group].localGroup == local,
            "Echoes surface group disagrees with its bounds entry");
    }
    size_t begin = 0;
    std::vector< bool > seen(surfaceCount);
    for (size_t local = 0; local < ends.size(); ++local) {
      auto end = ends[local];
      Check(begin <= end && end <= surfaceCount, "invalid Echoes surface lookup range");
      for (; begin < end; ++begin) {
        auto surface = lookup.Short();
        Check(surface < surfaceCount && !seen[surface] &&
                  index.m_groups[areaGroups[surface]].localGroup == local,
              "Echoes surface lookup disagrees with group IDs");
        seen[surface] = true;
      }
    }
    Check(begin == surfaceCount, "incomplete Echoes surface lookup");
  }
  return index;
}

u32 CMreaSpatialIndex::RenderGroup(SMreaSurface surface) const {
  Check(surface.worldModel < m_modelFlags.size(), "world model outside MREA spatial index");
  return HasSurfaceGroups() ? m_surfaceGroups.at(surface.worldModel).at(surface.surface)
                            : surface.worldModel;
}

unsigned CMreaSpatialIndex::AtPoint(u16 i, const Box& box, const Point& point, u32 a, u32 b) const {
  const auto& node = m_nodes[i];
  const auto bit = [&](u32 group) {
    return (m_bitmaps[node.bitmap * m_words + group / 32] >> (group % 32)) & 1;
  };
  unsigned present = bit(a) | bit(b) << 1;
  if (!node.axes || !present)
    return present;
  unsigned hits = 0;
  for (unsigned child = 0; child < ChildCount(node.axes); ++child) {
    Box region = box;
    unsigned bitIndex = 0;
    for (unsigned axis = 0; axis < 3; ++axis) {
      if (!(node.axes & (1u << axis)))
        continue;
      float mid = std::midpoint(box.GetMinimum()[axis], box.GetMaximum()[axis]);
      if (child & (1u << bitIndex))
        region.GetMinimum()[axis] = mid;
      else
        region.GetMaximum()[axis] = mid;
      ++bitIndex;
    }
    if (Contains(region, point))
      hits |= AtPoint(node.children[child], region, point, a, b);
    if (hits == 3)
      break;
  }
  return hits;
}

bool CMreaSpatialIndex::SupportsJoin(SMreaSurface first, SMreaSurface second,
                                     const Point& point) const {
  auto a = RenderGroup(first), b = RenderGroup(second);
  if (m_modelFlags[first.worldModel] != m_modelFlags[second.worldModel])
    return false;
  if (a == b)
    return true;
  if (HasSurfaceGroups() &&
      (!Contains(m_groups[a].bounds, point) || !Contains(m_groups[b].bounds, point)))
    return false;
  return Contains(m_bounds, point) && AtPoint(0, m_bounds, point, a, b) == 3;
}
} // namespace retro
