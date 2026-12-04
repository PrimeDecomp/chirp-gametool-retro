#include "Sections.hpp"

#include <format>
#include <map>

namespace retro {

fs::path ResolveProjectPath(const fs::path& projectRoot, const std::string& value) {
  if (value.starts_with("$/")) {
    auto path = fs::weakly_canonical(projectRoot / value.substr(2));
    auto relative = path.lexically_relative(fs::weakly_canonical(projectRoot));
    Require(!relative.empty() && *relative.begin() != "..", "path escapes project root");
    return path;
  }
  fs::path path(value);
  Require(path.is_absolute(), "expected an absolute or $/ path");
  return path;
}

namespace {
std::string MakeImageName(const std::string& name) {
  std::string result = "tex-";
  for (unsigned char character : name) {
    if ((character >= 'A' && character <= 'Z') || (character >= 'a' && character <= 'z') ||
        (character >= '0' && character <= '9') || character == '-' || character == '_') {
      result += char(character);
    } else {
      result += std::format("~{:02x}", character);
    }
  }
  return result;
}

std::pair< u16, u16 > DetectGeneratedLevels(const gx::ChirpTexture& texture) {
  if (texture.GetGeneratedMipMask())
    return {texture.GetGeneratedMipMask(), texture.GetRootMipMask()};
  const u16 previous = texture.FindRegenerableMipLevels();
  const u16 root = texture.FindRegenerableMipLevels(gx::ChirpTexture::MipSource::Root) & ~previous;
  return {u16(previous | root), root};
}
} // namespace

void ConsumeTextures(binary::ChirpBinaryTextures& destination, const Section& input,
                     const fs::path& projectRoot) {
  for (auto& row : input.mRows) {
    const auto& fields = row.mFields;
    const auto& name = AsString(fields[0]);
    const auto width = AsInteger(fields[1]);
    const auto height = AsInteger(fields[2]);
    const auto paletteEntries = AsInteger(fields[3]);
    const auto mipCount = AsInteger(fields[4]);
    const auto format = AsEnum< gx::TexFmt >(fields[5], "TexFmt");
    const auto paletteFormat = AsEnum< gx::PaletteFmt >(fields[6], "PaletteFmt");
    const auto wrapS = AsEnum< gx::TexWrapMode >(fields[7], "TexWrapMode");
    const auto wrapT = AsEnum< gx::TexWrapMode >(fields[8], "TexWrapMode");
    const auto minFilter = AsEnum< gx::TexFilter >(fields[9], "TexFilter");
    const auto magFilter = AsEnum< gx::TexFilter >(fields[10], "TexFilter");
    const auto anisotropy = AsEnum< gx::Anisotropy >(fields[11], "Anisotropy");
    const bool biasClamp = AsBool(fields[12]);
    const bool edgeLod = AsBool(fields[13]);
    const float minLod = AsFloat(fields[14]);
    const float maxLod = AsFloat(fields[15]);
    const float lodBias = AsFloat(fields[16]);

    auto* texture = destination.CreateTexture(name, width, height, format, paletteFormat, mipCount,
                                              wrapS, wrapT, minFilter, magFilter, anisotropy,
                                              minLod, maxLod, lodBias, biasClamp, edgeLod);
    Require(texture, "duplicate texture name");
    if (const auto* file = std::get_if< std::string >(&fields[17].mData)) {
      texture->ImportImage(ResolveProjectPath(projectRoot, *file), paletteEntries);
      const auto [generated, root] = DetectGeneratedLevels(*texture);
      texture->SetGeneratedMipMask(generated, root);
    } else {
      gx::ChirpTexture::MipImagePaths paths;
      u16 rootMask = 0;
      for (const auto& level : AsTuple(fields[17])) {
        const auto* source = std::get_if< std::string >(&level.mData);
        if (source && *source == "root")
          rootMask |= u16(1u << paths.size());
        if (std::holds_alternative< std::nullptr_t >(level.mData) ||
            (source && (*source == "root" || *source == "previous")))
          paths.emplace_back();
        else
          paths.emplace_back(ResolveProjectPath(projectRoot, AsString(level)));
      }
      texture->ImportMipImages(paths, paletteEntries, rootMask);
    }
  }
}

void ProduceTextures(binary::ChirpBinaryTextures& source, Section& output,
                     const fs::path& projectRoot, std::vector< SImageOutput >& images) {
  std::map< std::string, gx::ChirpTexture* > textures;
  for (auto& [name, texture] : source.GetTextures()) {
    textures.emplace(name, texture.get());
  }
  for (auto& [name, texture] : textures) {
    const fs::path relative =
        fs::path("textures") /
        (MakeImageName(name) + (texture->GetFormat() == gx::TexFmt::CMPR ? ".dds" : ".tga"));
    auto reference = "$/" + relative.generic_string();
    const auto [mask, rootMask] = DetectGeneratedLevels(*texture);
    Value files(reference);
    if (mask) {
      Tuple levels;
      for (unsigned i = 0; i < texture->GetMipCount(); ++i) {
        if (mask & (1u << i)) {
          levels.emplace_back(std::string(rootMask & (1u << i) ? "root" : "previous"));
          continue;
        }
        const auto file = i == 0 ? relative
                                 : relative.parent_path() / relative.stem() /
                                       std::format("mip-{:02}{}", i, relative.extension().string());
        const auto path = "$/" + file.generic_string();
        levels.emplace_back(path);
        images.push_back({texture, ResolveProjectPath(projectRoot, path), i});
      }
      files = MakeValue(std::move(levels));
    } else {
      images.push_back({texture, ResolveProjectPath(projectRoot, reference), {}});
    }
    AddRow(output,
           MakeFields(name, texture->GetWidth(), texture->GetHeight(),
                      texture->GetPaletteData().size() / 2, texture->GetMipCount(),
                      texture->GetFormat(), texture->GetPaletteFormat(), texture->GetWrapS(),
                      texture->GetWrapT(), texture->GetMinFilter(), texture->GetMagFilter(),
                      texture->GetAnisotropy(), texture->GetBiasClamp(), texture->GetEdgeLod(),
                      texture->GetMinLod(), texture->GetMaxLod(), texture->GetLodBias(), files));
  }
}

} // namespace retro
