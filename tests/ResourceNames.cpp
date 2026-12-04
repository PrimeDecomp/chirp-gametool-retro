#include "retro/ResourceNames.hpp"
#include "libchirp/ChirpTemporaryFolder.hpp"
#include "retro/AssetPools.hpp"
#include "retro/ResourceExport.hpp"
#include <fstream>

namespace {
struct ConstantHash {
  size_t operator()(const std::string&) const { return 0; }
};
} // namespace

int main(int argc, char** argv) {
  if (argc != 2)
    return 1;
  chirp::ChirpTemporaryFolder root(argv[1]);
  const auto path = root.GetPath() / "names.json";
  std::ofstream(path) << R"({"$/Art/A.txtr":"0012abcd","$/Art/B.txtr":"000000000012abcd",
                             "$/A":"00000001","$/B":"00000001"})";
  retro::CResourceNames names(path);
  if (names.Find("0x0012ABCD") != "Art/A.txtr" || names.Find("000000000012ABCD") != "Art/B.txtr" ||
      names.Find("00000002"))
    return 1;
  try {
    names.Find("00000001");
    return 1;
  } catch (const std::runtime_error&) {
  }
  if (retro::ResourceHash({}) != 0xef46db3751d8e999ull ||
      retro::PrimeAssetId(
          std::string("$/Characters/Samus/cooked/Samus_elevator_1_cinematic.acs")) != 0x77289a4au)
    return 1;
  retro::CResourceExportPool resources(+[](std::span< const u8 >) { return u64(0); });
  auto load = [](const retro::SObjectTag& tag) { return std::vector< u8 >{u8(tag.id % 2)}; };
  auto first = resources.Resolve({"ANIM", 1}, load, nullptr);
  auto second = resources.Resolve({"ANIM", 2}, load, nullptr);
  auto same = resources.Resolve({"ANIM", 3}, load, nullptr);
  auto otherType = resources.Resolve({"EVNT", 1}, load, nullptr);
  if (first.document == second.document || first.document != same.document ||
      first.document == otherType.document || std::get< u32 >(same.identity) != 3)
    return 1;
  retro::CAssetPool< std::string, ConstantHash > pool;
  auto a = pool.Intern("A", "first");
  auto b = pool.Intern("B", "second");
  return a != b && *b == "second" && a == pool.Intern("A", "first") ? 0 : 1;
}
