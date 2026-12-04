#include "PrimeProject.hpp"

#include <bit>
#include <cctype>
#include <format>
#include <sstream>

namespace retro {
namespace {
class Reader {
  std::span< const u8 > m_bytes;

public:
  explicit Reader(std::span< const u8 > bytes) : m_bytes(bytes) {}
  std::span< const u8 > Take(size_t n) {
    Require(n <= m_bytes.size(), "truncated Prime material");
    auto part = m_bytes.first(n);
    m_bytes = m_bytes.subspan(n);
    return part;
  }
  bool Done() const { return m_bytes.empty(); }
  u32 Byte() { return Take(1)[0]; }
  u32 Half() {
    auto b = Take(2);
    return u32(b[0]) << 8 | b[1];
  }
  u32 Word() {
    auto b = Take(4);
    return u32(b[0]) << 24 | u32(b[1]) << 16 | u32(b[2]) << 8 | b[3];
  }
  std::vector< u32 > Words() {
    u32 count = Word();
    Require(count <= m_bytes.size() / 4, "invalid Prime material table length");
    std::vector< u32 > values;
    for (u32 i = 0; i < count; ++i)
      values.push_back(Word());
    return values;
  }
};

Value Combiner(u32 inputs, u32 flags) {
  return MakeTuple(inputs & 31, inputs >> 5 & 31, inputs >> 10 & 31, inputs >> 15 & 31, flags & 15,
                   flags >> 4 & 3, flags >> 6 & 3, bool(flags & 256), flags >> 9 & 3);
}
Value Color(u32 color) {
  return MakeTuple(color >> 24, color >> 16 & 255, color >> 8 & 255, color & 255);
}
Document RetroDocument(std::string type) {
  Document doc;
  doc.mTypeName = std::move(type);
  doc.mUserData.emplace_back().mNamespaceName = "retro";
  return doc;
}
void Field(Document& doc, std::string name, Value value) {
  doc.mUserData[0].mFields.push_back({std::move(name), std::move(value), {}});
}
} // namespace

std::vector< std::span< const u8 > > PrimeMaterialSections(std::span< const u8 > bytes, bool area) {
  Reader in(bytes);
  u32 magic = in.Word(), version = in.Word();
  Require(magic == (area ? 0xdeadbeef : 0xdeadbabe) && version == (area ? 15 : 2),
          "unsupported Prime geometry revision");
  in.Take(area ? 52 : 28);
  u32 count = in.Word(), index = in.Word(), first = area ? index : 0, sets = area ? 1 : index;
  if (area)
    in.Take(28);
  Require(first <= count && sets <= count - first, "invalid material section index");
  auto table = in.Take(size_t(count) * 4);
  const size_t end = (area ? 96 : 44) + table.size();
  in.Take((32 - end % 32) % 32);
  Reader sizes(table);
  std::vector< std::span< const u8 > > result;
  for (u32 i = 0; i < first + sets; ++i) {
    auto section = in.Take(sizes.Word());
    if (i >= first)
      result.push_back(section);
  }
  return result;
}

std::vector< SObjectTag > PrimeModelTextures(std::span< const u8 > bytes, bool area) {
  std::vector< SObjectTag > textures;
  for (auto section : PrimeMaterialSections(bytes, area))
    for (auto id : Reader(section).Words())
      textures.push_back({"TXTR", id});
  return textures;
}

void UncookPrimeMaterialSet(std::span< const u8 > section, const std::string& folder,
                            const std::string& setName, const MaterialNames& names,
                            const RefResolver& resolve, const MaterialWriter& save,
                            std::map< std::string, std::string >& programs) {
  Reader set(section);
  const auto textures = set.Words(), ends = set.Words();
  Tuple bindings;
  u32 previous = 0;
  for (auto end : ends) {
    Require(end >= previous, "unsorted material offsets");
    auto raw = set.Take(end - previous);
    previous = end;
    Reader in(raw);
    u32 flags = in.Word();
    const auto indices = in.Words();
    Require(indices.size() <= 8, "Prime material has more than eight texture slots");
    std::vector< u8 > key(raw.begin(), raw.end());
    Tuple paths, idOverrides;

    for (auto index : indices) {
      u32 id = textures.at(index);
      for (unsigned shift : {24, 16, 8, 0})
        key.push_back(u8(id >> shift));
      auto path = MakeValue(resolve({"TXTR", id}).document);
      if (PrimeAssetId(ParseChildPath(path, "TXTR").identity) != id)
        idOverrides.push_back(MakeTuple(paths.size(), id));
      paths.push_back(std::move(path));
    }
    auto digest = std::format("{:016X}", ResourceHash(key));
    auto found = names.find(digest);
    std::string name = found == names.end() ? "Material " + digest : found->second;
    Require(!name.empty(), "empty name in material catalog");
    auto binding = RetroDocument("retro_material");
    Field(binding, "name", MakeValue(name));
    u32 vat = in.Word();
    Tuple options;
    auto option = [&](const char* key, Value value) {
      options.push_back(MakeTuple(std::string(key), std::move(value)));
    };
    // Alpha test, depth writes, konst colors and packed UVs come from the GX authoring fields.
    auto nativeOptions = flags & ~(0xff0000u | 0x20u | 0x80u | 8u | 0x2000u);
    if (nativeOptions != 0x1003)
      option("materialFlags", MakeValue(nativeOptions));
    if ((flags >> 16 & 255) != ((1u << indices.size()) - 1))
      option("textureSlotMask", MakeValue(flags >> 16 & 255));
    auto sortGroup = in.Word();
    if (sortGroup != bindings.size())
      option("sortGroup", MakeValue(sortGroup));
    if (!idOverrides.empty())
      option("textureAssetIDs", MakeValue(std::move(idOverrides)));
    Tuple constants(4, Color(0xffffffff));
    size_t konstCount = 0;
    if (flags & 8) {
      auto colors = in.Words();
      konstCount = colors.size();
      Require(colors.size() <= 4, "Prime konst color table exceeds GX capacity");
      if (colors.empty() || colors.back() == UINT32_MAX)
        option("konstColorCount", MakeValue(colors.size()));
      for (size_t i = 0; i < colors.size(); ++i)
        constants.at(i) = Color(colors[i]);
    }
    const u32 dst = in.Half(), src = in.Half();
    if (flags & 1024) {
      auto slot = in.Word();
      if (slot)
        option("indirectTextureSlot", MakeValue(slot));
    }
    auto channels = in.Words();
    Tuple channelOptions;
    for (auto ch : channels)
      channelOptions.push_back(MakeValue(ch & ~0x7807u));
    if (std::ranges::any_of(channelOptions, [](const Value& v) { return AsInteger(v) != 0; }))
      option("channelOptions", MakeValue(std::move(channelOptions)));
    const u32 count = in.Word();
    Require(count <= 16, "invalid GX stage count");
    if (!count && konstCount)
      option("unusedKonstColors",
             MakeValue(Tuple(constants.begin(), constants.begin() + konstCount)));
    Tuple stages, stageOptions;
    for (u32 i = 0; i < count; ++i) {
      u32 rgb = in.Word(), alpha = in.Word(), rgbOp = in.Word(), alphaOp = in.Word();
      u32 reserved = in.Byte();
      stageOptions.push_back(MakeTuple(rgb & ~0xfffffu, alpha & ~0xfffffu, rgbOp & ~0x7ffu,
                                       alphaOp & ~0x7ffu, reserved, 0));
      u32 ka = in.Byte(), kc = in.Byte(), channel = in.Byte();
      auto swaps = MakeTuple(MakeTuple(0, 1, 2, 3), MakeTuple(0, 0, 0, 3), MakeTuple(1, 1, 1, 3),
                             MakeTuple(2, 2, 2, 3));
      stages.push_back(MakeTuple(Combiner(rgb, rgbOp), Combiner(alpha, alphaOp), channel,
                                 MakeTuple(kc, ka, 0, 0, Tuple(4, Color(0)), constants, swaps)));
    }
    size_t stageIndex = 0;
    for (auto& value : stages) {
      auto& order = std::get< Tuple >(value.mData)[2];
      std::get< Tuple >(stageOptions[stageIndex++].mData)[5] = MakeValue(in.Half());
      u32 map = in.Byte(), coord = in.Byte();
      order = MakeTuple(coord, map, order);
    }
    if (std::ranges::any_of(stageOptions, [](const Value& stage) {
          return std::ranges::any_of(AsTuple(stage),
                                     [](const Value& field) { return AsInteger(field) != 0; });
        }))
      option("stageOptions", MakeValue(std::move(stageOptions)));
    auto generators = in.Words();
    Tuple genOptions;
    for (auto gen : generators)
      genOptions.push_back(MakeValue(gen & ~0x3fffu));
    if (std::ranges::any_of(generators, [](u32 gen) {
          return (gen & ~0x3fffu) != ((gen >> 9 & 31) == 30 ? 0x1e8000u : 0x4000u);
        }))
      option("texGenOptions", MakeValue(std::move(genOptions)));
    in.Word(); // Byte length of native UV block.
    static constexpr std::string_view modes[] = {"ViewRelativeProjectionNoTranslation",
                                                 "ViewRelativeProjection",
                                                 "UVScroll",
                                                 "UVRotation",
                                                 "HorizontalFilmstrip",
                                                 "VerticalFilmstrip",
                                                 "ModelRelativeProjection",
                                                 "CylinderEnvironment"};
    static constexpr u32 parameters[] = {0, 0, 4, 2, 4, 4, 0, 2};
    Tuple animations, slots, attributes;
    const u32 animationCount = in.Word();
    for (u32 i = 0; i < animationCount; ++i) {
      auto mode = in.Word();
      Require(mode < std::size(modes), "unsupported Prime UV animation mode");
      Tuple args;
      for (u32 j = 0; j < parameters[mode]; ++j)
        args.push_back(MakeValue(std::bit_cast< float >(in.Word())));
      animations.push_back(
          MakeTuple(std::format("Animation{}", i), std::string(modes[mode]), args));
    }
    Require(in.Done(), "unexpected bytes in Prime material");
    for (auto gen : generators) {
      u32 matrix = gen >> 9 & 31;
      Require(matrix == 30 || (matrix % 3 == 0 && matrix / 3 < animationCount),
              "invalid Prime UV matrix");
      slots.push_back(MakeTuple(gen & 15, gen >> 4 & 31,
                                matrix == 30 ? Value(nullptr)
                                             : MakeValue(std::format("Animation{}", matrix / 3))));
    }
    for (u32 i = 0; i < 12; ++i) {
      auto mode = vat >> (i * 2) & 3;
      if (mode) {
        auto attr = i == 0   ? "Position"
                    : i == 1 ? "Normal"
                    : i < 4  ? std::format("Color{}", i - 2)
                             : std::format("TexCoord{}", i - 4);
        const bool shortUv = i == 4 && (flags & 0x2000);
        attributes.push_back(MakeTuple(std::string(attr), mode, i == 1 ? 0 : 1,
                                       i == 2 || i == 3 ? 5
                                       : shortUv        ? 2
                                                        : 4,
                                       shortUv ? 15 : 0));
      }
    }
    const auto white = Color(0xffffffff), black = Color(0xff);
    Tuple light;
    for (size_t i = 0; i < channels.size(); ++i) {
      auto state = channels[i];
      light.push_back(MakeTuple(4 + i, state >> 1 & 1, state >> 2 & 1, state & 1 ? 255 : 0,
                                state >> 11 & 3, state >> 13 & 3, MakeTuple(black, black),
                                MakeTuple(white, white)));
    }
    auto pixel = MakeTuple(true, true, false, 2,
                           MakeTuple(flags & 0x20 ? 6 : 7, flags & 0x20 ? 64 : 0, 0, 7, 0),
                           MakeTuple(1, src, dst, 0),
                           MakeTuple(0, 0, 1, 0, 1, black, false, 0, Tuple(10, MakeValue(0))),
                           MakeTuple(true, 3, bool(flags & 0x80), false));
    Document tev;
    tev.mTypeName = "chirp_material";
    auto& s = tev.mSections.emplace_back();
    s.mName = "materials";
    AddRow(s, MakeFields(std::format("GX {} stage", count), stages, Tuple{}, Tuple{}, Tuple{},
                         light, Tuple{}, pixel));
    std::ostringstream rendered;
    WriteDocument(rendered, tev);
    auto [it, first] = programs.try_emplace(rendered.str(),
                                            folder + std::format("/TEV {}.chirm", bindings.size()));
    if (first)
      save(it->second, tev);
    Field(binding, "TEV", MakeValue(it->second));
    Field(binding, "textures", MakeValue(paths));
    Field(binding, "VAT", MakeValue(attributes));
    Field(binding, "TCG", MakeValue(animations));
    Field(binding, "uvSlots", MakeValue(slots));
    if (!options.empty())
      Field(binding, "primeOptions", MakeValue(std::move(options)));
    auto filename = name;
    for (char& c : filename)
      if (!(std::isalnum(static_cast< unsigned char >(c)) || c == ' ' || c == '-' || c == '_'))
        c = '_';
    auto path = folder + std::format("/{} {}.chirm", bindings.size(), filename);
    save(path, binding);
    bindings.push_back(MakeValue(path));
  }
  auto doc = RetroDocument("retro_material_set");
  Field(doc, "materials", MakeValue(bindings));
  save(folder + "/" + setName + ".chirm", doc);
}
} // namespace retro
