#include "RetroTexture.hpp"
#include "TextureMip.hpp"

#include "libchirp/section/ChirpBinaryUserdata.hpp"

#include <algorithm>
#include <bit>
#include <set>
#include <utility>

namespace retro {
namespace {
constexpr chirp::FourCC kUserdata("CUSR");
constexpr std::string_view kType = "retro_texture";

bool IsIndexed(gx::TexFmt f) {
  return f == gx::TexFmt::C4 || f == gx::TexFmt::C8 || f == gx::TexFmt::C14X2;
}

std::string Reference(const Value& value) {
  auto path = std::get_if< std::string >(&value.mData);
  Require(path && path->find('\0') == std::string::npos &&
              (path->starts_with("$/") || fs::path(*path).is_absolute()),
          "expected an absolute or $/ CHIRM reference");
  return *path;
}

using Members = chirp::SharedChirpKeyValueTuple;
const chirp::ChirpKeyValue* Find(const chirp::ChirpKeyValueTuple& members,
                                 const std::string& name) {
  auto it = members.find(name);
  return it == members.end() ? nullptr : &it->second;
}

gx::ChirpTexture WithMipCount(const gx::ChirpTexture& t, u16 count) {
  gx::ChirpTexture result(t.GetName(), t.GetWidth(), t.GetHeight(), t.GetFormat(),
                          t.GetPaletteFormat(), count, t.GetWrapS(), t.GetWrapT(), t.GetMinFilter(),
                          t.GetMagFilter(), t.GetAnisotropy(), t.GetMinLod(), t.GetMaxLod(),
                          t.GetLodBias(), t.GetBiasClamp(), t.GetEdgeLod());
  result.GetPaletteData() = t.GetPaletteData();
  return result;
}
} // namespace

Document MakeTextureDocument(const STextureReferences& refs) {
  Document doc;
  doc.mTypeName = kType;
  auto& fields = doc.mUserData.emplace_back().mFields;
  doc.mUserData.back().mNamespaceName = "retro";
  fields.push_back({"CTexture", Value(refs.texture), {}});
  if (refs.palette)
    fields.push_back({"CGraphicsPalette", Value(*refs.palette), {}});
  if (!refs.mipmaps.empty()) {
    Tuple mips;
    for (const auto& file : refs.mipmaps)
      mips.push_back(file ? Value(*file) : Value(nullptr));
    fields.push_back({"mipmaps", MakeValue(std::move(mips)), {}});
  }
  if (refs.storedImageBytes)
    fields.push_back({"storedImageBytes", MakeValue(*refs.storedImageBytes), {}});
  return doc;
}

std::vector< u8 > SRetroTexture::GetPaletteData() const {
  if (!palette)
    return {};
  const unsigned width = palette->GetWidth();
  const unsigned height = palette->GetHeight();
  auto& tiled = palette->GetImageData();
  Require(tiled.size() == TextureLevelSize(palette->GetFormat(), width, height),
          "invalid CGraphicsPalette storage");
  std::vector< u8 > entries;
  entries.reserve(size_t(width) * height * 2);
  const auto tilesWide = (width + 3) / 4;
  for (unsigned y = 0; y < height; ++y) {
    for (unsigned x = 0; x < width; ++x) {
      const size_t tile = size_t(y / 4) * tilesWide + x / 4;
      const size_t pos = tile * 32 + ((y % 4) * 4 + x % 4) * 2;
      entries.push_back(tiled[pos]);
      entries.push_back(tiled[pos + 1]);
    }
  }
  return entries;
}

STextureReferences ReadTextureReferences(const Document& document) {
  Require(document.mTypeName == kType && document.mSections.empty() && document.mIncludes.empty() &&
              document.mUserData.size() == 1 &&
              document.mUserData.front().mNamespaceName == "retro" &&
              document.mUserData.front().mChildren.empty(),
          "expected a retro_texture document with one @retro block");
  STextureReferences refs;
  std::set< std::string > seen;
  for (const auto& field : document.mUserData.front().mFields) {
    Require(seen.insert(field.mName).second, "duplicate Retro texture field");
    if (field.mName == "CTexture") {
      refs.texture = Reference(field.mValue);
    } else if (field.mName == "CGraphicsPalette") {
      refs.palette = Reference(field.mValue);
    } else if (field.mName == "storedImageBytes") {
      const auto* count = std::get_if< s64 >(&field.mValue.mData);
      Require(count && std::in_range< u32 >(*count), "invalid storedImageBytes");
      refs.storedImageBytes = size_t(*count);
    } else if (field.mName == "mipmaps") {
      const auto* levels = std::get_if< Tuple >(&field.mValue.mData);
      Require(levels && levels->size() < 16, "expected a tuple of up to 15 mip levels");
      for (const auto& level : *levels) {
        if (std::holds_alternative< std::nullptr_t >(level.mData))
          refs.mipmaps.emplace_back();
        else
          refs.mipmaps.emplace_back(Reference(level));
      }
    } else {
      throw std::runtime_error("unknown Retro texture field " + field.mName);
    }
  }
  Require(!refs.texture.empty(), "missing CTexture CHIRM reference");
  return refs;
}

SRetroTexture ResolveTextureReferences(STextureReferences& refs, const fs::path& root) {
  auto base = LoadTextureComponent(refs.texture, root);
  SRetroTexture result{std::move(base), {}};
  auto& image = result.texture;
  Require(IsIndexed(image.GetFormat()) == refs.palette.has_value(),
          "CGraphicsPalette is required exactly for indexed CTexture inputs");
  if (refs.palette) {
    Require(fs::canonical(ResolveProjectPath(root, refs.texture)) !=
                fs::canonical(ResolveProjectPath(root, *refs.palette)),
            "CTexture and CGraphicsPalette must reference distinct CHIRMs");
    auto palette = LoadTextureComponent(*refs.palette, root);
    const auto format = palette.GetFormat();
    Require(palette.GetMipCount() == 1 &&
                (format == gx::TexFmt::IA8 || format == gx::TexFmt::RGB565 ||
                 format == gx::TexFmt::RGB5A3),
            "CGraphicsPalette requires one IA8, RGB565 or RGB5A3 image");
    const size_t limit = image.GetFormat() == gx::TexFmt::C4   ? 16
                         : image.GetFormat() == gx::TexFmt::C8 ? 256
                                                               : 16384;
    const size_t count = size_t(palette.GetWidth()) * palette.GetHeight();
    Require(count <= limit, "CGraphicsPalette dimensions exceed the CTexture index range");
    image.GetPaletteData().clear();
    result.palette.emplace(std::move(palette));
  }

  // A normal texture CHIRM can already carry an authored pyramid. Compare its
  // levels individually before deciding which references the Retro document needs.
  if (refs.mipmaps.empty() && image.GetMipCount() > 1)
    refs.mipmaps.assign(image.GetMipCount() - 1, refs.texture);
  if (!refs.mipmaps.empty()) {
    unsigned width = image.GetWidth(), height = image.GetHeight();
    Require(refs.mipmaps.size() < std::bit_width(std::max(width, height)),
            "mip plan exceeds texture dimensions");
    auto chain = WithMipCount(image, u16(1 + refs.mipmaps.size()));
    auto& bytes = chain.GetImageData();
    const auto source = std::span< const u8 >(image.GetImageData());
    const auto baseLength = TextureLevelSize(image.GetFormat(), width, height);
    Require(source.size() >= baseLength, "incomplete CTexture source image");
    bytes.assign(source.begin(), source.begin() + baseLength);
    size_t previous = 0;
    for (auto& reference : refs.mipmaps) {
      auto generated =
          GenerateTextureMip(image.GetFormat(), width, height, std::span(bytes).subspan(previous));
      width = std::max(1u, width / 2);
      height = std::max(1u, height / 2);
      previous = bytes.size();
      if (!reference) {
        Require(generated.has_value(), "mip cannot be regenerated from its preceding level");
        bytes.insert(bytes.end(), generated->begin(), generated->end());
        continue;
      }
      std::optional< gx::ChirpTexture > separate;
      std::span< const u8 > authored;
      if (*reference == refs.texture) {
        const auto length = TextureLevelSize(image.GetFormat(), width, height);
        Require(previous <= source.size() && length <= source.size() - previous,
                "missing embedded CTexture mip level");
        authored = source.subspan(previous, length);
      } else {
        separate.emplace(LoadTextureComponent(*reference, root));
        Require(separate->GetWidth() == width && separate->GetHeight() == height &&
                    separate->GetMipCount() == 1 && separate->GetFormat() == image.GetFormat(),
                "authored mip CHIRM has incompatible dimensions or format");
        authored = separate->GetImageData();
      }
      if (generated && std::ranges::equal(*generated, authored))
        reference.reset();
      bytes.insert(bytes.end(), authored.begin(), authored.end());
    }
    image = std::move(chain);
  }
  if (refs.storedImageBytes) {
    Require(*refs.storedImageBytes <= image.GetImageData().size(),
            "storedImageBytes exceeds the GX image size");
    image.GetImageData().resize(*refs.storedImageBytes);
  }
  if (result.palette) {
    const size_t entries = size_t(result.palette->GetWidth()) * result.palette->GetHeight();
    Require(ValidTextureIndices(image, entries),
            "CTexture index exceeds the shared CGraphicsPalette dimensions");
  }
  return result;
}

binary::ChirpBinary ConsumeTextureReferences(STextureReferences refs, const fs::path& root) {
  ResolveTextureReferences(refs, root);
  // CUSR carries references so a palette remains one shared project asset.
  auto fields = std::make_shared< chirp::ChirpKeyValueTuple >();
  auto set = [&](std::string name, const auto& value) {
    fields->try_emplace(name, name).first->second.Set(value);
  };
  set("CTexture", refs.texture);
  if (refs.palette)
    set("CGraphicsPalette", *refs.palette);
  if (refs.storedImageBytes)
    set("storedImageBytes", s64(*refs.storedImageBytes));
  if (!refs.mipmaps.empty()) {
    auto levels = std::make_shared< chirp::ChirpKeyValueTuple >();
    for (size_t i = 0; i < refs.mipmaps.size(); ++i) {
      auto key = std::to_string(i + 1);
      auto& member = levels->try_emplace(key, key).first->second;
      if (refs.mipmaps[i])
        member.Set(*refs.mipmaps[i]);
    }
    set("mipmaps", levels);
  }
  binary::ChirpBinary binary;
  auto& user = binary.CreateSection< binary::ChirpBinaryUserdata >(kUserdata)->GetUserDataRoot();
  auto members = user.Get< Members >().value();
  members->try_emplace(std::string(kType), std::string(kType)).first->second.Set(fields);
  return binary;
}

bool IsRetroTexture(const binary::ChirpBinary& binary) {
  const auto* section = binary.FindSection< binary::ChirpBinaryUserdata >(kUserdata);
  if (!section)
    return false;
  auto root = section->GetUserDataRoot().Get< Members >();
  return root && *root && (*root)->size() == 1 && (*root)->contains(std::string(kType));
}

Document ProduceTextureReferences(binary::ChirpBinary& binary, const fs::path&, std::string_view) {
  auto root = binary.GetSection< binary::ChirpBinaryUserdata >(kUserdata)
                  ->GetUserDataRoot()
                  .Get< Members >()
                  .value();
  auto data = root->at(std::string(kType)).Get< Members >();
  Require(data && *data, "invalid Retro texture references in CUSR");
  auto& fields = **data;
  Require(fields.contains("CTexture"), "missing CTexture in CUSR");
  STextureReferences refs;
  for (const auto& [key, entry] : fields) {
    if (key == "CTexture" || key == "CGraphicsPalette") {
      auto path = entry.Get< std::string >();
      Require(path.has_value(), "invalid component path in CUSR");
      if (key == "CTexture")
        refs.texture = *path;
      else
        refs.palette = *path;
    } else if (key == "storedImageBytes") {
      auto count = entry.Get< s64 >();
      Require(count && std::in_range< u32 >(*count), "invalid storedImageBytes in CUSR");
      refs.storedImageBytes = size_t(*count);
    } else if (key == "mipmaps") {
      auto levels = entry.Get< Members >();
      Require(levels && *levels && (*levels)->size() < 16, "invalid mip plan in CUSR");
      for (size_t i = 0; i < (*levels)->size(); ++i) {
        const auto* level = Find(**levels, std::to_string(i + 1));
        Require(level, "missing mip level in CUSR");
        auto path = level->Get< std::string >();
        Require(path || level->Get< std::nullptr_t >().has_value(),
                "invalid mip reference in CUSR");
        refs.mipmaps.push_back(std::move(path));
      }
    } else {
      throw std::runtime_error("unknown Retro texture CUSR field " + key);
    }
  }
  auto doc = MakeTextureDocument(refs);
  ReadTextureReferences(doc);
  return doc;
}
} // namespace retro
