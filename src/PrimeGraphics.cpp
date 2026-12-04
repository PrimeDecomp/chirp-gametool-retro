#include "PrimeProject.hpp"
#include <athena/MemoryReader.hpp>

namespace retro {
std::optional< Document > ReadPrimeTexture(std::span< const u8 > bytes, const fs::path& root,
                                           const SChildReference& ref) {
  Require(bytes.size() >= 12, "truncated Prime texture");
  athena::io::MemoryReader in(bytes.data(), bytes.size());
  if (in.readUint32Big() != 10)
    return {};
  auto w = in.readUint16Big(), h = in.readUint16Big();
  auto levels = in.readUint32Big();
  Require(w && h && levels && levels <= 16, "invalid Prime CMPR dimensions or mip count");
  auto base = ref.document.substr(0, ref.document.size() - 6);
  auto name = fs::path(base).stem().string(), image = base + ".dds";
  gx::ChirpTexture texture(name, w, h, gx::TexFmt::CMPR, gx::PaletteFmt(0), levels,
                           gx::TexWrapMode(1), gx::TexWrapMode(1), gx::TexFilter(5),
                           gx::TexFilter(1), gx::Anisotropy(0), 0.f, float(levels - 1), 0.f, false,
                           false);
  size_t size = 0;
  for (u32 n = 0; n < levels; ++n)
    size += texture.GetMipByteSize(n);
  Require(bytes.size() >= 12 + size, "truncated CMPR image");
  auto pixels = bytes.subspan(12, size);
  texture.GetImageData().assign(pixels.begin(), pixels.end());
  auto output = ResolveProjectPath(root, image);
  fs::create_directories(output.parent_path());
  Require(!fs::exists(output), "conflicting DDS path " + image);
  texture.ExportImage(output);
  Document doc;
  doc.mTypeName = "chirp_texture";
  auto& section = doc.mSections.emplace_back();
  section.mName = "textures";
  AddRow(section, MakeFields(name, w, h, 0, levels, 14, 0, 1, 1, 5, 1, 0, false, false, 0.f,
                             float(levels - 1), 0.f, image));
  return doc;
}
} // namespace retro
