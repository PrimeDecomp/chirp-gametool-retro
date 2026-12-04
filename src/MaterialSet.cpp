#include "MaterialSet.hpp"
#include "RetroTexture.hpp"

#include <algorithm>
#include <charconv>
#include <cmath>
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
  for (const auto& field : doc.mUserData.front().mFields) {
    const bool displayName = doc.mTypeName == "retro_material" && field.mName == "name";
    if (displayName)
      Require(!AsString(field.mValue).empty(), "empty material name");
    const bool primeOptions = doc.mTypeName == "retro_material" && field.mName == "primeOptions";
    Require((displayName || primeOptions ||
             std::find(names.begin(), names.end(), field.mName) != names.end()) &&
                fields.emplace(field.mName, &field.mValue).second,
            "unexpected or duplicate material field");
  }
  for (auto required : names)
    Require(fields.contains(required), "missing Retro material field");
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

struct SAnimationFormat {
  std::string_view name;
  EUVAnimationMode mode;
  size_t parameterCount;
};

constexpr SAnimationFormat kAnimationFormats[] = {
    {"ViewRelativeProjectionNoTranslation", EUVAnimationMode::ViewRelativeProjectionNoTranslation,
     0},
    {"ViewRelativeProjection", EUVAnimationMode::ViewRelativeProjection, 0},
    {"UVScroll", EUVAnimationMode::UVScroll, 4},
    {"UVRotation", EUVAnimationMode::UVRotation, 2},
    {"HorizontalFilmstrip", EUVAnimationMode::HorizontalFilmstrip, 4},
    {"VerticalFilmstrip", EUVAnimationMode::VerticalFilmstrip, 4},
    {"ModelRelativeProjection", EUVAnimationMode::ModelRelativeProjection, 0},
    {"CylinderEnvironment", EUVAnimationMode::CylinderEnvironment, 2},
};

void ReadUVAnimations(const Fields& fields, SMaterialBinding& material) {
  const auto& definitions = AsTuple(*fields.at("TCG"));
  Require(definitions.size() <= 10, "GX supports ten texture animation matrices");
  std::map< std::string, u8, std::less<> > indices;
  for (const auto& definition : definitions) {
    const auto& row = AsTuple(definition);
    Require(row.size() == 3, "expected (animation name, mode, parameters) in TCG");
    const auto& name = AsString(row[0]);
    Require(!name.empty() && indices.emplace(name, u8(material.animations.size())).second,
            "empty or duplicate UV animation name");
    const auto* format =
        std::ranges::find(kAnimationFormats, AsString(row[1]), &SAnimationFormat::name);
    Require(format != std::end(kAnimationFormats), "unknown Prime UV animation mode");
    const auto& params = AsTuple(row[2]);
    Require(params.size() == format->parameterCount,
            "incorrect parameter count for " + AsString(row[1]));
    SUVAnimation animation{name, format->mode, {}};
    for (const auto& param : params) {
      const float value = AsFloat(param);
      Require(std::isfinite(value), "UV animation parameter exceeds the finite float range");
      animation.parameters.push_back(value);
    }
    material.animations.push_back(std::move(animation));
  }
  const auto& slots = AsTuple(*fields.at("uvSlots"));
  Require(slots.size() <= 8, "GX supports eight UV slots");
  for (const auto& item : slots) {
    const auto& row = AsTuple(item);
    Require(row.size() == 3,
            "expected (generator type, coordinate source, animation name or null) in uvSlots");
    auto type = Enum(row[0], "TexGenType"), source = Enum(row[1], "TexGenSrc");
    Require(type <= u8(gx::TexGenType::Srtg) && source < u8(gx::TexGenSrc::Max),
            "invalid UV slot generator");
    SUVSlot slot{gx::TexGenType(type), gx::TexGenSrc(source), {}};
    if (!std::holds_alternative< std::nullptr_t >(row[2].mData)) {
      const auto& name = AsString(row[2]);
      auto it = indices.find(name);
      Require(it != indices.end(), "undefined material UV animation: " + name);
      slot.animationIndex = it->second;
    }
    material.uvSlots.push_back(slot);
  }
}

// The first binding format stored identity generators directly and had no animation table.
Document UpgradeBinding(Document doc) {
  if (doc.mTypeName != "retro_material" || doc.mUserData.size() != 1)
    return doc;
  auto& fields = doc.mUserData.front().mFields;
  if (std::ranges::find(fields, "uvSlots", &Document::PropertyStatement::mName) != fields.end())
    return doc;
  auto tcg = std::ranges::find(fields, "TCG", &Document::PropertyStatement::mName);
  if (tcg == fields.end())
    return doc;
  Tuple slots;
  for (const auto& item : AsTuple(tcg->mValue)) {
    const auto& row = AsTuple(item);
    Require(row.size() == 5 && Enum(row[2], "TexMtx") == u8(gx::TexMtx::TexMtx_Identity) &&
                !AsBool(row[3]) && AsInteger(row[4]) == 125,
            "binding requires uvSlots and named TCG animation definitions");
    slots.push_back(MakeTuple(row[0], row[1], Value(nullptr)));
  }
  tcg->mValue = MakeValue(Tuple{});
  fields.push_back({"uvSlots", MakeValue(std::move(slots)), {}});
  return doc;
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
  ReadUVAnimations(fields, result);
  return result;
}

std::shared_ptr< const SMaterialBinding > ReadBinding(const Document& input, const fs::path& root,
                                                      SAssetPools& pools, bool loadImages = true) {
  auto doc = UpgradeBinding(input);
  Require(doc.mTypeName == "retro_material", "material set must reference retro_material files");
  auto fields = ReadFields(doc, {"TEV", "textures", "VAT", "TCG", "uvSlots"});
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
  if (loadImages)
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
    Require((coord == 255 || coord < result.uvSlots.size()) &&
                (map == 255 || map < result.textures.size()),
            "TEV stage references an unbound texture or coordinate generator");
  }
  // Canonicalize enum spelling, field order and TEV aliases before interning the binding.
  auto& key = identity.mUserData.emplace_back();
  key.mNamespaceName = "retro";
  Tuple paths, vat, tcg, slots;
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
  for (const auto& animation : result.animations) {
    Tuple params;
    for (float value : animation.parameters)
      params.push_back(MakeValue(value));
    tcg.push_back(MakeTuple(animation.name, animation.mode, params));
  }
  for (const auto& slot : result.uvSlots) {
    slots.push_back(
        MakeTuple(slot.type, slot.source,
                  slot.animationIndex ? MakeValue(*slot.animationIndex) : Value(nullptr)));
  }
  key.mFields = {{"textures", MakeValue(paths), {}},
                 {"VAT", MakeValue(vat), {}},
                 {"TCG", MakeValue(tcg), {}},
                 {"uvSlots", MakeValue(slots), {}}};
  return pools.materials.Intern(Render(identity), std::move(result));
}

MaterialSet ResolveSet(const Document& doc, const fs::path& root, SAssetPools& pools,
                       std::vector< std::string >* labels = nullptr) {
  Require(doc.mTypeName == "retro_material_set", "expected retro_material_set");
  auto fields = ReadFields(doc, {"materials"});
  MaterialSet set;
  for (const auto& entry : AsTuple(*fields.at("materials"))) {
    const auto path = ResolveProjectPath(root, ProjectReference(entry));
    auto material = ReadProjectDocument(path, root);
    set.push_back(ReadBinding(material, root, pools));
    if (labels) {
      const auto& fields = material.mUserData.front().mFields;
      auto name = std::ranges::find(fields, "name", &Document::PropertyStatement::mName);
      labels->push_back(name == fields.end() ? path.stem().string() : AsString(name->mValue));
    }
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

// Older model documents exposed the decimal CUSR keys. Decode them numerically,
// including when the userdata writer emitted them in lexicographic order.
Tuple MaterialSetPaths(const Value& value) {
  const auto& items = AsTuple(value);
  Tuple paths(items.size());
  const bool keyed = !items.empty() && std::holds_alternative< Tuple >(items.front().mData);
  for (size_t i = 0; i < items.size(); ++i) {
    if (!keyed) {
      paths[i] = MakeValue(ProjectReference(items[i]));
      continue;
    }
    const auto& pair = AsTuple(items[i]);
    Require(pair.size() == 2, "invalid material set entry");
    const auto& key = AsString(pair[0]);
    size_t index;
    auto [end, error] = std::from_chars(key.data(), key.data() + key.size(), index);
    Require(error == std::errc{} && end == key.data() + key.size() && index < paths.size() &&
                key == std::to_string(index) &&
                std::holds_alternative< std::nullptr_t >(paths[index].mData),
            "invalid or duplicate material set index");
    paths[index] = MakeValue(ProjectReference(pair[1]));
  }
  return paths;
}

Tuple* RetroMembers(Section* section) {
  if (!section)
    return nullptr;
  for (auto& row : section->mRows) {
    if (row.mFields.size() == 2 && std::get_if< std::string >(&row.mFields[0].mData) &&
        AsString(row.mFields[0]) == "retro")
      return std::get_if< Tuple >(&row.mFields[1].mData);
  }
  return nullptr;
}

bool IsMaterialSetField(const Value& entry) {
  const auto* pair = std::get_if< Tuple >(&entry.mData);
  if (!pair || pair->size() != 2)
    return false;
  const auto* key = std::get_if< std::string >(&pair->front().mData);
  return key && *key == "materialSets";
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

void PackModelMaterialSets(Document& document) {
  auto* raw = RetroMembers(document.FindSection("userdata"));
  for (auto block = document.mUserData.begin(); block != document.mUserData.end();) {
    auto& fields = block->mFields;
    auto field = std::ranges::find(fields, "materialSets", &Document::PropertyStatement::mName);
    if (block->mNamespaceName != "retro" || field == fields.end()) {
      ++block;
      continue;
    }
    field->mValue = PackList(MakeValue(MaterialSetPaths(field->mValue)));
    if (!raw) {
      ++block;
      continue;
    }
    Require(!std::ranges::any_of(*raw, IsMaterialSetField), "duplicate materialSets");
    raw->push_back(MakeTuple(field->mName, field->mValue));
    fields.erase(field);
    if (fields.empty() && block->mChildren.empty())
      block = document.mUserData.erase(block);
    else
      ++block;
  }
}

void UnpackModelMaterialSets(Document& document) {
  auto* section = document.FindSection("userdata");
  auto* members = RetroMembers(section);
  if (!members)
    return;
  auto field = std::ranges::find_if(*members, IsMaterialSetField);
  if (field == members->end())
    return;
  auto& block = document.mUserData.emplace_back();
  block.mNamespaceName = "retro";
  block.mFields.push_back({"materialSets", MakeValue(MaterialSetPaths(AsTuple(*field)[1])), {}});
  members->erase(field);
  if (members->empty()) {
    std::erase_if(section->mRows,
                  [](const auto& row) { return AsString(row.mFields[0]) == "retro"; });
    section->mCounts.front().mValue = section->mRows.size();
    const auto& version = AsTuple(section->mProperties.front().mValue);
    if (section->mRows.empty() && AsInteger(version[0]) == 0 && AsInteger(version[1]) == 1)
      std::erase_if(document.mSections,
                    [](const Section& item) { return item.mName == "userdata"; });
  }
}

std::shared_ptr< const SMaterialBinding >
ReadPrimeMaterialBinding(const Document& doc, const fs::path& root, SAssetPools& pools) {
  return ReadBinding(doc, root, pools, false);
}

MaterialSet LoadMaterialSet(const fs::path& path, const fs::path& projectRoot, SAssetPools& pools,
                            std::vector< std::string >* labels) {
  auto root = fs::canonical(projectRoot);
  return ResolveSet(ReadProjectDocument(path, root), root, pools, labels);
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

binary::ChirpBinary EncodeMaterialExtension(const Document& input) {
  auto doc = UpgradeBinding(input);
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
    doc = UpgradeBinding(std::move(doc));
    auto fields = ReadFields(doc, {"TEV", "textures", "VAT", "TCG", "uvSlots"});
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
