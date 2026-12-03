#include "Sections.hpp"

#include <format>
#include <map>

namespace retro {
namespace {

fs::path ResolveImagePath(const fs::path& projectRoot, const std::string& value) {
  if (value.starts_with("$/")) {
    auto path = fs::weakly_canonical(projectRoot / value.substr(2));
    auto relative = path.lexically_relative(fs::weakly_canonical(projectRoot));
    Require(!relative.empty() && *relative.begin() != "..", "texture path escapes project root");
    return path;
  }
  fs::path path(value);
  Require(path.is_absolute(), "texture requires an absolute or $/ path");
  return path;
}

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
    texture->ImportImage(ResolveImagePath(projectRoot, AsString(fields[17])), paletteEntries);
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
    images.push_back({texture, ResolveImagePath(projectRoot, reference)});
    AddRow(output, MakeFields(name, texture->GetWidth(), texture->GetHeight(),
                              texture->GetPaletteData().size() / 2, texture->GetMipCount(),
                              texture->GetFormat(), texture->GetPaletteFormat(),
                              texture->GetWrapS(), texture->GetWrapT(), texture->GetMinFilter(),
                              texture->GetMagFilter(), texture->GetAnisotropy(),
                              texture->GetBiasClamp(), texture->GetEdgeLod(), texture->GetMinLod(),
                              texture->GetMaxLod(), texture->GetLodBias(), reference));
  }
}

} // namespace retro
