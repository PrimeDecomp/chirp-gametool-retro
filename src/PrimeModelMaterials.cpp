#include "PrimeModelMaterials.hpp"
#include "MaterialSet.hpp"

#include <algorithm>
#include <array>
#include <map>

namespace retro {
namespace {
const Value* Property(const Document& doc, std::string_view key) {
  for (const auto& group : doc.mUserData)
    if (group.mNamespaceName == "retro")
      for (const auto& field : group.mFields)
        if (field.mName == key)
          return &field.mValue;
  return nullptr;
}
using Options = std::map< std::string, Value >;
u32 Number(const Value& value) {
  auto n = AsInteger(value);
  Require(std::in_range< u32 >(n), "Prime material integer out of range");
  return u32(n);
}
u32 Option(const Options& opts, const char* name, u32 fallback = 0) {
  auto it = opts.find(name);
  return it == opts.end() ? fallback : Number(it->second);
}
u32 OptionAt(const Options& opts, const char* name, size_t i, u32 fallback) {
  auto it = opts.find(name);
  if (it == opts.end())
    return fallback;
  return Number(AsTuple(it->second).at(i));
}
void Add(Tuple& fields, const char* name, Value v) {
  fields.push_back(MakeTuple(std::string(name), std::move(v)));
}
u32 EnumValue(const Value& value, const char* enumName) { return AsEnum< u32 >(value, enumName); }
struct Binding {
  std::shared_ptr< const SMaterialBinding > gx;
  Options options;
  std::vector< u32 > textureIds;
};
Binding Load(const Value& reference, const fs::path& root, SAssetPools& pools,
             std::map< u32, Value >& textureTable) {
  auto doc = ReadProjectDocument(ResolveProjectPath(root, AsString(reference)), root);
  Binding b{ReadPrimeMaterialBinding(doc, root, pools), {}, {}};
  if (auto p = Property(doc, "primeOptions"))
    for (const auto& pair : AsTuple(*p)) {
      static const std::set< std::string_view > supported{
          "materialFlags",   "sortGroup",           "textureAssetIDs", "textureSlotMask",
          "konstColorCount", "indirectTextureSlot", "channelOptions",  "stageOptions",
          "texGenOptions",   "unusedKonstColors"};
      auto& fields = AsTuple(pair);
      Require(fields.size() == 2 && supported.contains(AsString(fields[0])) &&
                  b.options.emplace(AsString(fields[0]), fields[1]).second,
              "invalid Prime material option");
    }
  std::map< size_t, u32 > idOverrides;
  if (auto it = b.options.find("textureAssetIDs"); it != b.options.end())
    for (const auto& item : AsTuple(it->second)) {
      auto& f = AsTuple(item);
      Require(f.size() == 2 && Number(f[0]) < b.gx->textures.size(),
              "invalid designated TXTR slot");
      Require(idOverrides.emplace(Number(f[0]), Number(f[1])).second,
              "duplicate designated TXTR slot");
    }
  for (size_t i = 0; i < b.gx->textures.size(); ++i) {
    auto ref = ParseChildPath(MakeValue(*b.gx->textures[i]), "TXTR");
    auto id = PrimeAssetId(ref.identity);
    if (auto it = idOverrides.find(i); it != idOverrides.end()) {
      id = it->second;
      ref.identity = id;
    }
    b.textureIds.push_back(id);
    textureTable.emplace(id, ChildPath(ref));
  }
  return b;
}
std::pair< u32, u32 > Combiner(const Value& v, const char* type) {
  auto& f = AsTuple(v);
  Require(f.size() == 9, "invalid GX combiner");
  u32 inputs = 0;
  for (unsigned i = 0; i < 4; ++i) {
    auto n = EnumValue(f[i], type);
    Require(n < 32, "GX combiner input exceeds field");
    inputs |= n << (5 * i);
  }
  Require(EnumValue(f[4], "TevOp") < 16 && EnumValue(f[5], "TevBias") < 4 &&
              EnumValue(f[6], "TevScale") < 4 && EnumValue(f[8], "TevRegId") < 4,
          "invalid GX combiner operation");
  auto op = EnumValue(f[4], "TevOp") | EnumValue(f[5], "TevBias") << 4 |
            EnumValue(f[6], "TevScale") << 6 | u32(AsBool(f[7])) << 8 |
            EnumValue(f[8], "TevRegId") << 9;
  return {inputs, op};
}
Value Material(const Binding& asset, const std::map< u32, size_t >& indices, size_t index,
               PrimeSlot& slot) {
  const auto& binding = *asset.gx;
  const auto& opts = asset.options;
  const auto& mat = binding.setup->material.mFields;
  auto& pixel = AsTuple(mat.at(7));
  auto& alpha = AsTuple(pixel.at(4));
  auto& blend = AsTuple(pixel.at(5));
  auto& depth = AsTuple(pixel.at(7));
  auto flags = Option(opts, "materialFlags", 0x1003);
  Require(!(flags & (0xff0000u | 0x20u | 0x80u | 8u | 0x2000u)),
          "materialFlags overlaps an authored GX field");
  Require(binding.textures.size() <= 8, "too many native texture slots");
  const auto mask = Option(opts, "textureSlotMask", (1u << binding.textures.size()) - 1);
  Require(mask <= 255, "texture slot mask exceeds eight GX slots");
  flags |= mask << 16;
  if (opts.contains("indirectTextureSlot"))
    Require((flags & 1024) != 0, "indirect slot requires indirect reflection");
  for (auto [key, count] : std::array< std::pair< const char*, size_t >, 3 >{
           {{"stageOptions", AsTuple(mat.at(1)).size()},
            {"channelOptions", AsTuple(mat.at(5)).size()},
            {"texGenOptions", binding.uvSlots.size()}}}) {
    if (auto it = opts.find(key); it != opts.end())
      Require(AsTuple(it->second).size() == count,
              std::string(key) + " count does not match its GX table");
  }

  auto compare = EnumValue(alpha.at(0), "Compare");
  Require((compare == 7 || (compare == 6 && Number(alpha.at(1)) == 64)) &&
              EnumValue(alpha.at(3), "Compare") == 7,
          "GX alpha comparison cannot be encoded by a Prime 1 material");
  if (compare == 6)
    flags |= 0x20;
  if (AsBool(depth.at(2)))
    flags |= 0x80;
  u32 vat = 0;
  for (auto attr : binding.vat) {
    unsigned i = unsigned(attr.attribute), mode = unsigned(attr.descriptor);
    if (attr.attribute < gx::VtxAttribute::Position) {
      Require(mode == 1 && i < 8, "invalid Prime matrix selector");
      vat |= 1u << (24 + i);
      continue;
    }
    i -= unsigned(gx::VtxAttribute::Position);
    Require(i < 12 && mode >= 1 && mode <= 3, "invalid Prime vertex descriptor");
    vat |= mode << (i * 2);
    if (i == 4 && attr.format &&
        (attr.format->type == gx::VtxComponentType::Uint16 ||
         attr.format->type == gx::VtxComponentType::Int16))
      flags |= 0x2000;
  }
  slot = {vat, bool(flags & 0x2000)};
  Tuple textureIndices, tev, channels, generators, animations, konst;
  for (auto id : asset.textureIds)
    textureIndices.push_back(MakeValue(indices.at(id)));
  const auto& stages = AsTuple(mat.at(1));
  Require(stages.size() <= 16, "too many TEV stages");
  std::vector< u32 > colorWords;
  for (size_t i = 0; i < stages.size(); ++i) {
    auto& stage = AsTuple(stages[i]);
    auto [rgb, rop] = Combiner(stage.at(0), "TevColorArg");
    auto [a, aop] = Combiner(stage.at(1), "TevAlphaArg");
    auto& order = AsTuple(stage.at(2));
    auto& cs = AsTuple(stage.at(3));
    std::array< u32, 6 > extra{};
    if (auto it = opts.find("stageOptions"); it != opts.end()) {
      auto& fields = AsTuple(AsTuple(it->second)[i]);
      Require(fields.size() == 6, "invalid Prime stage options");
      for (size_t k = 0; k < 6; ++k)
        extra[k] = Number(fields[k]);
      Require(!(extra[0] & 0xfffff) && !(extra[1] & 0xfffff) && !(extra[2] & 0x7ff) &&
                  !(extra[3] & 0x7ff) && extra[4] <= 255 && extra[5] <= 65535,
              "invalid reserved TEV bits");
    }
    tev.push_back(
        MakeTuple(rgb | extra[0], a | extra[1], rop | extra[2], aop | extra[3], extra[4],
                  EnumValue(cs.at(1), "TevKAlphaSel"), EnumValue(cs.at(0), "TevKColorSel"),
                  EnumValue(order.at(2), "ChannelId"), extra[5], EnumValue(order.at(1), "TexMapId"),
                  EnumValue(order.at(0), "TexCoordId")));
    std::vector< u32 > colors;
    for (auto& color : AsTuple(cs.at(5))) {
      u32 rgba = 0;
      for (auto& c : AsTuple(color)) {
        auto n = Number(c);
        Require(n < 256, "invalid GX konst color");
        rgba = rgba << 8 | n;
      }
      colors.push_back(rgba);
    }
    Require(i == 0 || colors == colorWords, "Prime CMDL shares one konst table across TEV stages");
    if (i == 0) {
      colorWords = std::move(colors);
      konst = AsTuple(cs[5]);
    }
  }
  if (auto it = opts.find("unusedKonstColors"); it != opts.end()) {
    Require(stages.empty(), "unusedKonstColors is only valid without TEV stages");
    konst = AsTuple(it->second);
  }
  u32 count = Option(opts, "konstColorCount", stages.empty() ? konst.size() : 0);
  Require(count <= 4 && konst.size() <= 4, "Prime materials can use up to four konst colors");
  for (size_t i = 0; i < colorWords.size(); ++i)
    if (colorWords[i] != 0xffffffff)
      count = std::max(count, u32(i + 1));
  if (count || opts.contains("konstColorCount"))
    flags |= 8;
  Require(count <= konst.size(), "konst count exceeds supplied GX constants");
  konst.resize(count);
  for (const auto& c : AsTuple(mat.at(5))) {
    auto& ch = AsTuple(c);
    auto extra = OptionAt(opts, "channelOptions", channels.size(), 0);
    Require(!(extra & 0x7807), "channelOptions overlaps authored lighting state");
    Require(EnumValue(ch.at(1), "ColorSrc") <= 1 && EnumValue(ch.at(2), "ColorSrc") <= 1 &&
                EnumValue(ch.at(4), "DiffuseFn") <= 3 && EnumValue(ch.at(5), "AttnFn") <= 3 &&
                Number(ch.at(3)) <= 255,
            "GX channel configuration outside Prime range");
    u32 word = extra | (Number(ch.at(3)) ? 1 : 0) | EnumValue(ch.at(1), "ColorSrc") << 1 |
               EnumValue(ch.at(2), "ColorSrc") << 2 | EnumValue(ch.at(4), "DiffuseFn") << 11 |
               EnumValue(ch.at(5), "AttnFn") << 13;
    channels.push_back(MakeValue(word));
  }
  for (auto& uv : binding.uvSlots) {
    u32 matrix = uv.animationIndex ? static_cast< u32 >(*uv.animationIndex) * 3 : 30;
    const auto extra =
        OptionAt(opts, "texGenOptions", generators.size(), uv.animationIndex ? 0x4000u : 0x1e8000u);
    Require(!(extra & 0x3fff), "texGenOptions overlaps authored coordinate generator");
    generators.push_back(MakeValue(extra | u32(uv.type) | u32(uv.source) << 4 | matrix << 9));
  }
  for (auto& uv : binding.animations) {
    Tuple p;
    for (float v : uv.parameters)
      p.push_back(MakeValue(v));
    animations.push_back(MakeTuple(u32(uv.mode), p));
  }
  Tuple record;
  Add(record, "materialFlags", MakeValue(flags));
  Add(record, "textureIndices", MakeValue(std::move(textureIndices)));
  Add(record, "vertexAttributeFlags", MakeValue(vat));
  Add(record, "sortGroup", MakeValue(Option(opts, "sortGroup", index)));
  if (flags & 8)
    Add(record, "konstColors", MakeValue(std::move(konst)));
  Add(record, "blendDestination", MakeValue(EnumValue(blend.at(2), "BlendFactor")));
  Add(record, "blendSource", MakeValue(EnumValue(blend.at(1), "BlendFactor")));
  if (flags & 1024)
    Add(record, "indirectTextureSlot", MakeValue(Option(opts, "indirectTextureSlot")));
  Add(record, "channelFlags", MakeValue(std::move(channels)));
  Add(record, "tevStages", MakeValue(std::move(tev)));
  Add(record, "texGenFlags", MakeValue(std::move(generators)));
  Add(record, "uvAnimations", MakeValue(std::move(animations)));
  return MakeValue(std::move(record));
}
} // namespace
std::vector< PrimeSlot > CookModelMaterialSets(const Tuple& paths, const fs::path& root,
                                               Section& destination) {
  SAssetPools pools;
  std::vector< PrimeSlot > slots;
  for (const auto& path : paths) {
    auto set = ReadProjectDocument(ResolveProjectPath(root, AsString(path)), root);
    auto* refs = Property(set, "materials");
    Require(set.mTypeName == "retro_material_set" && refs, "expected a Retro material set");
    std::vector< Binding > bindings;
    std::map< u32, Value > textures;
    for (auto& ref : AsTuple(*refs))
      bindings.push_back(Load(ref, root, pools, textures));
    std::map< u32, size_t > indices;
    Tuple links, records;
    std::vector< PrimeSlot > variant;
    for (auto& [id, link] : textures) {
      indices.emplace(id, links.size());
      links.push_back(std::move(link));
    }
    for (auto& b : bindings) {
      PrimeSlot slot;
      records.push_back(Material(b, indices, records.size(), slot));
      variant.push_back(slot);
    }
    if (destination.mRows.empty())
      slots = variant;
    else {
      Require(variant.size() == slots.size(), "material variants have different slot counts");
      for (size_t i = 0; i < slots.size(); ++i)
        Require(slots[i].descriptor == variant[i].descriptor &&
                    slots[i].packedUv == variant[i].packedUv,
                "material variant requires a different native vertex layout");
    }
    AddRow(destination, MakeFields(std::move(links), std::move(records)));
  }
  Require(!destination.mRows.empty(), "Prime model requires a material set");
  return slots;
}
} // namespace retro
