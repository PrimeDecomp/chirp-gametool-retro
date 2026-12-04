#include "retro/PakFactory.hpp"

#include <iostream>
#include <stdexcept>

namespace {
using namespace retro;
constexpr chirp::FourCC kSkin("CSKR");
constexpr chirp::FourCC kSkeleton("CINF");

void Check(bool condition, std::string_view description) {
  if (!condition)
    throw std::runtime_error(std::string(description));
}

void CheckArchive(const std::filesystem::path& disc, const char* archive, const PakReader& reader,
                  PakDecompressor decompress, u64 id,
                  std::shared_ptr< const CResourceDecoders > decoders, int marker) {
  auto factory = std::make_shared< CPakFactory >(std::move(decoders));
  factory->AddPak(OpenDiscPak(disc, archive), reader, std::move(decompress));
  CObjectPool pool(factory, std::make_shared< const std::any >(42));
  IObjectStore& store = pool;
  const SObjectTag skin{kSkin, id}, skeleton{kSkeleton, 2};
  Check(&store.GetFactory() == factory.get() && store.HasObject(skin) && !store.ObjectIsLive(skin),
        "fresh pool");
  Check(!store.GetObj("Missing").HasReference(), "missing name");
  auto a = store.GetObj("Panel"), b = store.GetObj(skin);
  Check(a.GetTag() == skin && !a.IsLoaded(), "lazy name resolution");
  std::string expected;
  for (unsigned i = 0; i < 20; ++i)
    expected += "panel skin weights\n";
  Check(std::any_cast< const std::string& >(a.GetObj()) == expected, "decoded resource");
  Check(&a.GetObj() == &b.GetObj() && store.ObjectIsLive(skin), "shared resource");
  store.Flush();
  a.Unlock();
  Check(b.IsLoaded(), "other token holds resource");
  b.Unlock();
  Check(!store.ObjectIsLive(skin), "last unlock releases resource");
  auto raw = std::any_cast< int >(
      store.GetObj(skeleton, std::make_shared< const std::any >(marker)).GetObj());
  Check(raw == marker, "title-specific override or transferred parameters");
  auto data = factory->ReadResource(skeleton);
  Check(data.size() >= 4 && data[0] == 0 && data[1] == 255 && data[2] == 255 && data.back() == 255,
        "uncompressed PAK padding");
}

void Test(const std::filesystem::path& disc) {
  auto common = std::make_shared< CResourceDecoders >();
  common->Register(kSkin,
                   [](const auto&, std::span< const u8 > data, const CVParamTransfer& params) {
                     Check(params && std::any_cast< int >(*params) == 42, "default transfer");
                     return std::string(data.begin(), data.end());
                   });
  common->Register(kSkeleton, [](const auto&, auto, const auto&) { return 1; });
  auto echoes = std::make_shared< CResourceDecoders >(common);
  echoes->Register(kSkeleton, [](const auto&, auto, const CVParamTransfer& params) {
    return std::any_cast< int >(*params);
  });
  Check(echoes->Find(kSkin) == common->Find(kSkin) &&
            echoes->Find(kSkeleton) != common->Find(kSkeleton),
        "shared decoder registration");
  CheckArchive(disc, "Prime.pak", ReadPak35, DecompressZlib, 1, common, 1);
  CheckArchive(disc, "Echoes.pak", ReadPak35, DecompressLzo, 1, echoes, 2);
  CheckArchive(disc, "Corruption.pak", ReadPakV2, DecompressCmpd, 0x535543fe00000001, common, 1);

  auto source = OpenDiscPak(disc, "Prime.pak");
  auto factory = std::make_shared< CPakFactory >(common);
  auto reader = [](const IPakSource& input) {
    SPakDirectory result;
    result.entries.push_back({{kSkeleton, 99}, input.Size() - 1, 1, 9});
    return result;
  };
  factory->AddPak(source, reader, [](const SPakEntry& e, std::span< const u8 > bytes) {
    Check(e.compression == 9 && bytes.size() == 1, "replacement compression scheme");
    return std::vector< u8 >{42};
  });
  Check(factory->ReadResource({kSkeleton, 99}) == std::vector< u8 >{42},
        "custom archive reader/codec");
}
} // namespace
int main(int argc, char** argv) {
  try {
    if (argc != 2)
      return 1;
    Test(argv[1]);
    return 0;
  } catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
  }
}
