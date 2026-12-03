#include "Sections.hpp"

namespace retro {
namespace {
fs::path Source(const fs::path& root, const std::string& value) {
  if (value.starts_with("$/")) {
    auto path = fs::weakly_canonical(root / value.substr(2));
    auto relative = path.lexically_relative(fs::weakly_canonical(root));
    Require(!relative.empty() && *relative.begin() != "..", "texture path escapes project root");
    return path;
  }
  fs::path path(value);
  Require(path.is_absolute(), "texture requires an absolute or $/ path");
  return path;
}
std::string ImageName(const std::string& name) {
  std::string result = "tex-";
  for (unsigned char c : name) {
    if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-' ||
        c == '_')
      result += char(c);
    else
      result += std::format("~{:02x}", c);
  }
  return result;
}
} // namespace
void ConsumeTextures(binary::ChirpBinaryTextures& dest, const Section& input,
                     const fs::path& root) {
  for (auto& row : input.mRows) {
    auto& f = row.mFields;
    auto* tex = dest.CreateTexture(
        String(f[0]), Int(f[1]), Int(f[2]), Enum< gx::TexFmt >(f[5], "TexFmt"),
        Enum< gx::PaletteFmt >(f[6], "PaletteFmt"), Int(f[4]),
        Enum< gx::TexWrapMode >(f[7], "TexWrapMode"), Enum< gx::TexWrapMode >(f[8], "TexWrapMode"),
        Enum< gx::TexFilter >(f[9], "TexFilter"), Enum< gx::TexFilter >(f[10], "TexFilter"),
        Enum< gx::Anisotropy >(f[11], "Anisotropy"), Float(f[14]), Float(f[15]), Float(f[16]),
        Bool(f[12]), Bool(f[13]));
    Require(tex, "duplicate texture name");
    tex->ImportImage(Source(root, String(f[17])), Int(f[3]));
  }
}
void ProduceTextures(binary::ChirpBinaryTextures& source, Section& output, const fs::path& root,
                     std::vector< ImageOutput >& images) {
  std::map< std::string, gx::ChirpTexture* > textures;
  for (auto& [name, tex] : source.GetTextures())
    textures.emplace(name, tex.get());
  for (auto& [name, tex] : textures) {
    const fs::path relative =
        fs::path("textures") /
        (ImageName(name) + (tex->GetFormat() == gx::TexFmt::CMPR ? ".dds" : ".tga"));
    auto reference = "$/" + relative.generic_string();
    images.emplace_back(tex, Source(root, reference));
    AddRow(output,
           Fields(name, tex->GetWidth(), tex->GetHeight(), tex->GetPaletteData().size() / 2,
                  tex->GetMipCount(), tex->GetFormat(), tex->GetPaletteFormat(), tex->GetWrapS(),
                  tex->GetWrapT(), tex->GetMinFilter(), tex->GetMagFilter(), tex->GetAnisotropy(),
                  tex->GetBiasClamp(), tex->GetEdgeLod(), tex->GetMinLod(), tex->GetMaxLod(),
                  tex->GetLodBias(), reference));
  }
}
} // namespace retro
