#include "retro/RetroTexture.hpp"
#include "libchirp/ChirpTemporaryFolder.hpp"
#include "libchirp/libchirp.hpp"
#include "libchirp/section/ChirpBinaryTextures.hpp"
#include "retro/Adapters.hpp"

#include <algorithm>
#include <fstream>
#include <sstream>

namespace {
namespace fs = std::filesystem;
void Check(bool ok, const char* message) {
  if (!ok)
    throw std::runtime_error(message);
}

void TestPrimeTxtr(const fs::path& work) {
  using namespace chirp::gx;
  chirp::ChirpTemporaryFolder dir(work);
  const auto& root = dir.GetPath();
  ChirpTexture texture("Blocks", 8, 8, TexFmt::CMPR, PaletteFmt::IA8, 1, TexWrapMode::Clamp,
                       TexWrapMode::Clamp, TexFilter::Near, TexFilter::Near, Anisotropy::Aniso_1,
                       0.f, 0.f, 0.f, false, false);
  const std::vector< u8 > block = {0xff, 0xff, 0, 0, 0x1b, 0xe4, 0x55, 0xaa};
  auto& data = texture.GetImageData();
  data.clear();
  for (unsigned i = 0; i < 4; ++i)
    data.insert(data.end(), block.begin(), block.end());
  texture.ExportImage(root / "Blocks.dds");
  std::ofstream(root / "Blocks.chirm")
      << "chirp_texture\n%textures%\ncount 1\n"
         "%{ \"Blocks\", 8, 8, 0, 1, CMPR, IA8, Clamp, Clamp, Near, Near, Aniso_1, "
         "false, false, 0.0, 0.0, 0.0, \"$/Blocks.dds\" }%\n";
  std::ofstream(root / "Short.chirm")
      << "retro_texture\n@retro { CTexture = \"$/Blocks.chirm\" storedImageBytes = 21 }\n";
  const std::string header("\0\0\0\x0a\0\x08\0\x08\0\0\0\x01", 12);
  for (const auto& [name, extent] : {std::pair{"Blocks.chirm", 32}, {"Short.chirm", 21}}) {
    std::ostringstream output;
    retro::CookPrimeTxtr(root / name, root, output);
    Check(output.str() ==
              header + std::string(reinterpret_cast< const char* >(data.data()), extent),
          "incorrect Prime TXTR header or GX payload");
  }
}

void TestEmbeddedPyramid(const fs::path& work) {
  using namespace chirp::gx;
  chirp::ChirpTemporaryFolder dir(work);
  const auto& root = dir.GetPath();
  ChirpTexture texture("Embedded", 8, 8, TexFmt::I8, PaletteFmt::IA8, 4, TexWrapMode::Clamp,
                       TexWrapMode::Clamp, TexFilter::Near, TexFilter::Near, Anisotropy::Aniso_1,
                       0.f, 2.f, 0.f, false, false);
  // The base and 4x4 mip contain black. The authored 2x2 mip has a white first texel.
  // The final black 1x1 is reproducible only from the root.
  texture.GetImageData().resize(160);
  texture.GetImageData()[96] = 0xff;
  texture.ExportImage(root / "Embedded.tga");
  {
    std::ofstream out(root / "Embedded.chirm");
    out << "chirp_texture\n%textures%\ncount 1\n"
           "%{ \"Embedded\", 8, 8, 0, 4, I8, IA8, Clamp, Clamp, Near, Near, Aniso_1, "
           "false, false, 0.0, 2.0, 0.0, \"$/Embedded.tga\" }%\n";
  }
  const auto manifest = root / "manifest.chirm";
  {
    std::ofstream out(manifest);
    out << "retro_texture\n@retro { CTexture = \"$/Embedded.chirm\" }\n";
  }
  auto serialized = retro::Consume(root / "Embedded.chirm", root);
  auto doc = retro::Produce(serialized, root);
  std::ostringstream text;
  retro::WriteDocument(text, doc);
  const auto& levels = std::get< chirp::text::ChirpTextValue::ChirpTextTuple >(
      doc.mSections.front().mRows.front().mFields.back().mData);
  Check(levels.size() == 4 && std::get< std::string >(levels[3].mData) == "root" &&
            std::get< std::string >(levels[1].mData) == "previous" &&
            std::holds_alternative< std::string >(levels[2].mData),
        "incorrect native mip plan");
  const auto roundtrip = root / "round.chirm";
  {
    std::ofstream out(roundtrip);
    out << text.str();
  }
  auto round = retro::Consume(roundtrip, root);
  auto* recovered =
      round.GetSection< chirp::binary::ChirpBinaryTextures >("CTEX")->GetTexture("Embedded");
  Check(recovered->GetGeneratedMipMask() == 10 && recovered->GetRootMipMask() == 8 &&
            recovered->GetImageData() == texture.GetImageData(),
        "explicit mip after a generated level changed");
  texture.GetImageData().resize(97);
  auto shortDoc = retro::DescribeRetroTexture(texture, manifest, root);
  {
    std::ofstream out(manifest);
    retro::WriteDocument(out, shortDoc);
  }
  auto rebuilt = retro::LoadRetroTexture(manifest, root);
  Check(rebuilt.texture.GetMipCount() == 4 &&
            rebuilt.texture.GetImageData() == texture.GetImageData() &&
            rebuilt.texture.GetImageData().back() == 0xff,
        "stored final 0xFF was lost with partial mip");
}

void Test(const fs::path& root, const fs::path& work) {
  chirp::Init();
  TestEmbeddedPyramid(work);
  TestPrimeTxtr(work);
  retro::SAssetPools pools;
  auto asset = retro::LoadRetroTexture(root / "Checker.chirm", root, pools);
  auto other = retro::LoadRetroTexture(root / "Detail.chirm", root, pools);
  Check(asset.texture.GetWidth() == 8 && asset.texture.GetHeight() == 8 &&
            asset.texture.GetMipCount() == 4,
        "wrong index image");
  Check(asset.palette && asset.palette->GetWidth() == 4 && asset.palette->GetHeight() == 2,
        "wrong palette dimensions");
  Check(other.palette && asset.palette == other.palette && pools.palettes.Size() == 1,
        "shared palette mismatch");
  Check(asset.texture.GetPaletteData().empty() &&
            asset.GetPaletteData() == std::vector< u8 >{0, 0, 0xf8, 0, 0x07, 0xe0, 0, 0x1f, 0xff,
                                                        0xe0, 0x07, 0xff, 0xf8, 0x1f, 0xff, 0xff},
        "incorrect palette entry order or source");
  const auto& bytes = asset.texture.GetImageData();
  Check(bytes.size() == 128 && bytes[0] == 0x01 && bytes[32] == 0x76 && bytes[64] == 0x75 &&
            bytes[96] == 0x70,
        "incorrect authored or generated GX index values");

  chirp::ChirpTemporaryFolder out(work);
  const auto path = out.GetPath() / "texture.chirm";
  auto write = [&](std::optional< size_t > length) {
    std::ofstream file(path);
    file << "retro_texture\n@retro {\nCTexture = \"$/textures/Checker.chirm\"\n"
         << "CGraphicsPalette = \"$/palettes/Shared.chirm\"\n";
    if (length)
      file << "storedImageBytes = " << *length << '\n';
    file << "}\n";
  };
  for (size_t length : {0, 32, 35, 101}) {
    write(length);
    auto truncated = retro::LoadRetroTexture(path, root);
    Check(truncated.texture.GetImageData().size() == length &&
              truncated.texture.GetMipCount() == 4 &&
              std::equal(truncated.texture.GetImageData().begin(),
                         truncated.texture.GetImageData().end(), bytes.begin()),
          "partial GX mip was padded or changed");
    for (auto order : {athena::Endian::Big, athena::Endian::Little}) {
      auto binary = retro::Consume(path, root);
      chirp::binary::ChirpBinaryIOOptions options;
      options.SetEndianness(order);
      const auto encoded = out.GetPath() / "texture.chirb";
      Check(binary.Export(encoded, options), "cannot export references");
      chirp::binary::ChirpBinary recovered;
      Check(recovered.Import(encoded, options), "cannot import references");
      auto document = retro::Produce(recovered, root);
      Check(document.mTypeName == "retro_texture", "incorrect factory");
      {
        std::ofstream file(path);
        retro::WriteDocument(file, document);
      }
      auto round = retro::LoadRetroTexture(path, root);
      Check(round.texture.GetImageData() == truncated.texture.GetImageData(),
            "round trip lost stored extent");
    }
  }
}
} // namespace

int main(int argc, char** argv) {
  if (argc != 3)
    return 1;
  try {
    Test(argv[1], argv[2]);
    return 0;
  } catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
  }
}
