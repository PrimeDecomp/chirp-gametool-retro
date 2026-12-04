#include "retro/ModelUncooker.hpp"
#include "retro/Adapters.hpp"
#include "retro/PakFactory.hpp"

#include "libchirp/section/ChirpBinaryGeo.hpp"
#include "libchirp/section/ChirpBinarySkin.hpp"
#include "libchirp/section/ChirpBinaryVat.hpp"

#include <bit>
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

void Short(std::vector< u8 >& bytes, u16 value) {
  bytes.push_back(u8(value >> 8));
  bytes.push_back(u8(value));
}
void Word(std::vector< u8 >& bytes, u32 value) {
  Short(bytes, u16(value >> 16));
  Short(bytes, u16(value));
}
void Bounds(std::vector< u8 >& bytes, float minX = 0, float maxX = 1) {
  for (float v : {minX, 0.f, 0.f, maxX, 1.f, 1.f})
    Word(bytes, std::bit_cast< u32 >(v));
}
std::vector< u8 > Octree(u32 upperMask) {
  std::vector< u8 > bytes{'A', 'R', 'O', 'T'};
  for (u32 v : {1u, 3u, 2u, 3u})
    Word(bytes, v);
  Bounds(bytes);
  bytes.resize(64);
  // Both groups at the root. One group per leaf on either side of X = 0.5.
  for (u32 v : {3u, 1u, upperMask, 0u, 8u, 12u})
    Word(bytes, v);
  for (u16 v : {0, 1, 1, 2, 1, 0, 2, 0})
    Short(bytes, v);
  return bytes;
}
retro::CMreaSpatialIndex WorldIndex(bool echoes, u32 upperMask = 2, bool differentFlags = false,
                                    bool disjointBounds = false) {
  const std::array< u32, 2 > flags{1, differentFlags ? 2u : 1u};
  const auto tree = Octree(upperMask);
  if (!echoes)
    return retro::CMreaSpatialIndex::ReadPrime(tree, flags);
  std::vector< u8 > boxes;
  Word(boxes, 3);
  Bounds(boxes);
  for (u16 v : {65535, 65535, 1, 65535})
    Short(boxes, v);
  for (u16 i = 0; i < 2; ++i) {
    Bounds(boxes, i && disjointBounds ? .75f : 0.f, 1.f);
    for (u16 v : std::array< u16, 4 >{i, 0, 65535, i ? u16(65535) : u16(2)})
      Short(boxes, v);
  }
  const std::array< u8, 6 > ids0{0, 1, 0, 0, 0, 0}, ids1{0, 1, 0, 0, 0, 1},
      lookup{0, 1, 0, 1, 0, 0};
  const std::array< retro::SMreaGroupTables, 2 > tables{{{ids0, lookup}, {ids1, lookup}}};
  return retro::CMreaSpatialIndex::ReadEchoes(tree, flags, tables, boxes);
}
void CheckWorldJoins() {
  auto area = [](retro::CMreaSpatialIndex index) {
    auto model = Panel(true);
    model.surfaces[0].mrea = retro::SMreaSurface{0, 0};
    model.surfaces[1].mrea = retro::SMreaSurface{1, 0};
    model.spatialIndex = std::move(index);
    return model;
  };
  auto count = [](retro::SCookedModel model) {
    auto result = retro::UncookModel(std::move(model));
    return result.GetSection< binary::ChirpBinaryGeo >(kGeometry)->GetMeshes().size();
  };
  for (bool echoes : {false, true}) {
    auto index = WorldIndex(echoes);
    Check(!index.SupportsJoin({0, 0}, {1, 0}, {.25f, .5f, 0}),
          "parent-node membership used as proof");
    Check(count(area(std::move(index))) == 1, "missed split on a shared leaf boundary");
    Check(count(area(WorldIndex(echoes, 0))) == 2, "merged without leaf membership");
    Check(count(area(WorldIndex(echoes, 2, true))) == 2, "merged different visor flags");
    for (float gap : {0.000001f, 0.0001f}) {
      auto separated = area(WorldIndex(echoes));
      auto& positions = separated.binary.GetSection< binary::ChirpBinaryVat >(kAttributes)
                            ->GetVertexAttribute(Attr::Position)
                            ->GetData();
      // Shift the first edge across both the grid cell and octree split plane.
      for (size_t i = 0; i < 3; ++i)
        positions[i][0] -= gap;
      Check(count(std::move(separated)) == (gap < retro::kSurfaceJoinTolerance ? 1 : 2),
            "world model join exceeded or missed its tolerance");
    }
    auto model = area(WorldIndex(echoes));
    model.binary.GetSection< binary::ChirpBinaryGeo >(kGeometry)
        ->GetMeshes()[1]
        ->GetPrimitives()[0][0][0][Attr::TexCoord1] = 1;
    Check(count(std::move(model)) == 2, "merged across incompatible diffuse UVs");
  }
  Check(count(area(WorldIndex(true, 2, false, true))) == 2, "ignored surface group bounds");
}
void WritePanel(const fs::path& root, bool world) {
  chirp::FourCC type(world ? "MREA" : "CMDL");
  retro::CResourceDecoders decoders;
  decoders.RegisterModel(type, [world](const auto&, auto, const auto&) {
    auto panel = Panel(world);
    if (world) {
      panel.surfaces[0].mrea = retro::SMreaSurface{0, 0};
      panel.surfaces[1].mrea = retro::SMreaSurface{1, 0};
      panel.spatialIndex = WorldIndex(true);
    }
    return panel;
  });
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
  CheckWorldJoins();
  WritePanel(argv[1], false);
  WritePanel(argv[1], true);
  auto checkSplit = [](retro::SCookedModel model) {
    auto result = retro::UncookModel(std::move(model));
    Check(result.GetSection< binary::ChirpBinaryGeo >(kGeometry)->GetMeshes().size() == 2,
          "joined incompatible surfaces");
  };
  for (bool rigid : {false, true}) {
    auto separated = Panel(rigid);
    auto& positions = separated.binary.GetSection< binary::ChirpBinaryVat >(kAttributes)
                          ->GetVertexAttribute(Attr::Position)
                          ->GetData();
    for (size_t i = 3; i < 6; ++i)
      positions[i][2] = 0.0001f;
    checkSplit(std::move(separated));
    auto pointContact = Panel(rigid);
    pointContact.binary.GetSection< binary::ChirpBinaryVat >(kAttributes)
        ->GetVertexAttribute(Attr::Position)
        ->GetData()[4][2] = 0.25f;
    checkSplit(std::move(pointContact));
  }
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
