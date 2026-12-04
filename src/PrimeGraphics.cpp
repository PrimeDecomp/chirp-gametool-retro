#include "PrimeProject.hpp"
#include <athena/MemoryReader.hpp>

namespace retro {
// Prime CMDL material sets begin with the resource IDs used by that set.
std::vector< SObjectTag > PrimeModelTextures(std::span< const u8 > bytes) {
  auto word = [&](size_t offset) {
    Require(offset <= bytes.size() && bytes.size() - offset >= 4, "truncated CMDL");
    athena::io::MemoryReader in(bytes.data() + offset, 4);
    return in.readUint32Big();
  };
  Require(word(0) == 0xdeadbabe && word(4) == 2, "unsupported Prime CMDL revision");
  u32 sections = word(36), sets = word(40);
  Require(sections <= (bytes.size() - 44) / 4 && sets <= sections, "invalid CMDL section table");
  size_t offset = (44 + size_t(sections) * 4 + 31) & ~size_t(31);
  std::vector< SObjectTag > result;
  for (u32 i = 0; i < sets; ++i) {
    u32 size = word(44 + size_t(i) * 4), count = word(offset);
    Require(size >= 4 && size <= bytes.size() - offset && count <= (size - 4) / 4,
            "invalid CMDL texture table");
    for (u32 j = 0; j < count; ++j)
      result.push_back({"TXTR", word(offset + 4 + size_t(j) * 4)});
    offset += size;
  }
  return result;
}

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
