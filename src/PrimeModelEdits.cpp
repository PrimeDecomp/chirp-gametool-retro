#include "PrimeModelMaterials.hpp"

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <map>
#include <numeric>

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
  Vector Center() const {
    Vector c;
    for (size_t i = 0; i < 3; ++i)
      c[i] = std::midpoint(low[i], high[i]);
    return c;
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
        for (auto& v : values) {
          auto p = V3(v);
          normals.push_back(flags & 2 ? MakeTuple(Fixed(p[0], 14, -32768, 32767),
                                                  Fixed(p[1], 14, -32768, 32767),
                                                  Fixed(p[2], 14, -32768, 32767))
                                      : XYZ(p));
        }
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
  size_t corner(Attr a, s64 index, bool shortUv) {
    Require(index >= 0, "negative vertex index");
    if (a < Attr::Position) {
      Require(index <= 255, "matrix selector exceeds one byte");
      return index;
    }
    const auto& values = *attributes.at(a).values;
    Require(size_t(index) < values.size(), "vertex index exceeds authored array");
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
void Surface(Section& output, Geometry& geometry, const Tuple& mesh,
             const std::vector< PrimeSlot >& slots, size_t material, size_t first, size_t count) {
  auto slot = slots.at(material);
  Require(!slot.packedUv || geometry.fixedNormals || !(slot.descriptor & 12),
          "GX format 2 requires fixed-point normals when normals are enabled");
  const u32 opcode = 0x90 | (slot.packedUv ? 2 : geometry.fixedNormals ? 1 : 0);
  auto layout = Descriptor(AsTuple(mesh.at(4)), slot.descriptor);
  Bounds bounds;
  std::array< double, 3 > normal{};
  Tuple draws;
  const auto& batches = AsTuple(mesh.at(5));
  for (size_t j = first; j < first + count; ++j) {
    auto& triangles = AsTuple(batches[j]);
    Require(triangles.size() % 3 == 0, "incomplete CHIRP triangle");
    Tuple corners;
    std::array< Vector, 3 > tri;
    for (size_t i = 0; i < triangles.size(); ++i) {
      auto& src = AsTuple(triangles[i]);
      Require(src.size() == AsTuple(mesh.at(4)).size(), "invalid corner width");
      Tuple dst;
      for (auto [attribute, source, limit] : layout) {
        auto index = geometry.corner(attribute, AsInteger(src.at(source)), slot.packedUv);
        Require(index <= limit, "index exceeds material's GX field width");
        dst.push_back(MakeValue(index));
        if (attribute == Attr::Position) {
          tri[i % 3] = V3(geometry.positions[index]);
          bounds.Add(tri[i % 3]);
        }
      }
      corners.push_back(MakeValue(std::move(dst)));
      if (i % 3 == 2) {
        for (size_t k = 0; k < 3; ++k) {
          auto a = (k + 1) % 3, b = (k + 2) % 3;
          normal[k] += (double(tri[1][a]) - tri[0][a]) * (double(tri[2][b]) - tri[0][b]) -
                       (double(tri[1][b]) - tri[0][b]) * (double(tri[2][a]) - tri[0][a]);
        }
        if (corners.size() == 65535) {
          draws.push_back(MakeTuple(opcode, corners));
          corners.clear();
        }
      }
    }
    if (!corners.empty())
      draws.push_back(MakeTuple(opcode, corners));
  }
  Vector n{};
  auto mag = std::hypot(normal[0], normal[1], normal[2]);
  if (mag > 0)
    for (size_t i = 0; i < 3; ++i)
      n[i] = float(normal[i] / mag);
  AddRow(output, MakeFields(XYZ(bounds.Center()), material, 32768, 0, 0, XYZ(n), Tuple{}, draws));
}
} // namespace

Document CompilePrimeModel(const Document& model, const fs::path& root) {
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
      Surface(surfaces, geo, mesh, slots, material(0), 0, 0);
      continue;
    }
    for (size_t first = 0; first < draws.size();) {
      auto slot = material(first);
      auto end = first + 1;
      while (end < draws.size() && material(end) == slot)
        ++end;
      Surface(surfaces, geo, mesh, slots, slot, first, end - first);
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
