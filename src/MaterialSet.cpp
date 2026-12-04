#include "MaterialSet.hpp"
#include "RetroTexture.hpp"

#include <algorithm>
#include <map>
#include <set>
#include <sstream>

namespace retro {
namespace {
using Fields = std::map< std::string, const Value*, std::less<> >;
using Members = chirp::SharedChirpKeyValueTuple;
constexpr chirp::FourCC kUserdata("CUSR");

Fields ReadFields(const Document& doc, std::initializer_list< std::string_view > names) {
  Require(doc.mSections.empty() && doc.mIncludes.empty() && doc.mUserData.size() == 1 &&
              doc.mUserData.front().mNamespaceName == "retro" &&
              doc.mUserData.front().mChildren.empty(),
          "expected a single @retro block");
  Fields fields;
  for (const auto& field : doc.mUserData.front().mFields)
    Require(std::find(names.begin(), names.end(), field.mName) != names.end() &&
                fields.emplace(field.mName, &field.mValue).second,
            "unexpected or duplicate material field");
  Require(fields.size() == names.size(), "missing Retro material field");
  return fields;
}

std::string ProjectReference(const Value& value) {
  const auto& path = AsString(value);
  Require(!path.empty() && path.find('\0') == path.npos &&
              (path.starts_with("$/") || fs::path(path).is_absolute()),
          "expected a CHIRM reference");
  return path;
}

std::string Render(const Document& document) {
  std::ostringstream stream;
  WriteDocument(stream, document);
  return stream.str();
}

u8 Enum(const Value& value, std::string_view name) {
  if (const auto* word = std::get_if< std::string >(&value.mData)) {
    const auto parsed = chirp::text::FindBinaryEnumValue("chirp_model", name, *word);
    Require(parsed.has_value(), "unknown GX enumerant " + *word);
    return *parsed;
  }
  const auto number = AsInteger(value);
  Require(std::in_range< u8 >(number), "GX enumerant outside byte range");
  return u8(number);
}

SMaterialBinding ReadBindingFields(const Fields& fields, SAssetPools& pools) {
  SMaterialBinding result;
  const auto& textures = AsTuple(*fields.at("textures"));
  Require(textures.size() <= 8, "GX supports up to eight texture bindings");
  for (const auto& name : textures) {
    auto ref = ProjectReference(name);
    result.textures.push_back(pools.commonData.Intern(ref, ref));
  }
  std::set< u8 > attributes;
  for (const auto& item : AsTuple(*fields.at("VAT"))) {
    const auto& pair = AsTuple(item);
    Require(pair.size() == 2 || pair.size() == 5, "invalid VAT attribute layout");
    auto attr = Enum(pair[0], "VtxAttribute"), descriptor = Enum(pair[1], "VtxAttributeType");
    Require(attr <= u8(gx::VtxAttribute::TexCoord7) && descriptor <= 3 &&
                attributes.insert(attr).second,
            "invalid or duplicate VAT attribute");
    SVatAttribute attribute{gx::VtxAttribute(attr), gx::VtxAttributeType(descriptor), {}};
    if (attr < u8(gx::VtxAttribute::Position)) {
      Require(pair.size() == 2 && descriptor == u8(gx::VtxAttributeType::Direct),
              "matrix indices use the direct vertex descriptor");
    } else {
      Require(pair.size() == 5, "expected component size, component type and fractional bits");
      const auto size = Enum(pair[2], "VtxComponentSize"), type = Enum(pair[3], "VtxComponentType");
      const auto fraction = AsInteger(pair[4]);
      const bool normal = attribute.attribute == gx::VtxAttribute::Normal;
      const bool color = attribute.attribute == gx::VtxAttribute::Color0 ||
                         attribute.attribute == gx::VtxAttribute::Color1;
      Require(size <= (normal ? 2 : 1) && type <= (color ? 5 : 4) && fraction >= 0 &&
                  fraction <= 31,
              "invalid GX vertex attribute format");
      attribute.format =
          SVertexFormat{gx::VtxComponentSize(size), gx::VtxComponentType(type), u8(fraction)};
    }
    result.vat.push_back(attribute);
  }
  for (const auto& item : AsTuple(*fields.at("TCG"))) {
    const auto& gen = AsTuple(item);
    Require(gen.size() == 5 && result.tcg.size() < 8,
            "expected up to eight (type, source, matrix, normalize, postMatrix) generators");
    const auto type = Enum(gen[0], "TexGenType"), src = Enum(gen[1], "TexGenSrc"),
               mtx = Enum(gen[2], "TexMtx");
    const auto post = AsInteger(gen[4]);
    Require(type <= u8(gx::TexGenType::Srtg) && src < u8(gx::TexGenSrc::Max) && mtx >= 30 &&
                mtx <= 60 && (mtx - 30) % 3 == 0 && post >= 64 && post <= 125 &&
                (post == 125 || (post <= 121 && (post - 64) % 3 == 0)),
            "invalid GX coordinate generator");
    result.tcg.push_back(
        {gx::TexGenType(type), gx::TexGenSrc(src), gx::TexMtx(mtx), AsBool(gen[3]), u8(post)});
  }
  return result;
}

std::shared_ptr< const SMaterialBinding > ReadBinding(const Document& doc, const fs::path& root,
                                                      SAssetPools& pools) {
  Require(doc.mTypeName == "retro_material", "material set must reference retro_material files");
  auto fields = ReadFields(doc, {"TEV", "textures", "VAT", "TCG"});
  auto tev =
      ReadProjectDocument(ResolveProjectPath(root, ProjectReference(*fields.at("TEV"))), root);
  const auto* section = tev.FindSection("materials");
  Require(tev.mTypeName == "chirp_material" && section && section->mRows.size() == 1 &&
              tev.mSections.size() == 1 && tev.mIncludes.empty(),
          "TEV must reference one standard CHIRM material");
  auto row = section->mRows.front();
  Require(AsTuple(row.mFields.at(2)).empty() && AsTuple(row.mFields.at(3)).empty(),
          "texture bindings and TCG belong in retro_material");
  // The material name is local to its source document.
  row.mFields.at(0) = Value(std::string{});
  Document identity;
  identity.mTypeName = "chirp_material";
  auto& body = identity.mSections.emplace_back();
  body.mName = "materials";
  body.mRows.push_back(row);
  const auto setupKey = Render(identity);
  auto result = ReadBindingFields(fields, pools);
  result.setup = pools.tevSetups.Intern(setupKey, STevSetup{std::move(row)});
  for (const auto& ref : result.textures) {
    auto path = ResolveProjectPath(root, *ref);
    auto texture = ReadProjectDocument(path, root);
    if (texture.mTypeName == "retro_texture")
      LoadRetroTexture(path, root, pools);
    else
      LoadTextureComponent(*ref, root);
  }
  for (const auto& item : AsTuple(result.setup->material.mFields.at(1))) {
    const auto& order = AsTuple(AsTuple(item).at(2));
    auto coord = Enum(order.at(0), "TexCoordId"), map = Enum(order.at(1), "TexMapId");
    Require((coord == 255 || coord < result.tcg.size()) &&
                (map == 255 || map < result.textures.size()),
            "TEV stage references an unbound texture or coordinate generator");
  }
  // Canonicalize enum spelling, field order and TEV aliases before interning the binding.
  auto& key = identity.mUserData.emplace_back();
  key.mNamespaceName = "retro";
  Tuple paths, vat, tcg;
  for (auto& path : result.textures)
    paths.emplace_back(*path);
  for (const auto& attribute : result.vat) {
    auto entry = MakeFields(attribute.attribute, attribute.descriptor);
    if (attribute.format) {
      entry.push_back(MakeValue(attribute.format->size));
      entry.push_back(MakeValue(attribute.format->type));
      entry.push_back(MakeValue(attribute.format->fractionalBits));
    }
    vat.push_back(MakeValue(std::move(entry)));
  }
  for (auto gen : result.tcg)
    tcg.push_back(MakeTuple(gen.type, gen.source, gen.matrix, gen.normalize, gen.postMatrix));
  key.mFields = {
      {"textures", MakeValue(paths), {}}, {"VAT", MakeValue(vat), {}}, {"TCG", MakeValue(tcg), {}}};
  return pools.materials.Intern(Render(identity), std::move(result));
}

MaterialSet ResolveSet(const Document& doc, const fs::path& root, SAssetPools& pools) {
  Require(doc.mTypeName == "retro_material_set", "expected retro_material_set");
  auto fields = ReadFields(doc, {"materials"});
  MaterialSet set;
  for (const auto& entry : AsTuple(*fields.at("materials"))) {
    const auto path = ResolveProjectPath(root, ProjectReference(entry));
    set.push_back(ReadBinding(ReadProjectDocument(path, root), root, pools));
  }
  return set;
}

// CUSR tuple members have names. Use decimal slot numbers to preserve CHIRM list order.
Value PackList(const Value& value) {
  const auto* items = std::get_if< Tuple >(&value.mData);
  if (!items)
    return value;
  Tuple members;
  for (size_t i = 0; i < items->size(); ++i)
    members.push_back(MakeTuple(std::to_string(i), PackList((*items)[i])));
  return MakeValue(std::move(members));
}

Value UnpackList(chirp::ChirpKeyValue& value) {
  return std::visit(
      [](const auto& data) -> Value {
        using T = std::decay_t< decltype(data) >;
        if constexpr (std::is_same_v< T, Members >) {
          Require(bool(data), "invalid material list");
          Tuple values;
          for (size_t i = 0; i < data->size(); ++i) {
            const auto it = data->find(std::to_string(i));
            Require(it != data->end(), "invalid material list indices");
            values.push_back(UnpackList(it->second));
          }
          return MakeValue(std::move(values));
        } else
          return Value(data);
      },
      value.GetVariant());
}
} // namespace

MaterialSet LoadMaterialSet(const fs::path& path, const fs::path& projectRoot, SAssetPools& pools) {
  auto root = fs::canonical(projectRoot);
  return ResolveSet(ReadProjectDocument(path, root), root, pools);
}

bool IsMaterialExtension(std::string_view type) {
  return type == "retro_material" || type == "retro_material_set";
}

void ValidateMaterialExtension(const Document& doc, const fs::path& root, SAssetPools& pools) {
  if (doc.mTypeName == "retro_material")
    ReadBinding(doc, root, pools);
  else
    ResolveSet(doc, root, pools);
}

binary::ChirpBinary EncodeMaterialExtension(const Document& doc) {
  Tuple fields;
  for (const auto& field : doc.mUserData.front().mFields)
    fields.push_back(MakeTuple(field.mName, PackList(field.mValue)));
  Section rows;
  AddRow(rows, MakeFields(doc.mTypeName, fields));
  binary::ChirpBinary result;
  ConsumeUserdata(*result.CreateSection< binary::ChirpBinaryUserdata >(kUserdata), rows);
  return result;
}

bool HasExtension(const binary::ChirpBinary& file, std::string_view type) {
  auto* section = file.FindSection< binary::ChirpBinaryUserdata >(kUserdata);
  if (!section)
    return false;
  auto root = section->GetUserDataRoot().Get< Members >();
  return root && *root && (*root)->size() == 1 && (*root)->contains(std::string(type));
}

Document DecodeMaterialExtension(binary::ChirpBinary& file, const fs::path&,
                                 std::string_view type) {
  auto& section = *file.GetSection< binary::ChirpBinaryUserdata >(kUserdata);
  auto entries =
      section.GetUserDataRoot().Get< Members >().value()->at(std::string(type)).Get< Members >();
  Require(entries && *entries, "invalid material extension record");
  Document doc;
  doc.mTypeName = type;
  auto& user = doc.mUserData.emplace_back();
  user.mNamespaceName = "retro";
  for (auto& [name, value] : **entries)
    user.mFields.push_back({name, UnpackList(value), {}});
  std::ranges::sort(user.mFields, {}, &Document::PropertyStatement::mName);
  if (type == "retro_material") {
    auto fields = ReadFields(doc, {"TEV", "textures", "VAT", "TCG"});
    ProjectReference(*fields.at("TEV"));
    SAssetPools pools;
    ReadBindingFields(fields, pools);
  } else {
    auto fields = ReadFields(doc, {"materials"});
    for (const auto& value : AsTuple(*fields.at("materials")))
      ProjectReference(value);
  }
  return doc;
}
} // namespace retro
