#include "retro/Adapters.hpp"
#include "retro/MaterialSet.hpp"
#include "retro/ResourceNames.hpp"

#include "libchirp-text/ChirpTextSchema.hpp"
#include "libchirp/ChirpTemporaryFolder.hpp"
#include "libchirp/libchirp.hpp"
#include "libchirp/section/ChirpBinaryGeo.hpp"
#include "libchirp/section/ChirpBinaryTextures.hpp"
#include "libchirp/section/ChirpBinaryVat.hpp"

#include <athena/MemoryReader.hpp>
#include <fstream>
#include <stdexcept>

namespace {
namespace fs = std::filesystem;
namespace gx = chirp::gx;
using Reader = athena::io::MemoryReader;
using Value = chirp::text::ChirpTextValue;
using Tuple = Value::ChirpTextTuple;

void Check(bool ok, std::string_view message) {
  if (!ok)
    throw std::runtime_error(std::string(message));
}

std::vector< u8 > Read(const fs::path& file) {
  std::ifstream stream(file, std::ios::binary);
  Check(bool(stream), "missing fixture");
  return {std::istreambuf_iterator< char >(stream), {}};
}

unsigned Enum(const Value& value, std::string_view type) {
  return chirp::text::FindBinaryEnumValue("chirp_material", type,
                                          std::get< std::string >(value.mData))
      .value();
}

u32 CombinerInputs(const Tuple& fields, std::string_view type) {
  u32 flags = 0;
  for (unsigned i = 0; i < 4; ++i)
    flags |= Enum(fields[i], type) << (5 * i);
  return flags;
}

u32 CombinerOp(const Tuple& fields) {
  return Enum(fields[4], "TevOp") | Enum(fields[5], "TevBias") << 4 |
         Enum(fields[6], "TevScale") << 6 | unsigned(std::get< bool >(fields[7].mData)) << 8 |
         Enum(fields[8], "TevRegId") << 9;
}

void CheckMaterial(Reader& in, const retro::SMaterialBinding& mat, bool echoes,
                   const std::vector< u32 >& textures, const retro::CResourceNames& names) {
  Check(in.readUint32Big() == (echoes ? 0x34082u : 0x31083u), "material flags");
  Check(in.readUint32Big() == mat.textures.size(), "texture binding count");
  for (const auto& ref : mat.textures) {
    const auto id = textures.at(in.readUint32Big());
    auto original = names.Find(std::format("{:08x}", id)).value();
    Check("$/" + original.replace_extension(".chirm").generic_string() == *ref,
          "texture binding order");
  }
  u32 vat = 0;
  for (auto [attr, type, format] : mat.vat)
    vat |= u32(type) << (2 * (u32(attr) - u32(gx::VtxAttribute::Position)));
  Check(in.readUint32Big() == vat, "native VAT differs from binding");
  if (echoes)
    Check(in.readUint32Big() == 0 && in.readUint32Big() == 0, "Echoes material words");
  in.readUint32Big(); // material group
  Check(in.readUint16Big() == 0 && in.readUint16Big() == 1, "blend factors");
  Check(in.readUint32Big() == 1 && in.readUint32Big() == 0x3000, "color channel");
  auto& stages = std::get< Tuple >(mat.setup->material.mFields.at(1).mData);
  Check(in.readUint32Big() == stages.size(), "TEV count");
  for (const auto& stage : stages) {
    const auto& parts = std::get< Tuple >(stage.mData);
    const auto& color = std::get< Tuple >(parts[0].mData);
    const auto& alpha = std::get< Tuple >(parts[1].mData);
    Check(in.readUint32Big() == CombinerInputs(color, "TevColorArg") &&
              in.readUint32Big() == CombinerInputs(alpha, "TevAlphaArg") &&
              in.readUint32Big() == CombinerOp(color) && in.readUint32Big() == CombinerOp(alpha),
          "TEV combiner");
    const auto& colors = std::get< Tuple >(parts[3].mData);
    const auto& order = std::get< Tuple >(parts[2].mData);
    Check(in.readUByte() == 0 && in.readUByte() == Enum(colors[1], "TevKAlphaSel") &&
              in.readUByte() == Enum(colors[0], "TevKColorSel") &&
              in.readUByte() == Enum(order[2], "ChannelId"),
          "TEV selectors");
  }
  for (const auto& stage : stages) {
    const auto& order = std::get< Tuple >(std::get< Tuple >(stage.mData)[2].mData);
    Check(in.readUint16Big() == 0 && in.readUByte() == Enum(order[1], "TexMapId") &&
              in.readUByte() == Enum(order[0], "TexCoordId"),
          "TEV order");
  }
  Check(in.readUint32Big() == mat.uvSlots.size(), "UV slot count");
  for (const auto& slot : mat.uvSlots) {
    const u32 matrix = slot.animationIndex ? 3 * *slot.animationIndex : 30;
    const bool project =
        slot.animationIndex && mat.animations.at(*slot.animationIndex).mode ==
                                   retro::EUVAnimationMode::ModelRelativeProjection;
    const u32 flags = u32(slot.type) | u32(slot.source) << 4 | matrix << 9 | u32(project) << 14 |
                      (project ? matrix : 61u) << 15;
    Check(in.readUint32Big() == flags, "native UV slot differs from binding");
  }
  const auto animationBytes = in.readUint32Big();
  const auto start = in.position();
  Check(in.readUint32Big() == mat.animations.size(), "UV animation count");
  for (const auto& animation : mat.animations) {
    Check(in.readUint32Big() == u32(animation.mode), "native UV animation mode");
    for (float value : animation.parameters)
      Check(in.readFloatBig() == value, "native UV animation parameter");
  }
  Check(in.position() - start == animationBytes, "UV animation table size");
}

void CheckObject(const fs::path& root, bool echoes,
                 const std::array< retro::MaterialSet, 2 >& sets) {
  auto bytes = Read(root / "native" / (echoes ? "PanelEchoes.CMDL" : "PanelPrime.CMDL"));
  Reader in(bytes.data(), bytes.size());
  Check(in.readUint32Big() == 0xdeadbabe && in.readUint32Big() == (echoes ? 4 : 2), "CMDL version");
  in.seek(36, athena::SeekOrigin::Begin);
  Check(in.readUint32Big() == 10 && in.readUint32Big() == sets.size(), "CMDL section counts");
  std::array< u32, 10 > sizes;
  for (auto& size : sizes)
    size = in.readUint32Big();
  in.seekAlign32();
  retro::CResourceNames names(root / "native/names.json");
  for (size_t i = 0; i < sets.size(); ++i) {
    auto start = in.position();
    std::vector< u32 > textures(in.readUint32Big());
    for (auto& id : textures)
      id = in.readUint32Big();
    Check(in.readUint32Big() == sets[i].size(), "material count");
    std::vector< u32 > ends(sets[i].size());
    for (auto& end : ends)
      end = in.readUint32Big();
    auto materials = in.position();
    for (size_t j = 0; j < ends.size(); ++j) {
      CheckMaterial(in, *sets[i][j], echoes, textures, names);
      Check(in.position() == materials + ends[j], "material end offset");
    }
    in.seekAlign32();
    Check(in.position() == start + sizes[i], "material set size");
  }
  auto model = retro::Consume(root / "Panel.chirm", root);
  auto& meshes = model.GetSection< chirp::binary::ChirpBinaryGeo >("CGEO")->GetMeshes();
  auto* attributes = model.GetSection< chirp::binary::ChirpBinaryVat >("CVAT");
  auto checkArray = [&](unsigned section, gx::VtxAttribute attr, unsigned components) {
    const auto start = in.position();
    for (const auto& entry : attributes->GetVertexAttribute(attr)->GetData())
      for (unsigned i = 0; i < components; ++i)
        Check(in.readFloatBig() == entry[i], "native vertex array differs from CVAT");
    in.seekAlign32();
    Check(in.position() == start + sizes[section], "vertex array section size");
  };
  checkArray(2, gx::VtxAttribute::Position, 3);
  checkArray(3, gx::VtxAttribute::Normal, 3);
  Check(sizes[4] == 0, "unexpected color array");
  checkArray(5, gx::VtxAttribute::TexCoord0, 2);
  Check(sizes[6] == 0, "unexpected short UV array");
  Check(in.readUint32Big() == meshes.size(), "surface count");
  const auto firstEnd = in.readUint32Big(), lastEnd = in.readUint32Big();
  in.seekAlign32();
  const auto surfaceBase = in.position();
  for (size_t slot = 0; slot < meshes.size(); ++slot) {
    auto& mesh = *meshes[slot];
    in.seek(12, athena::SeekOrigin::Current);
    Check(in.readUint32Big() == std::stoul(mesh.GetMaterialName()), "surface material slot");
    Check(in.readUint16Big() == 0x8000 && in.readUint16Big() == 32, "display list size");
    in.seek(24, athena::SeekOrigin::Current);
    if (echoes)
      Check(in.readUint16Big() == 0 && in.readUint16Big() == 0, "Echoes surface words");
    in.seekAlign32();
    Check(in.readUByte() == 0x90 && in.readUint16Big() == 3, "GX triangle list");
    for (auto& vertex : mesh.GetPrimitives().at(0).at(0)) {
      for (auto [attr, desc, fmt] : sets[0][slot]->vat) {
        const auto* layout =
            model.GetSection< chirp::binary::ChirpBinaryVat >("CVAT")->GetVertexAttribute(attr);
        Check(layout && fmt && layout->GetComponentSize() == fmt->size &&
                  layout->GetComponentType() == fmt->type &&
                  layout->GetExponent() == fmt->fractionalBits,
              "vertex attribute format differs from the model");
        Check(desc == mesh.GetVertexAttributeType(attr), "surface VAT");
        const auto index =
            desc == gx::VtxAttributeType::Index16 ? in.readUint16Big() : in.readUByte();
        Check(index == vertex.at(attr), "GX vertex index");
      }
    }
    in.seekAlign32();
    Check(in.position() - surfaceBase == (slot ? lastEnd : firstEnd), "surface end offset");
  }
  Check(in.position() == bytes.size() && !in.hasError(), "incorrect CMDL extent");
}

using Document = chirp::text::ChirpTextDocument;

Value& MaterialPaths(Document& doc) {
  for (auto& block : doc.mUserData)
    if (block.mNamespaceName == "retro")
      for (auto& field : block.mFields)
        if (field.mName == "materialSets")
          return field.mValue;
  throw std::runtime_error("model has no materialSets");
}

void Write(const fs::path& file, const Document& doc) {
  std::ofstream out(file);
  retro::WriteDocument(out, doc);
  Check(bool(out), "write CHIRM");
}

void CheckSetOrder(Document model, const fs::path& root, const fs::path& output) {
  std::vector< std::string > expected;
  Tuple paths;
  for (unsigned i = 0; i < 12; ++i) {
    expected.push_back(i % 3 ? "$/Default.chirm" : "$/Alternate.chirm");
    paths.emplace_back(expected.back());
  }
  model.mUserData.back().mFields.push_back({"label", Value(std::string("Panel")), {}});
  auto source = output / "ordered.chirm";
  auto destination = output / "ordered.chirb";
  for (bool legacy : {false, true}) {
    Tuple list;
    if (legacy) {
      for (size_t i = paths.size(); i-- > 0;)
        list.emplace_back(Tuple{Value(std::to_string(i)), paths[i]});
    } else
      list = paths;
    MaterialPaths(model) = Value(list);
    Write(source, model);
    auto binary = retro::Consume(source, root);
    for (auto order : {athena::Endian::Big, athena::Endian::Little}) {
      chirp::binary::ChirpBinaryIOOptions options;
      options.SetEndianness(order);
      Check(binary.Export(destination, options), "write model");
      chirp::binary::ChirpBinary restored;
      Check(restored.Import(destination, options), "read model");
      auto result = retro::Produce(restored, root);
      Write(source, result);
      auto second = retro::Consume(source, root);
      result = retro::Produce(second, root);
      const auto& actual = std::get< Tuple >(MaterialPaths(result).mData);
      Check(actual.size() == expected.size(), "material set count");
      for (size_t i = 0; i < expected.size(); ++i)
        Check(std::get< std::string >(actual[i].mData) == expected[i], "material set order");
      auto* userdata = result.FindSection("userdata");
      Check(userdata &&
                std::get< std::string >(
                    std::get< Tuple >(
                        std::get< Tuple >(userdata->mRows.at(0).mFields.at(1).mData).at(0).mData)
                        .at(1)
                        .mData) == "Panel",
            "lost other Retro metadata");
    }
  }
}

void Test(const fs::path& root, const fs::path& output) {
  retro::SAssetPools pools;
  auto panel = retro::Consume(root / "Panel.chirm", root);
  auto document = retro::Produce(panel, root);
  const auto& refs = std::get< Tuple >(MaterialPaths(document).mData);
  std::array< retro::MaterialSet, 2 > sets;
  Check(refs.size() == sets.size(), "panel material set count");
  for (size_t i = 0; i < sets.size(); ++i)
    sets[i] = retro::LoadMaterialSet(root / std::get< std::string >(refs[i].mData).substr(2), root,
                                     pools);
  Check(sets[0].size() == 2 && sets[1].size() == 2 && pools.materials.Size() == 3 &&
            pools.tevSetups.Size() == 1 && sets[0][1] == sets[1][1] && sets[0][0] != sets[1][0] &&
            sets[0][0]->setup == sets[1][0]->setup,
        "shared TEV or material identity lost");
  CheckObject(root, false, sets);
  CheckObject(root, true, sets);
  for (const auto& [id, name] : {std::pair{"E31BA7C1", "Slate"}, std::pair{"F762C4FC", "Chalk"}}) {
    auto native = Read(root / "native" / (std::string(id) + ".TXTR"));
    auto doc = retro::Consume(root / "textures" / (std::string(name) + ".chirm"), root);
    auto* image = doc.GetSection< chirp::binary::ChirpBinaryTextures >("CTEX")->GetTexture(name);
    Check(native.size() == 12 + image->GetImageData().size() &&
              std::equal(native.begin() + 12, native.end(), image->GetImageData().begin()),
          "GX texture payload");
  }
  chirp::ChirpTemporaryFolder temp(output);
  CheckSetOrder(document, root, temp.GetPath());
  for (const auto* file : {"Default.chirm", "Alternate.chirm", "materials/Slate.chirm"}) {
    auto binary = retro::Consume(root / file, root);
    for (auto order : {athena::Endian::Big, athena::Endian::Little}) {
      chirp::binary::ChirpBinaryIOOptions options;
      options.SetEndianness(order);
      auto path = temp.GetPath() / "material.chirb";
      Check(binary.Export(path, options), "extension write");
      chirp::binary::ChirpBinary round;
      Check(round.Import(path, options), "extension read");
      auto document = retro::Produce(round, root);
      auto restored = temp.GetPath() / "restored.chirm";
      {
        std::ofstream out(restored);
        retro::WriteDocument(out, document);
      }
      if (document.mTypeName == "retro_material_set")
        Check(retro::LoadMaterialSet(restored, root, pools) ==
                  sets[std::string_view(file) == "Alternate.chirm"],
              "material references changed in CHIRB");
      else {
        auto setPath = temp.GetPath() / "restored-set.chirm";
        std::ofstream(setPath) << "retro_material_set\n@retro { materials = (\""
                               << restored.string() << "\") }\n";
        Check(retro::LoadMaterialSet(setPath, root, pools).at(0) == sets[0][0],
              "binding round trip");
      }
    }
  }
}
} // namespace

int main(int argc, char** argv) {
  try {
    if (argc != 3)
      return 1;
    chirp::Init();
    Test(argv[1], argv[2]);
    return 0;
  } catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
  }
}
