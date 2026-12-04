#include "PrimeProject.hpp"
#include <algorithm>
#include <cmath>
#include <map>

namespace retro {
namespace {
using Attr = gx::VtxAttribute;
using Mode = gx::VtxAttributeType;

const Section& Need(const Document& doc, const std::string& name) {
  auto* section = doc.FindSection(name);
  Require(section, "missing model section " + name);
  return *section;
}
Tuple& Array(Document& doc, const std::string& name) {
  auto* section = doc.FindSection(name);
  Require(section && section->mRows.size() == 1, "missing native vertex table " + name);
  return std::get< Tuple >(section->mRows.front().mFields.at(0).mData);
}

const Value& Field(const Value& value, std::string_view name) {
  for (const auto& member : AsTuple(value)) {
    const auto& pair = AsTuple(member);
    if (AsString(pair.at(0)) == name)
      return pair.at(1);
  }
  throw std::runtime_error("missing field " + std::string(name));
}
std::string LayoutPath(const Document& model) {
  const std::string* path = nullptr;
  auto inspect = [&](const std::string& key, const Value& value) {
    Require(key != "surfaceRanges",
            "cooking per-draw material overrides requires separate CMDL surfaces");
    if (key == "nativeModel") {
      Require(!path, "duplicate nativeModel reference");
      path = &AsString(value);
    }
  };
  for (const auto& block : model.mUserData)
    if (block.mNamespaceName == "retro")
      for (const auto& field : block.mFields)
        inspect(field.mName, field.mValue);
  if (auto* data = model.FindSection("userdata"))
    for (const auto& row : data->mRows)
      if (AsString(row.mFields.at(0)) == "retro")
        for (const auto& field : AsTuple(row.mFields.at(1))) {
          const auto& pair = AsTuple(field);
          inspect(AsString(pair.at(0)), pair.at(1));
        }
  Require(path, "cooking a chirp_model requires its @retro nativeModel layout reference");
  return *path;
}

using UV = std::pair< float, float >;
UV Coordinates(const Value& value) {
  const auto& v = AsTuple(value);
  Require(v.size() == 2, "expected UV pair");
  UV uv{AsFloat(v[0]), AsFloat(v[1])};
  Require(std::isfinite(uv.first) && std::isfinite(uv.second), "non-finite UV");
  return uv;
}

// A GX draw indexes one UV table. CHIRP gives each UV channel its own table,
// so a seam edited on just one channel needs its own native index.
class UvIndices {
  Tuple& m_table;
  std::map< UV, size_t > m_indices;

public:
  explicit UvIndices(Tuple& table) : m_table(table) {
    for (size_t i = 0; i < table.size(); ++i)
      m_indices.try_emplace(Coordinates(table[i]), i);
  }
  size_t Map(size_t source, const Tuple& channel) {
    auto uv = Coordinates(channel.at(source));
    if (source < m_table.size() && Coordinates(m_table[source]) == uv)
      return source;
    auto [it, fresh] = m_indices.try_emplace(uv, m_table.size());
    if (fresh)
      m_table.push_back(MakeTuple(uv.first, uv.second));
    return it->second;
  }
};

using Corners = std::vector< std::vector< s64 > >;
Corners Triangles(const Tuple& draw) {
  auto opcode = AsInteger(draw.at(0)) & 0xf8;
  const auto& table = AsTuple(draw.at(1));
  Corners src, triangles;
  for (auto& v : table) {
    auto& c = src.emplace_back();
    for (auto& index : AsTuple(v))
      c.push_back(AsInteger(index));
  }
  auto append = [&](size_t a, size_t b, size_t c) {
    if (src[a].at(0) != src[b].at(0) && src[b][0] != src[c].at(0) && src[c][0] != src[a][0])
      for (size_t i : {a, b, c})
        triangles.push_back(src[i]);
  };
  if (opcode == 0x90) {
    Require(src.size() % 3 == 0, "incomplete native triangles");
    for (size_t i = 2; i < src.size(); i += 3)
      append(i - 2, i - 1, i);
  } else if (opcode == 0x98 || opcode == 0xa0) {
    for (size_t i = 2; i < src.size(); ++i)
      if (opcode == 0xa0)
        append(0, i - 1, i);
      else
        append(i - (i % 2 ? 1 : 2), i - (i % 2 ? 2 : 1), i);
  } else
    throw std::runtime_error("unsupported authoring-view primitive");
  return triangles;
}

void ApplySurface(Tuple& surface, const Tuple& mesh, const Tuple& materials,
                  const std::map< Attr, const Tuple* >& arrays, UvIndices& uvs) {
  const auto& slot = AsString(mesh.at(1));
  size_t consumed = 0;
  auto material = std::stoul(slot, &consumed);
  Require(consumed == slot.size() && material < materials.size(), "invalid native material slot");
  auto flags = AsInteger(Field(materials.at(material), "vertexAttributeFlags"));
  Require(flags == AsInteger(Field(materials.at(AsInteger(surface.at(1))), "vertexAttributeFlags")),
          "material reassignment changes the native vertex descriptor");
  Require((flags & 0xff000000) == 0, "matrix-index descriptors require the native CMDL layout");
  const auto& descriptor = AsTuple(mesh.at(4));
  std::vector< Attr > attrs;
  std::vector< s64 > limits;
  for (unsigned i = 0; i < 12; ++i) {
    auto mode = Mode((flags >> (2 * i)) & 3);
    if (mode == Mode::None)
      continue;
    auto attr = Attr(unsigned(Attr::Position) + i);
    const auto& d = AsTuple(descriptor.at(attrs.size()));
    Require(AsEnum< Attr >(d.at(0), "VtxAttribute") == attr && arrays.contains(attr),
            "CHIRM descriptor differs from the native material");
    attrs.push_back(attr);
    limits.push_back(mode == Mode::Index16 ? 65535 : 255);
  }
  Require(!attrs.empty() && attrs[0] == Attr::Position && attrs.size() == descriptor.size(),
          "unsupported authoring-view vertex descriptor");
  surface.at(1) = MakeValue(material);
  const auto& authored = AsTuple(mesh.at(5));
  size_t index = 0;
  for (auto& native : std::get< Tuple >(surface.at(7).mData)) {
    auto& draw = std::get< Tuple >(native.mData);
    auto original = Triangles(draw);
    if (original.empty())
      continue;
    Require(index < authored.size(), "native draw removed in authoring view");
    const auto& input = AsTuple(authored[index++]);
    Require(input.size() % 3 == 0 && input.size() <= UINT16_MAX, "invalid triangle batch");
    Corners updated;
    for (const auto& vertex : input) {
      const auto& source = AsTuple(vertex);
      Require(source.size() == attrs.size(), "invalid vertex index count");
      auto& result = updated.emplace_back();
      for (size_t k = 0; k < attrs.size(); ++k) {
        auto n = AsInteger(source[k]);
        const auto& array = *arrays.at(attrs[k]);
        Require(n >= 0 && size_t(n) < array.size(), "vertex index outside attribute table");
        if (attrs[k] >= Attr::TexCoord0)
          n = uvs.Map(n, array);
        Require(n <= limits[k], "attribute index exceeds the native material index width");
        result.push_back(n);
      }
    }
    if (updated != original) {
      Tuple corners;
      for (const auto& v : updated) {
        Tuple corner;
        for (auto n : v)
          corner.push_back(MakeValue(n));
        corners.push_back(MakeValue(std::move(corner)));
      }
      draw = MakeFields(0x90 | (AsInteger(draw[0]) & 7), std::move(corners));
    }
  }
  Require(index == authored.size(), "authoring view contains extra native draws");
}
} // namespace

Document ApplyPrimeModelEdits(const Document& model, const fs::path& root) {
  auto native = ReadProjectDocument(ResolveProjectPath(root, LayoutPath(model)), root);
  Require(native.mTypeName == "retro_cmdl", "nativeModel must reference a retro_cmdl CHIRM");
  // The Samus authoring view uses floating-point attributes and an empty short-UV table.
  Require(AsInteger(Need(native, "model_header").mRows.at(0).mFields.at(0)) == 5 &&
              Array(native, "short_uvs").empty(),
          "unsupported authoring-view CMDL layout");
  std::map< Attr, const Tuple* > arrays;
  for (const auto& row : Need(model, "vertex_attributes").mRows) {
    auto attr = AsEnum< Attr >(row.mFields.at(0), "VtxAttribute");
    const auto& src = AsTuple(row.mFields.at(4));
    Require(arrays.emplace(attr, &src).second, "duplicate authoring attribute");
    if (attr >= Attr::TexCoord0 && attr <= Attr::TexCoord7)
      continue;
    std::string table;
    if (attr == Attr::Position)
      table = "positions";
    else if (attr == Attr::Normal)
      table = "normals";
    else if (attr == Attr::Color0)
      table = "colors";
    else
      throw std::runtime_error("unsupported authoring-view attribute");
    auto& dst = Array(native, table);
    if (attr == Attr::Position)
      Require(src.size() <= dst.size(), "new skinned vertices require native CSKR bindings");
    else if (src.size() > dst.size())
      dst.resize(src.size(), MakeValue(Tuple(attr == Attr::Color0 ? 4 : 3, MakeValue(0))));
    auto& header = native.FindSection("model_header")->mRows.at(0).mFields;
    for (size_t i = 0; i < src.size(); ++i) {
      const auto& components = AsTuple(src[i]);
      auto& nativeComponents = std::get< Tuple >(dst[i].mData);
      Require(components.size() == nativeComponents.size(), "invalid vertex component count");
      for (size_t j = 0; j < components.size(); ++j) {
        auto n = AsFloat(components[j]);
        Require(std::isfinite(n), "invalid vertex component");
        if (attr == Attr::Color0) {
          Require(n >= 0 && n <= 255 && std::trunc(n) == n, "invalid RGBA8 component");
          nativeComponents[j] = MakeValue(unsigned(n));
        } else {
          if (attr == Attr::Position && n != AsFloat(nativeComponents[j])) {
            auto& low = std::get< Tuple >(header.at(1).mData).at(j);
            auto& high = std::get< Tuple >(header.at(2).mData).at(j);
            low = MakeValue(std::min(AsFloat(low), n));
            high = MakeValue(std::max(AsFloat(high), n));
          }
          nativeComponents[j] = MakeValue(n);
        }
      }
    }
  }
  UvIndices uvs(Array(native, "uvs"));
  auto* nativeSurfaces = native.FindSection("surfaces");
  Require(nativeSurfaces, "missing native surfaces");
  auto& surfaces = nativeSurfaces->mRows;
  const auto& meshes = Need(model, "meshes").mRows;
  Require(meshes.size() == surfaces.size(), "authoring view must retain native surfaces");
  const auto& materials = AsTuple(Need(native, "material_sets").mRows.at(0).mFields.at(1));
  for (size_t i = 0; i < meshes.size(); ++i) {
    Require(AsString(meshes[i].mFields.at(0)) == "Surface_" + std::to_string(i),
            "authoring view has missing or reordered surfaces");
    ApplySurface(surfaces[i].mFields, meshes[i].mFields, materials, arrays, uvs);
  }
  return native;
}
} // namespace retro
