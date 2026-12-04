#include "retro/ModelUncooker.hpp"
#include "retro/Adapters.hpp"
#include "retro/PakFactory.hpp"

#include "libchirp/section/ChirpBinaryGeo.hpp"
#include "libchirp/section/ChirpBinarySkin.hpp"
#include "libchirp/section/ChirpBinaryVat.hpp"

#include <fstream>
#include <stdexcept>

namespace {
namespace gx = chirp::gx;
namespace binary = chirp::binary;
namespace fs = std::filesystem;
using Attr = gx::VtxAttribute;
using Type = gx::VtxAttributeType;
using Size = gx::VtxComponentSize;
constexpr chirp::FourCC kGeometry("CGEO"), kAttributes("CVAT"), kSkin("CSKN");

void Check(bool ok, const char* message) {
  if (!ok)
    throw std::runtime_error(message);
}

retro::SCookedModel Panel(bool world) {
  retro::SCookedModel result;
  result.rigid = world;
  result.surfaces = {{0, 1, 1, 0}, {1, 1, 1, 0}};
  result.baseMaterials = {{31, 52}, {31, 52}};
  result.packedLightmapUVs = {{{8192, 16384}}, {{24576, 16384}}};
  auto* vat = result.binary.CreateSection< binary::ChirpBinaryVat >(kAttributes);
  auto* pos =
      vat->CreateVertexAttribute(Attr::Position, Size::PositionXyz, gx::VtxComponentType::Float);
  pos->GetData() = {{0, 0, 0, 0}, {1, 0, 0, 0}, {1, 1, 0, 0},
                    {0, 0, 0, 0}, {1, 1, 0, 0}, {0, 1, 0, 0}};
  auto* uv =
      vat->CreateVertexAttribute(Attr::TexCoord1, Size::TexCoordSt, gx::VtxComponentType::Float);
  uv->GetData() = {{0, 0, 0, 0}, {1, 0, 0, 0}, {1, 1, 0, 0}, {0, 1, 0, 0}};
  if (!world) {
    auto* skin = result.binary.CreateSection< binary::ChirpBinarySkin >(kSkin);
    for (int i = 0; i < 6; ++i)
      skin->CreateSkinBinding()->AddBinding(0, 1);
    skin->AddInverseBindMatrix({1, 0, 0, 0}, {0, 1, 0, 0}, {0, 0, 1, 0});
  }
  auto* geo = result.binary.CreateSection< binary::ChirpBinaryGeo >(kGeometry);
  const std::array< u16, 6 > diffuse{0, 1, 2, 0, 2, 3};
  for (u16 side = 0; side < 2; ++side) {
    auto* mesh =
        geo->CreateMesh(side ? "Upper" : "Lower", std::to_string(side), {0, 0, 0}, {1, 1, 0});
    mesh->EnableVertexAttribute(Attr::Position, side ? Type::Index16 : Type::Index8);
    mesh->EnableVertexAttribute(Attr::TexCoord0, Type::Index16);
    mesh->EnableVertexAttribute(Attr::TexCoord1, Type::Index16);
    auto& triangle = mesh->CreatePrimitive().emplace_back();
    for (u16 j = 0; j < 3; ++j) {
      u16 i = side * 3 + j;
      triangle[j] = {{Attr::Position, i}, {Attr::TexCoord0, side}, {Attr::TexCoord1, diffuse[i]}};
    }
  }
  return result;
}

void WritePanel(const fs::path& root, bool world) {
  chirp::FourCC type(world ? "MREA" : "CMDL");
  retro::CResourceDecoders decoders;
  decoders.RegisterModel(type, [world](const auto&, auto, const auto&) { return Panel(world); });
  auto value = (*decoders.Find(type))({type, 1}, {}, {});
  auto model = std::any_cast< std::shared_ptr< binary::ChirpBinary > >(value);
  auto& meshes = model->GetSection< binary::ChirpBinaryGeo >(kGeometry)->GetMeshes();
  Check(meshes.size() == 1, "expected a joined panel");
  const auto& p = meshes[0]->GetPrimitives();
  Check(p.size() == 2 && p[0][0][0].at(Attr::Position) == p[1][0][0].at(Attr::Position) &&
            p[0][0][2].at(Attr::Position) == p[1][0][1].at(Attr::Position),
        "shared edge lost");
  Check(p[0][0][0].at(Attr::TexCoord0) != p[1][0][0].at(Attr::TexCoord0), "lightmap seam lost");
  auto doc = retro::Produce(*model, root);
  chirp::text::ChirpTextDocument::UserData options;
  options.mNamespaceName = "retro";
  using Value = chirp::text::ChirpTextValue;
  options.mFields.push_back(
      {"materialSets", Value(Value::ChirpTextTuple{Value(std::string("$/Pages.chirm"))}), {}});
  doc.mUserData.push_back(options);
  std::ofstream file(root / (world ? "World.chirm" : "Model.chirm"));
  retro::WriteDocument(file, doc);
  Check(bool(file), "failed to write CHIRM");
}
} // namespace
int main(int argc, char** argv) {
  if (argc != 2)
    return 2;
  fs::create_directories(argv[1]);
  WritePanel(argv[1], false);
  WritePanel(argv[1], true);
  auto checkSplit = [](retro::SCookedModel model) {
    auto result = retro::UncookModel(std::move(model));
    Check(result.GetSection< binary::ChirpBinaryGeo >(kGeometry)->GetMeshes().size() == 2,
          "joined incompatible surfaces");
  };
  auto material = Panel(true);
  material.baseMaterials[1][1]++;
  checkSplit(std::move(material));
  auto world = Panel(true);
  world.surfaces[1].drawSpace = 1;
  checkSplit(std::move(world));
  auto skin = Panel(false);
  skin.binary.GetSection< binary::ChirpBinarySkin >(kSkin)->GetBinding(3)->AddBinding(1, 0.5f);
  checkSplit(std::move(skin));
}
