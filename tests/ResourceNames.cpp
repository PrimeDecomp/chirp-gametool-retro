#include "retro/ResourceNames.hpp"
#include "libchirp/ChirpTemporaryFolder.hpp"
#include "retro/AssetPools.hpp"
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
  retro::CAssetPool< std::string, ConstantHash > pool;
  auto a = pool.Intern("A", "first");
  auto b = pool.Intern("B", "second");
  return a != b && *b == "second" && a == pool.Intern("A", "first") ? 0 : 1;
}
