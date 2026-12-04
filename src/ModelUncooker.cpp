#include "retro/ModelUncooker.hpp"
#include "Sections.hpp"
#include "retro/PakFactory.hpp"

#include <bit>
#include <cmath>
#include <map>
#include <numeric>

namespace retro {
namespace {
using Attr = gx::VtxAttribute;
using Descriptor = gx::VtxAttributeType;
using Meshes = std::vector< std::unique_ptr< binary::ChirpMesh > >;
constexpr chirp::FourCC kGeometry("CGEO"), kAttributes("CVAT"), kSkin("CSKN"), kUserdata("CUSR");

class CComponents {
  std::vector< size_t > m_parent;

public:
  explicit CComponents(size_t size) : m_parent(size) {
    std::iota(m_parent.begin(), m_parent.end(), 0);
  }
  size_t Find(size_t item) {
    while (item != m_parent[item]) {
      m_parent[item] = m_parent[m_parent[item]];
      item = m_parent[item];
    }
    return item;
  }
  void Join(size_t a, size_t b) {
    a = Find(a);
    b = Find(b);
    m_parent[std::max(a, b)] = std::min(a, b);
  }
};

Attr UV(unsigned slot) { return Attr(unsigned(Attr::TexCoord0) + slot); }
u8 Channels(const binary::ChirpMesh& mesh) {
  u8 result = 0;
  for (unsigned slot = 0; slot < 8; ++slot)
    if (mesh.IsVertexAttributeEnabled(UV(slot)))
      result |= 1u << slot;
  return result;
}

void ResolveLightmaps(SCookedModel& source, Meshes& meshes, binary::ChirpBinaryVat& vat) {
  Require(source.lightmapFractionalBits <= 31, "invalid packed lightmap precision");
  std::array< std::map< u16, u16 >, 8 > remap;
  std::array< size_t, 8 > originalCounts{};
  for (unsigned slot = 0; slot < 8; ++slot)
    if (vat.GetAttributes().contains(UV(slot)))
      originalCounts[slot] = vat.GetVertexAttribute(UV(slot))->GetData().size();
  for (size_t i = 0; i < meshes.size(); ++i) {
    auto& mesh = *meshes[i];
    const auto& info = source.surfaces[i];
    const u8 channels = Channels(mesh);
    Require((info.lightmapChannels & ~channels) == 0 &&
                (info.packedChannels & ~info.lightmapChannels) == 0,
            "lightmap binding does not match the surface layout");
    for (unsigned slot = 0; slot < 8; ++slot) {
      if (!(channels & (1u << slot)))
        continue;
      if (!(info.packedChannels & (1u << slot))) {
        for (const auto& primitive : mesh.GetPrimitives())
          for (const auto& triangle : primitive)
            for (const auto& corner : triangle)
              Require(corner.at(UV(slot)) < originalCounts[slot], "UV index outside vertex array");
        continue;
      }
      const auto attr = UV(slot);
      auto* uv = vat.GetAttributes().contains(attr)
                     ? vat.GetVertexAttribute(attr)
                     : vat.CreateVertexAttribute(attr, gx::VtxComponentSize::TexCoordSt,
                                                 gx::VtxComponentType::Float);
      Require(uv && uv->GetComponentSize() == gx::VtxComponentSize::TexCoordSt,
              "expected two-component lightmap UVs");
      if (uv->GetComponentType() != gx::VtxComponentType::Float) {
        auto original = std::move(uv->GetData());
        *uv = binary::ChirpVertexAttribute(attr, gx::VtxComponentSize::TexCoordSt,
                                           gx::VtxComponentType::Float);
        uv->GetData() = std::move(original);
      }
      auto& data = uv->GetData();
      for (auto& primitive : mesh.GetPrimitives())
        for (auto& triangle : primitive)
          for (auto& corner : triangle) {
            auto& index = corner.at(attr);
            auto [it, inserted] = remap[slot].try_emplace(index);
            if (inserted) {
              const auto& xy = source.packedLightmapUVs.at(index);
              Require(data.size() <= UINT16_MAX,
                      "packed lightmap exceeds the CHIRP UV index range");
              it->second = u16(data.size());
              data.emplace_back(std::ldexp(float(xy[0]), -int(source.lightmapFractionalBits)),
                                std::ldexp(float(xy[1]), -int(source.lightmapFractionalBits)), 0,
                                0);
            }
            index = it->second;
            if (index > UINT8_MAX && mesh.GetVertexAttributeType(attr) == Descriptor::Index8)
              mesh.GetEnabledAttributes().at(attr) = Descriptor::Index16;
          }
    }
  }
}

// Bound the entire cluster so a chain of individually close points cannot bridge a gap.
using XYZ = std::array< double, 3 >;
struct SPositionCluster {
  XYZ low, high;
  size_t key;
  bool Include(const XYZ& p) {
    XYZ lo, hi;
    double diagonalSquared = 0;
    for (unsigned c = 0; c < 3; ++c) {
      lo[c] = std::min(low[c], p[c]);
      hi[c] = std::max(high[c], p[c]);
      const double width = hi[c] - lo[c];
      diagonalSquared += width * width;
    }
    if (diagonalSquared > kSurfaceJoinTolerance * kSurfaceJoinTolerance)
      return false;
    low = lo;
    high = hi;
    return true;
  }
};

// Bind positions share a key only when their skin influences also agree.
std::vector< size_t > PositionKeys(binary::ChirpVertexAttribute& positions,
                                   binary::ChirpBinarySkin* skin, bool rigid) {
  auto& data = positions.GetData();
  std::vector< size_t > keys(data.size());
  std::iota(keys.begin(), keys.end(), 0);
  if (!skin && !rigid)
    return keys;
  using Influence = std::pair< u16, u32 >;
  using Grid = std::map< XYZ, std::vector< SPositionCluster > >;
  std::map< std::vector< Influence >, Grid > grids;
  std::map< std::pair< XYZ, std::vector< Influence > >, size_t > exact;
  for (size_t i = 0; i < data.size(); ++i) {
    XYZ point, cell;
    std::vector< Influence > influences;
    for (unsigned c = 0; c < 3; ++c) {
      float value = data[i][c];
      Require(std::isfinite(value), "nonfinite model position");
      point[c] = value;
      cell[c] = std::floor(point[c] / kSurfaceJoinTolerance);
    }
    if (skin) {
      auto* binding = skin->GetBinding(i);
      if (!binding || !binding->GetBindingCount())
        continue;
      for (size_t j = 0; j < binding->GetBindingCount(); ++j)
        influences.emplace_back(binding->GetIndices()[j],
                                std::bit_cast< u32 >(binding->GetWeights()[j]));
      std::ranges::sort(influences);
    }
    auto [known, inserted] = exact.try_emplace({point, influences}, i);
    if (inserted) {
      auto& grid = grids[influences];
      bool matched = false;
      for (int x = -1; x <= 1 && !matched; ++x)
        for (int y = -1; y <= 1 && !matched; ++y)
          for (int z = -1; z <= 1 && !matched; ++z) {
            auto it = grid.find({cell[0] + x, cell[1] + y, cell[2] + z});
            if (it == grid.end())
              continue;
            for (auto& cluster : it->second) {
              if (cluster.Include(point)) {
                known->second = cluster.key;
                matched = true;
                break;
              }
            }
          }
      if (!matched)
        grid[cell].push_back({point, point, i});
    }
    keys[i] = known->second;
  }
  return keys;
}

bool Compatible(const SCookedModel& model, size_t a, size_t b, Meshes& meshes) {
  auto& first = model.surfaces[a];
  auto& second = model.surfaces[b];
  if (first.drawSpace != second.drawSpace)
    return false;
  if (first.materialIndex != second.materialIndex) {
    if (first.materialIndex >= model.baseMaterials.size() ||
        second.materialIndex >= model.baseMaterials.size())
      return false;
    const auto& base = model.baseMaterials[first.materialIndex];
    if (base.empty() || base != model.baseMaterials[second.materialIndex])
      return false;
  }
  // CGEO has one vertex descriptor per mesh. Independent corner indices preserve UV/normal seams.
  const auto& left = meshes[a]->GetEnabledAttributes();
  const auto& right = meshes[b]->GetEnabledAttributes();
  if (left.size() != right.size())
    return false;
  for (const auto& [attr, type] : left) {
    auto it = right.find(attr);
    if (it == right.end())
      return false;
    if (attr < Attr::Position && !first.drawSpace)
      return false;
    if (it->second != type && !((it->second == Descriptor::Index16 && type == Descriptor::Index8) ||
                                (it->second == Descriptor::Index8 && type == Descriptor::Index16)))
      return false;
  }
  return true;
}

using Endpoint = std::pair< size_t, u16 >;
struct SHalfEdge {
  size_t surface;
  Endpoint from, to, opposite;
  u16 fromIndex, toIndex;
  const binary::ChirpBinaryVertex *fromCorner, *toCorner;
};
bool SpatiallyCompatible(const SCookedModel& model, const SHalfEdge& a, const SHalfEdge& b,
                         binary::ChirpBinaryVat& vat, Meshes& meshes) {
  const auto& first = model.surfaces[a.surface].mrea;
  const auto& second = model.surfaces[b.surface].mrea;
  if (!first || !second)
    return first.has_value() == second.has_value();
  if (!model.spatialIndex)
    return first->worldModel == second->worldModel;
  const auto& index = *model.spatialIndex;
  if (index.RenderGroup(*first) == index.RenderGroup(*second))
    return true;
  // Cross a cooked model/group boundary only for static geometry in a common coordinate space.
  if (!model.rigid || model.binary.HasSectionType(kSkin))
    return false;
  const auto lightmaps = model.surfaces[a.surface].lightmapChannels;
  if (lightmaps != model.surfaces[b.surface].lightmapChannels)
    return false;
  for (const auto& [attr, type] : meshes[a.surface]->GetEnabledAttributes()) {
    if (attr < Attr::Position)
      return false;
    const bool uv = attr >= Attr::TexCoord0 && attr <= Attr::TexCoord7;
    if (!uv && attr != Attr::Normal)
      continue;
    if (uv && (lightmaps & (1u << (unsigned(attr) - unsigned(Attr::TexCoord0)))))
      continue;
    auto* array = vat.GetVertexAttribute(attr);
    Require(array, "missing MREA vertex array");
    auto agrees = [&](const auto& left, const auto& right) {
      const auto& p = array->GetData().at(left.at(attr));
      const auto& q = array->GetData().at(right.at(attr));
      for (unsigned c = 0; c < (uv ? 2 : 3); ++c)
        if (p[c] != q[c])
          return false;
      return true;
    };
    if (!agrees(*a.fromCorner, *b.toCorner) || !agrees(*a.toCorner, *b.fromCorner))
      return false;
  }
  auto& positions = vat.GetVertexAttribute(Attr::Position)->GetData();
  math::ChirpVector3 midpoint;
  for (unsigned i = 0; i < 3; ++i)
    midpoint[i] = std::midpoint(positions[a.fromIndex][i], positions[a.toIndex][i]);
  return index.SupportsJoin(*first, *second, midpoint);
}

struct SEdgeUses {
  SHalfEdge first{}, second{};
  size_t count = 0;
};

void FindJoins(const SCookedModel& model, Meshes& meshes, binary::ChirpBinaryVat& vat,
               const std::vector< size_t >& keys, CComponents& groups,
               std::vector< std::array< size_t, 3 > >& welds) {
  std::vector< size_t > counts;
  for (const auto& mesh : meshes)
    counts.push_back(mesh->GetPrimitives().size());
  std::map< std::tuple< std::optional< u32 >, Endpoint, Endpoint >, SEdgeUses > edges;
  for (size_t i = 0; i < meshes.size(); ++i) {
    auto& mesh = *meshes[i];
    for (auto& primitive : mesh.GetPrimitives())
      for (auto& tri : primitive) {
        std::array< Endpoint, 3 > endpoints;
        for (unsigned j = 0; j < 3; ++j) {
          const auto& v = tri[j];
          auto matrix = v.find(Attr::PositionMatrixIndex);
          endpoints[j] = {keys.at(v.at(Attr::Position)),
                          matrix == v.end() ? u16(0) : matrix->second};
        }
        if (endpoints[0] == endpoints[1] || endpoints[1] == endpoints[2] ||
            endpoints[0] == endpoints[2])
          continue;
        for (unsigned j = 0; j < 3; ++j) {
          unsigned k = (j + 1) % 3;
          auto [low, high] = std::minmax(endpoints[j], endpoints[k]);
          auto& use = edges[{model.surfaces[i].drawSpace, low, high}];
          SHalfEdge edge{i,
                         endpoints[j],
                         endpoints[k],
                         endpoints[(j + 2) % 3],
                         tri[j].at(Attr::Position),
                         tri[k].at(Attr::Position),
                         &tri[j],
                         &tri[k]};
          if (use.count == 0)
            use.first = edge;
          if (use.count == 1)
            use.second = edge;
          ++use.count;
        }
      }
  }
  for (const auto& [key, use] : edges) {
    const auto& a = use.first;
    const auto& b = use.second;
    if (use.count != 2 || a.surface == b.surface || a.from != b.to || a.to != b.from ||
        a.opposite == b.opposite || !Compatible(model, a.surface, b.surface, meshes) ||
        !SpatiallyCompatible(model, a, b, vat, meshes))
      continue;
    auto left = groups.Find(a.surface), right = groups.Find(b.surface);
    if (left != right) {
      if (counts[left] + counts[right] > UINT16_MAX)
        continue;
      groups.Join(left, right);
      counts[groups.Find(left)] = counts[left] + counts[right];
    }
    welds.push_back({a.surface, a.fromIndex, b.toIndex});
    welds.push_back({a.surface, a.toIndex, b.fromIndex});
  }
}

chirp::ChirpKeyValue& Field(chirp::ChirpKeyValue& parent, const std::string& name) {
  if (!parent.IsTuple()) {
    Require(parent.GetType() == chirp::ChirpKeyValueType::Null, "conflicting model userdata");
    parent.Set(std::make_shared< chirp::ChirpKeyValueTuple >());
  }
  return parent.Get< chirp::SharedChirpKeyValueTuple >()
      .value()
      ->try_emplace(name, name)
      .first->second;
}
void ExtendBounds(math::ChirpAabb& bounds, const math::ChirpAabb& other) {
  for (unsigned c = 0; c < 3; ++c) {
    bounds.GetMinimum()[c] = std::min(bounds.GetMinimum()[c], other.GetMinimum()[c]);
    bounds.GetMaximum()[c] = std::max(bounds.GetMaximum()[c], other.GetMaximum()[c]);
  }
}
} // namespace

binary::ChirpBinary UncookModel(SCookedModel model) {
  auto* geo = model.binary.GetSection< binary::ChirpBinaryGeo >(kGeometry);
  auto* vat = model.binary.GetSection< binary::ChirpBinaryVat >(kAttributes);
  Require(geo && vat, "model uncooker requires CGEO and CVAT");
  auto& meshes = geo->GetMeshes();
  Require(meshes.size() == model.surfaces.size(), "expected metadata for each cooked surface");
  if (meshes.empty())
    return std::move(model.binary);
  auto* positions = vat->GetVertexAttribute(Attr::Position);
  Require(positions, "model uncooker requires indexed positions");
  ResolveLightmaps(model, meshes, *vat);
  auto* skin = model.binary.HasSectionType(kSkin)
                   ? model.binary.GetSection< binary::ChirpBinarySkin >(kSkin)
                   : nullptr;
  auto keys = PositionKeys(*positions, skin, model.rigid);
  CComponents groups(meshes.size());
  std::vector< std::array< size_t, 3 > > joins;
  for (const auto& surface : model.surfaces) {
    if (model.spatialIndex) {
      Require(surface.mrea.has_value(), "missing world model source in MREA geometry");
      model.spatialIndex->RenderGroup(*surface.mrea);
    }
  }
  FindJoins(model, meshes, *vat, keys, groups, joins);
  // One position ID can occur in several unrelated draw spaces.
  std::map< std::pair< size_t, size_t >, size_t > aliases;
  auto positionRoot = [&](size_t group, size_t index) {
    while (aliases.contains({group, index}))
      index = aliases.at({group, index});
    return index;
  };
  for (auto [surface, a, b] : joins) {
    size_t group = groups.Find(surface);
    a = positionRoot(group, a);
    b = positionRoot(group, b);
    if (a != b)
      aliases[{group, std::max(a, b)}] = std::min(a, b);
  }
  auto* section = model.binary.HasSectionType(kUserdata)
                      ? model.binary.GetSection< binary::ChirpBinaryUserdata >(kUserdata)
                      : model.binary.CreateSection< binary::ChirpBinaryUserdata >(kUserdata);
  auto& retro = Field(section->GetUserDataRoot(), "retro");
  Require(!retro.HasMember("surfaceRanges"), "model already contains restored surface ranges");
  auto& ranges = Field(retro, "surfaceRanges");
  Meshes restored;
  std::vector< size_t > destinations(meshes.size());
  for (size_t i = 0; i < meshes.size(); ++i) {
    const auto group = groups.Find(i);
    auto& mesh = *meshes[i];
    const auto& info = model.surfaces[i];
    auto& prims = mesh.GetPrimitives();
    for (auto& primitive : prims)
      for (auto& tri : primitive)
        for (auto& v : tri) {
          auto& index = v.at(Attr::Position);
          index = u16(positionRoot(group, index));
        }
    size_t first = 0;
    auto count = prims.size();
    if (i == group) {
      destinations[group] = restored.size();
      restored.push_back(std::move(meshes[i]));
    } else {
      auto& destination = *restored[destinations[group]];
      for (auto [attr, type] : mesh.GetEnabledAttributes())
        if (type == Descriptor::Index16)
          destination.GetEnabledAttributes().at(attr) = type;
      auto& joined = destination.GetPrimitives();
      first = joined.size();
      Require(first + count <= UINT16_MAX, "restored mesh exceeds CGEO primitive count");
      joined.insert(joined.end(), std::make_move_iterator(prims.begin()),
                    std::make_move_iterator(prims.end()));
      ExtendBounds(destination.GetAabb(), mesh.GetAabb());
    }
    Require(i < UINT16_MAX, "too many source surfaces for CUSR");
    auto& record = Field(ranges, std::to_string(i));
    Field(record, "mesh").Set(s64(destinations[group]));
    Field(record, "firstPrimitive").Set(s64(first));
    Field(record, "primitiveCount").Set(s64(count));
    if (info.mrea) {
      Field(record, "worldModel").Set(s64(info.mrea->worldModel));
      Field(record, "worldSurface").Set(s64(info.mrea->surface));
      if (model.spatialIndex && model.spatialIndex->HasSurfaceGroups())
        Field(record, "surfaceGroup").Set(s64(model.spatialIndex->RenderGroup(*info.mrea)));
    }
    Field(record, "materialIndex").Set(s64(info.materialIndex));
    Field(record, "lightmapChannels").Set(s64(info.lightmapChannels));
  }
  meshes = std::move(restored);
  return std::move(model.binary);
}

void CResourceDecoders::RegisterModel(chirp::FourCC type, ModelDecoder decode) {
  Require(bool(decode), "missing native model decoder");
  Register(type, [decode = std::move(decode)](const SObjectTag& tag, std::span< const u8 > bytes,
                                              const CVParamTransfer& params) {
    return std::make_shared< binary::ChirpBinary >(UncookModel(decode(tag, bytes, params)));
  });
}
} // namespace retro
