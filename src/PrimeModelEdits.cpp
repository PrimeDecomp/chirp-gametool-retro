#include "PrimeModelMaterials.hpp"

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <limits>
#include <map>
#include <set>
#include <span>
#include <tuple>

namespace retro {
namespace {
using Attr = gx::VtxAttribute;
using Mode = gx::VtxAttributeType;
using Vector = std::array< float, 3 >;
const Section& Need(const Document& doc, std::string_view name) {
  auto* sec = doc.FindSection(std::string(name));
  Require(sec, "missing model section " + std::string(name));
  return *sec;
}
using Properties = std::map< std::string, const Value* >;
Properties Metadata(const Document& doc) {
  Properties fields;
  auto field = [&](const std::string& key, const Value& value) {
    Require(fields.emplace(key, &value).second, "duplicate Retro model property");
  };
  for (auto& block : doc.mUserData)
    if (block.mNamespaceName == "retro")
      for (auto& item : block.mFields)
        field(item.mName, item.mValue);
  if (auto* section = doc.FindSection("userdata"))
    for (auto& row : section->mRows)
      if (AsString(row.mFields.at(0)) == "retro")
        for (auto& entry : AsTuple(row.mFields.at(1))) {
          auto& p = AsTuple(entry);
          field(AsString(p.at(0)), p.at(1));
        }
  return fields;
}
size_t Index(std::string_view s) {
  size_t n = 0;
  auto [end, err] = std::from_chars(s.data(), s.data() + s.size(), n);
  Require(err == std::errc{} && end == s.data() + s.size(),
          "expected decimal material slot or row index");
  return n;
}
Tuple Paths(const Value& v) {
  const auto& input = AsTuple(v);
  if (input.empty() || std::holds_alternative< std::string >(input.front().mData))
    return input;
  Tuple paths(input.size());
  for (auto& item : input) {
    auto& pair = AsTuple(item);
    auto i = Index(AsString(pair.at(0)));
    Require(i < paths.size() && std::holds_alternative< std::nullptr_t >(paths[i].mData),
            "invalid material set index");
    paths[i] = pair.at(1);
  }
  return paths;
}
Vector V3(const Value& value) {
  auto& t = AsTuple(value);
  Require(t.size() == 2 || t.size() == 3, "expected XYZ vector");
  return {AsFloat(t[0]), AsFloat(t[1]), t.size() == 3 ? AsFloat(t[2]) : 0.f};
}
Value XYZ(Vector p) { return MakeTuple(p[0], p[1], p[2]); }
struct Bounds {
  Vector low{}, high{};
  bool valid = false;
  void Add(Vector p) {
    for (size_t i = 0; i < 3; ++i) {
      Require(std::isfinite(p[i]), "nonfinite position");
      low[i] = valid ? std::min(low[i], p[i]) : p[i];
      high[i] = valid ? std::max(high[i], p[i]) : p[i];
    }
    valid = true;
  }
};
struct Attribute {
  const Tuple* values;
};
using Attributes = std::map< Attr, Attribute >;
int Fixed(float v, unsigned fraction, int low, int high) {
  Require(std::isfinite(v), "nonfinite fixed-point vertex component");
  auto scaled = std::round(std::ldexp(double(v), fraction));
  Require(scaled >= low && scaled <= high,
          "vertex component exceeds the native GX fixed-point range");
  return int(scaled);
}
using Key = std::array< float, 4 >;
// Color0 and Color1 address one native array. The eight UV channels likewise
// share a float table, except for packed lightmap TexCoord0 on selected materials.
class SharedArray {
  std::map< Key, size_t > indices;
  unsigned width;
  bool integer;
  Key key(const Value& src) const {
    auto& components = AsTuple(src);
    Require(components.size() <= width && components.size() + 1 >= width,
            "invalid color or UV width");
    Key k{};
    if (width == 4)
      k[3] = 255;
    for (size_t i = 0; i < components.size(); ++i) {
      float n = AsFloat(components[i]);
      Require(std::isfinite(n), "nonfinite color or UV");
      if (width == 4)
        Require(n >= 0 && n <= 255 && std::trunc(n) == n, "invalid RGBA8 component");
      k[i] = width == 2 && integer ? float(Fixed(n, 15, 0, 65535)) : n;
    }
    return k;
  }
  size_t append(const Key& k) {
    Tuple row;
    for (size_t i = 0; i < width; ++i)
      row.push_back(integer ? MakeValue(s32(k[i])) : MakeValue(k[i]));
    size_t index = values.size();
    values.push_back(MakeValue(std::move(row)));
    indices.try_emplace(k, index);
    return index;
  }

public:
  Tuple values;
  SharedArray(unsigned w, bool ints) : width(w), integer(ints) {}
  void seed(const Tuple& source) {
    for (auto& v : source)
      append(key(v));
  }
  size_t map(size_t original, const Value& value) {
    auto k = key(value);
    if (original < values.size()) {
      const auto& current = AsTuple(values[original]);
      bool same = true;
      for (size_t i = 0; i < width; ++i)
        same &= AsFloat(current[i]) == k[i];
      if (same)
        return original;
    }
    auto found = indices.find(k);
    return found == indices.end() ? append(k) : found->second;
  }
};
using DrawKey = std::pair< size_t, size_t >;
std::map< DrawKey, size_t > MaterialOverrides(const Properties& fields, const Section& meshes) {
  std::map< DrawKey, size_t > result;
  auto it = fields.find("surfaceRanges");
  if (it == fields.end())
    return result;
  for (auto& entry : AsTuple(*it->second)) {
    auto& p = AsTuple(entry);
    std::map< std::string, size_t > range;
    for (auto& member : AsTuple(p.at(1))) {
      auto& f = AsTuple(member);
      auto& k = AsString(f.at(0));
      if (k == "mesh" || k == "firstPrimitive" || k == "primitiveCount" || k == "materialIndex") {
        auto n = AsInteger(f.at(1));
        Require(n >= 0 && range.emplace(k, n).second, "invalid surface range");
      }
    }
    auto mesh = range.at("mesh"), first = range.at("firstPrimitive"),
         count = range.at("primitiveCount");
    auto size = AsTuple(meshes.mRows.at(mesh).mFields.at(5)).size();
    Require(first <= size && count <= size - first, "surface range exceeds mesh");
    for (size_t i = 0; i < count; ++i)
      Require(result.emplace(DrawKey{mesh, first + i}, range.at("materialIndex")).second,
              "overlapping surface ranges");
  }
  return result;
}
struct Geometry {
  bool fixedNormals;
  Attributes attributes;
  Tuple positions, normals;
  std::vector< size_t > normalIndices;
  Bounds bounds;
  SharedArray colors{4, true}, uvs{2, false}, packed{2, true};
  Geometry(const Document& model, u32 flags, const std::vector< PrimeSlot >& slots)
  : fixedNormals((flags & 2) != 0) {
    for (auto& row : Need(model, "vertex_attributes").mRows) {
      auto attr = AsEnum< Attr >(row.mFields.at(0), "VtxAttribute");
      auto& values = AsTuple(row.mFields.at(4));
      Require(attributes.emplace(attr, Attribute{&values}).second, "duplicate model attribute");
      if (attr == Attr::Position)
        for (auto& v : values) {
          auto p = V3(v);
          bounds.Add(p);
          positions.push_back(XYZ(p));
        }
      if (attr == Attr::Normal)
        ReadNormals(values);
    }
    Require(attributes.contains(Attr::Position), "CMDL requires a position table");
    if (auto* skin = model.FindSection("skin"); skin && !skin->mRows.empty()) {
      auto& weights = AsTuple(skin->mRows.at(0).mFields.at(0));
      Require(weights.empty() || weights.size() == positions.size(),
              "skin weights must follow the position table");
    }
    for (auto a : {Attr::Color0, Attr::Color1})
      if (attributes.contains(a)) {
        colors.seed(*attributes.at(a).values);
        break;
      }
    bool packed0 = std::ranges::any_of(slots, [](auto& s) { return s.packedUv; });
    bool float0 =
        std::ranges::any_of(slots, [](auto& s) { return !s.packedUv && (s.descriptor & 0x300); });
    if (packed0)
      Require(flags & 4, "packed UV material requires the model packed UV flag");

    for (unsigned i = (!packed0 || float0) ? 0 : 1; i < 8; ++i) {
      auto a = Attr(unsigned(Attr::TexCoord0) + i);
      if (attributes.contains(a)) {
        uvs.seed(*attributes.at(a).values);
        break;
      }
    }
  }
  void ReadNormals(const Tuple& values) {
    struct PackedNormal {
      size_t index;
      bool hasGridValue;
    };
    std::map< std::array< s16, 3 >, PackedNormal > packed;
    for (const auto& value : values) {
      const auto n = V3(value);
      if (!fixedNormals) {
        normals.push_back(XYZ(n));
        continue;
      }
      // Distinct authored normals can map to the same native S16.14 entry.
      // Preserve slots explicitly authored on the fixed grid, including duplicates.
      std::array< s16, 3 > key{};
      bool onGrid = true;
      for (size_t i = 0; i < 3; ++i) {
        const float scaled = std::ldexp(n[i], 14);
        const float truncated = std::trunc(scaled);
        Require(truncated >= INT16_MIN && truncated <= INT16_MAX,
                "normal exceeds the native GX fixed-point range");
        key[i] = static_cast< s16 >(truncated);
        onGrid &= scaled == truncated;
      }
      const auto index = normals.size();
      const auto [it, inserted] = packed.try_emplace(key, PackedNormal{index, false});
      if (inserted || (onGrid && it->second.hasGridValue)) {
        normalIndices.push_back(index);
        normals.push_back(MakeTuple(int(key[0]), int(key[1]), int(key[2])));
      } else {
        normalIndices.push_back(it->second.index);
      }
      it->second.hasGridValue |= onGrid;
    }
  }
  size_t corner(Attr a, s64 index, bool shortUv) {
    Require(index >= 0, "negative vertex index");
    if (a < Attr::Position) {
      Require(index <= 255, "matrix selector exceeds one byte");
      return index;
    }
    const auto& values = *attributes.at(a).values;
    Require(size_t(index) < values.size(), "vertex index exceeds authored array");
    if (a == Attr::Normal && fixedNormals)
      return normalIndices[index];
    if (a == Attr::Position || a == Attr::Normal)
      return index;
    auto& table = a == Attr::Color0 || a == Attr::Color1 ? colors
                  : a == Attr::TexCoord0 && shortUv      ? packed
                                                         : uvs;
    return table.map(index, values[index]);
  }
};
struct VertexField {
  Attr attr;
  size_t source;
  unsigned max;
};
std::vector< VertexField > Descriptor(const Tuple& authored, u32 vat) {
  std::map< Attr, size_t > fields;
  for (size_t i = 0; i < authored.size(); ++i) {
    auto& p = AsTuple(authored[i]);
    auto a = AsEnum< Attr >(p.at(0), "VtxAttribute");
    Require(fields.emplace(a, i).second, "duplicate mesh descriptor");
  }
  std::vector< VertexField > selected;
  for (unsigned i = 0; i <= unsigned(Attr::TexCoord7); ++i) {
    auto a = Attr(i);
    auto mode = i < unsigned(Attr::Position) ? (i < 8 ? (vat >> (24 + i)) & 1 : 0)
                                             : (vat >> (2 * (i - unsigned(Attr::Position)))) & 3;
    if (mode) {
      Require(fields.contains(a), "mesh has no attribute required by its material");
      selected.push_back({a, fields.at(a), mode == 3 ? 65535u : 255u});
    }
  }
  Require((vat & 3) != 0, "surface material must reference position");
  return selected;
}
enum class DrawMode : u8 { Triangles = 0x90, Strip = 0x98, Fan = 0xa0 };
using GxCorner = std::vector< u16 >;

struct DrawPlan {
  size_t bytes;
  size_t firstTriangle;
  DrawMode mode;
};

struct DrawRange {
  size_t first, end;
  DrawMode mode;
};
struct Encoding {
  std::vector< DrawRange > draws;
  size_t bytes = 0;
  auto Cost() const {
    // Prime pads once at the end of each surface's display list.
    return std::tuple{(bytes + 31) / 32, draws.size(), bytes};
  }
};

struct SharedEdge {
  bool fan, oddStrip;
};
SharedEdge EdgeBefore(std::span< const GxCorner > corners, size_t triangle) {
  const size_t i = 3 * triangle;
  return {corners[i] == corners[i - 3] && corners[i + 1] == corners[i - 1],
          corners[i] == corners[i - 1] && corners[i + 1] == corners[i - 2]};
}

void AddAuthoredDraw(Encoding& grouped, std::span< const GxCorner > corners, size_t first,
                     size_t vertexBytes) {
  const size_t count = corners.size() / 3;
  bool fan = count > 1, strip = count > 1;
  for (size_t t = 1; t < count && (fan || strip); ++t) {
    auto edge = EdgeBefore(corners, t);
    fan &= edge.fan;
    strip &= t % 2 ? edge.oddStrip : edge.fan;
  }
  const auto mode = fan ? DrawMode::Fan : strip ? DrawMode::Strip : DrawMode::Triangles;
  grouped.draws.push_back({first, first + count, mode});
  grouped.bytes += 3 + vertexBytes * (fan || strip ? count + 2 : corners.size());
}

// Choose the smallest GX encoding that retains the submitted triangle and corner order.
// For each prefix only the last draw can grow. A strip's winding alternates, so
// track the cheapest even and odd length strips separately.
void OptimizeDraws(Encoding& packed, std::span< const GxCorner > corners, size_t first,
                   size_t vertexBytes) {
  const size_t triangleCount = corners.size() / 3;
  std::vector< DrawPlan > best{{0, 0, DrawMode::Triangles}};
  best.reserve(triangleCount + 1);
  DrawPlan list{}, fan{}, oddStrip{};
  std::optional< DrawPlan > evenStrip;
  auto extend = [](DrawPlan plan, size_t extra) {
    plan.bytes += extra;
    return plan;
  };
  auto cheaper = [](DrawPlan a, DrawPlan b) { return a.bytes <= b.bytes ? a : b; };
  for (size_t t = 0; t < triangleCount; ++t) {
    const size_t open = best.back().bytes + 3 + 3 * vertexBytes; // opcode + u16 count
    DrawPlan startList{open, t, DrawMode::Triangles};
    DrawPlan startFan{open, t, DrawMode::Fan};
    DrawPlan startStrip{open, t, DrawMode::Strip};
    list = t ? cheaper(extend(list, 3 * vertexBytes), startList) : startList;
    // Previous (a,b,c) -> (a,c,d) extends a fan or an even-length strip.
    // Previous (a,b,c) -> (c,b,d) extends an odd-length strip.
    auto edge = t ? EdgeBefore(corners, t) : SharedEdge{};
    fan = edge.fan ? cheaper(extend(fan, vertexBytes), startFan) : startFan;
    auto nextEven = edge.oddStrip ? std::optional(extend(oddStrip, vertexBytes)) : std::nullopt;
    oddStrip =
        edge.fan && evenStrip ? cheaper(extend(*evenStrip, vertexBytes), startStrip) : startStrip;
    evenStrip = nextEven;
    auto winner = cheaper(list, cheaper(fan, oddStrip));
    best.push_back(evenStrip ? cheaper(winner, *evenStrip) : winner);
  }

  auto firstDraw = packed.draws.size();
  for (size_t end = triangleCount; end;) {
    auto plan = best[end];
    packed.draws.push_back({first + plan.firstTriangle, first + end, plan.mode});
    end = plan.firstTriangle;
  }
  std::reverse(packed.draws.begin() + firstDraw, packed.draws.end());
  packed.bytes += best.back().bytes;
}

class SurfaceGeometry {
  EPrimeCookTarget target;
  std::set< std::vector< s64 > > seenCorners;
  Vector positionSum{}, normalSum{};
  size_t triangleCount = 0;

  Vector Unit(const Vector& v) const {
    if (target == EPrimeCookTarget::Trilogy) {
      const float squared = std::fma(v[2], v[2], std::fma(v[1], v[1], v[0] * v[0]));
      if (squared == 0)
        return {};
      const float invLength = 1.f / std::sqrt(squared);
      return {v[0] * invLength, v[1] * invLength, v[2] * invLength};
    }
    const float squared =
        static_cast< float >(double(v[0]) * v[0] + double(v[1]) * v[1] + double(v[2]) * v[2]);
    if (squared == 0)
      return {};
    const double length = std::sqrt(double(squared));
    return {float(v[0] / length), float(v[1] / length), float(v[2] / length)};
  }

public:
  explicit SurfaceGeometry(EPrimeCookTarget target) : target(target) {}
  void Corner(std::vector< s64 > corner, const Vector& p) {
    if (!seenCorners.insert(std::move(corner)).second)
      return;
    for (size_t axis = 0; axis < 3; ++axis)
      positionSum[axis] += p[axis];
  }
  void Triangle(const std::array< Vector, 3 >& p) {
    ++triangleCount;
    if (p[0] == p[1] || p[1] == p[2] || p[2] == p[0])
      return;
    // GameCube rounds only X and Y of the first edge before taking the cross
    // product. Trilogy rounds all components of both edges.
    std::array< double, 3 > first, second;
    Vector cross;
    for (size_t i = 0; i < 3; ++i) {
      first[i] = double(p[1][i]) - p[0][i];
      second[i] = double(p[2][i]) - p[0][i];
      if (i < 2 || target == EPrimeCookTarget::Trilogy)
        first[i] = static_cast< float >(first[i]);
      if (target == EPrimeCookTarget::Trilogy)
        second[i] = static_cast< float >(second[i]);
    }
    for (size_t i = 0; i < 3; ++i) {
      auto j = (i + 1) % 3, k = (i + 2) % 3;
      cross[i] = static_cast< float >(first[j] * second[k] - first[k] * second[j]);
    }
    auto face = Unit(cross);
    for (size_t i = 0; i < 3; ++i)
      normalSum[i] += face[i];
  }
  Vector Center() const {
    if (seenCorners.empty())
      return {};
    const float count = static_cast< float >(seenCorners.size());
    if (target == EPrimeCookTarget::Trilogy) {
      const float reciprocal = 1.f / count;
      return {positionSum[0] * reciprocal, positionSum[1] * reciprocal,
              positionSum[2] * reciprocal};
    }
    return {positionSum[0] / count, positionSum[1] / count, positionSum[2] / count};
  }
  Vector Normal() const {
    if (!triangleCount)
      return {1, 0, 0};
    Vector mean = normalSum;
    if (target == EPrimeCookTarget::Trilogy) {
      const float invCount = 1.f / float(triangleCount);
      for (float& component : mean)
        component *= invCount;
    } else {
      for (float& component : mean)
        component /= float(triangleCount);
    }
    constexpr float epsilon = std::numeric_limits< float >::epsilon();
    if (std::ranges::all_of(mean, [](float component) { return std::abs(component) < epsilon; }))
      return {1, 0, 0};
    // Prime stores the normalized mean as a unit vector. The second
    // normalization acts on the rounded components of the first.
    return Unit(Unit(mean));
  }
};

constexpr size_t maxInputCorners = 65535;
Tuple WriteDraws(std::span< const GxCorner > corners, const Encoding& authored, size_t vertexBytes,
                 u32 format) {
  // The Prime stripifier emits runs of strips and fans, followed by at most one
  // list of remaining triangles. Keep these authored boundaries when the mesh
  // already supplies them. Newly triangulated or mixed batches can be repacked.
  bool partitioned =
      authored.draws.size() > 1 &&
      std::none_of(authored.draws.begin(), authored.draws.end() - 1,
                   [](const DrawRange& draw) { return draw.mode == DrawMode::Triangles; });
  Encoding packed;
  if (!partitioned)
    for (size_t i = 0; i < corners.size(); i += maxInputCorners)
      OptimizeDraws(packed, corners.subspan(i, std::min(maxInputCorners, corners.size() - i)),
                    i / 3, vertexBytes);
  const auto& chosen = partitioned || authored.Cost() <= packed.Cost() ? authored : packed;
  Tuple draws;
  for (const auto& run : chosen.draws) {
    Tuple vertices;
    for (size_t t = run.first; t < run.end; ++t) {
      size_t firstCorner = (run.mode == DrawMode::Triangles || t == run.first) ? 0 : 2;
      for (size_t c = firstCorner; c < 3; ++c) {
        Tuple fields;
        for (auto index : corners[3 * t + c])
          fields.push_back(MakeValue(index));
        vertices.push_back(MakeValue(std::move(fields)));
      }
    }
    Tuple draw{MakeValue(u32(run.mode) | format)};
    draw.push_back(MakeValue(std::move(vertices)));
    draws.push_back(MakeValue(std::move(draw)));
  }
  return draws;
}

void Surface(Section& output, Geometry& geometry, const Tuple& mesh,
             const std::vector< PrimeSlot >& slots, size_t material, size_t first, size_t count,
             EPrimeCookTarget target) {
  auto slot = slots.at(material);
  Require(!slot.packedUv || geometry.fixedNormals || !(slot.descriptor & 12),
          "GX format 2 requires fixed-point normals when normals are enabled");
  const u32 format = slot.packedUv ? 2 : geometry.fixedNormals ? 1 : 0;
  auto layout = Descriptor(AsTuple(mesh.at(4)), slot.descriptor);
  SurfaceGeometry surface(target);
  Encoding authored;
  size_t vertexBytes = 0;
  for (const auto& field : layout)
    vertexBytes += field.max == 65535 ? 2 : 1;
  std::vector< GxCorner > corners;
  const auto& batches = AsTuple(mesh.at(5));
  for (size_t j = first; j < first + count; ++j) {
    auto& triangles = AsTuple(batches[j]);
    Require(triangles.size() % 3 == 0, "incomplete CHIRP triangle");
    const size_t batchStart = corners.size();
    std::array< Vector, 3 > triangle{};
    for (size_t i = 0; i < triangles.size(); ++i) {
      auto& src = AsTuple(triangles[i]);
      Require(src.size() == AsTuple(mesh.at(4)).size(), "invalid corner width");
      GxCorner dst;
      dst.reserve(layout.size());
      std::vector< s64 > authoredCorner;
      authoredCorner.reserve(layout.size());
      for (auto [attribute, source, limit] : layout) {
        const auto authoredIndex = AsInteger(src.at(source));
        authoredCorner.push_back(authoredIndex);
        auto index = geometry.corner(attribute, authoredIndex, slot.packedUv);
        Require(index <= limit, "index exceeds material's GX field width");
        dst.push_back(static_cast< u16 >(index));
        if (attribute == Attr::Position)
          triangle[i % 3] = V3(geometry.positions[index]);
      }
      surface.Corner(std::move(authoredCorner), triangle[i % 3]);
      corners.push_back(std::move(dst));
      if (i % 3 == 2)
        surface.Triangle(triangle);
    }
    for (size_t start = batchStart; start < corners.size(); start += maxInputCorners) {
      auto group =
          std::span(corners).subspan(start, std::min(maxInputCorners, corners.size() - start));
      AddAuthoredDraw(authored, group, start / 3, vertexBytes);
    }
  }
  auto draws = WriteDraws(corners, authored, vertexBytes, format);
  AddRow(output, MakeFields(XYZ(surface.Center()), material, 32768, 0, 0, XYZ(surface.Normal()),
                            Tuple{}, draws));
}
} // namespace

Document CompilePrimeModel(const Document& model, const fs::path& root, EPrimeCookTarget target) {
  auto fields = Metadata(model);
  Require(fields.contains("materialSets"),
          "cooking a Prime model requires its materialSets references");
  Document native;
  native.mTypeName = "retro_cmdl";
  Section materials;
  materials.mName = "material_sets";
  auto slots = CookModelMaterialSets(Paths(*fields.at("materialSets")), root, materials);
  u32 flags = 0;
  if (auto it = fields.find("modelFlags"); it != fields.end()) {
    auto n = AsInteger(*it->second);
    Require(std::in_range< u32 >(n), "invalid Prime model flags");
    flags = n;
  } else {
    if (auto* skin = model.FindSection("skin");
        skin && !skin->mRows.empty() && !AsTuple(skin->mRows.front().mFields.at(0)).empty())
      flags |= 5; // Prime skinned models include the packed-UV section even when empty.
    for (auto& row : Need(model, "vertex_attributes").mRows)
      if (AsEnum< Attr >(row.mFields.at(0), "VtxAttribute") == Attr::Normal &&
          AsEnum< gx::VtxComponentType >(row.mFields.at(2), "VtxComponentType") ==
              gx::VtxComponentType::Int16)
        flags |= 2;
    if (std::ranges::any_of(slots, [](auto& slot) { return slot.packedUv; }))
      flags |= 6;
  }
  Geometry geo(model, flags, slots);
  Section header;
  header.mName = "model_header";
  AddRow(header, MakeFields(flags, XYZ(geo.bounds.low), XYZ(geo.bounds.high)));
  native.mSections.push_back(std::move(header));
  native.mSections.push_back(std::move(materials));
  Section surfaces;
  surfaces.mName = "surfaces";
  const auto& meshes = Need(model, "meshes");
  auto overrides = MaterialOverrides(fields, meshes);
  for (size_t i = 0; i < meshes.mRows.size(); ++i) {
    const auto& mesh = meshes.mRows[i].mFields;
    auto& draws = AsTuple(mesh.at(5));
    auto material = [&](size_t d) {
      auto it = overrides.find({i, d});
      return it != overrides.end() ? it->second : Index(AsString(mesh.at(1)));
    };
    if (draws.empty()) {
      Surface(surfaces, geo, mesh, slots, material(0), 0, 0, target);
      continue;
    }
    for (size_t first = 0; first < draws.size();) {
      auto slot = material(first);
      auto end = first + 1;
      while (end < draws.size() && material(end) == slot)
        ++end;
      Surface(surfaces, geo, mesh, slots, slot, first, end - first, target);
      first = end;
    }
  }
  auto array = [&](const char* name, Tuple& values) {
    auto& sec = native.mSections.emplace_back();
    sec.mName = name;
    AddRow(sec, {MakeValue(std::move(values))});
  };
  array("positions", geo.positions);
  array("normals", geo.normals);
  array("colors", geo.colors.values);
  array("uvs", geo.uvs.values);
  if (flags & 4)
    array("short_uvs", geo.packed.values);
  native.mSections.push_back(std::move(surfaces));
  return native;
}
} // namespace retro
