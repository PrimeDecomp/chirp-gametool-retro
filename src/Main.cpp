#include "PrimeArmature.hpp"
#include "PrimeProject.hpp"
#include "Sections.hpp"
#include "libchirp/section/ChirpBinaryTextures.hpp"
#include "retro/Adapters.hpp"
#include "retro/ResourceNames.hpp"
#include "retro/RetroTexture.hpp"

#include "libchirp/ChirpTemporaryFolder.hpp"
#include "libchirp/libchirp.hpp"

#include <athena/VectorWriter.hpp>
#include <cctype>
#include <charconv>
#include <fstream>
#include <iostream>
#include <stdexcept>

namespace {
namespace fs = std::filesystem;

enum class ECommand { Produce, Consume, Cook, Format };

struct SOptions {
  ECommand command;
  fs::path inputPath;
  fs::path outputPath;
  fs::path projectRoot;
  std::string documentType;
  std::optional< fs::path > textureDefinition;
  std::optional< fs::path > nameMap;
  std::optional< fs::path > animationSource;
  std::optional< std::string > assetId;
  std::optional< retro::PrimeIdentity > identity;
  retro::EPrimeCookTarget target = retro::EPrimeCookTarget::GameCube;
  athena::Endian byteOrder = athena::Endian::Little;
};

SOptions ParseArguments(int argc, char** argv) {
  if (argc < 4) {
    throw std::invalid_argument(
        "usage: retro-chirp format|produce|consume INPUT OUTPUT [--project-root "
        "DIR] [--endian big|little] [--format "
        "Model|Texture|Material|Armature|RetroTexture|RetroMaterial|RetroMaterialSet|RetroAncs|"
        "RetroCmdl|RetroCinf|RetroCskr|RetroDgrp|RetroEvnt|RetroAncsPart] "
        "[--texture-definition CHIRM] [--name-map JSON [--asset-id HEX]]\n"
        "       retro-chirp cook INPUT.chirm OUTPUT.{ANCS,CMDL,CINF,CSKR,DGRP,EVNT,TXTR,PAK} "
        "[--project-root DIR] [--animation-source DIR] [--target gamecube|trilogy]\n       "
        "retro-chirp uncook-paks "
        "OUTPUT_PROJECT INPUT.pak... [--name-map JSON]\n       retro-chirp uncook-asset "
        "OUTPUT_PROJECT INPUT.pak TYPE HEX_ID [EXTRA.pak...] [--name-map JSON]");
  }

  SOptions options;
  const std::string_view command = argv[1];
  if (command == "format") {
    options.command = ECommand::Format;
  } else if (command == "produce") {
    options.command = ECommand::Produce;
  } else if (command == "consume") {
    options.command = ECommand::Consume;
  } else if (command == "cook") {
    options.command = ECommand::Cook;
  } else {
    throw std::invalid_argument("unknown command");
  }

  options.inputPath = fs::absolute(argv[2]);
  options.outputPath = fs::absolute(argv[3]);
  if (fs::weakly_canonical(options.inputPath) == fs::weakly_canonical(options.outputPath)) {
    throw std::invalid_argument("input and output must differ");
  }
  if (options.command == ECommand::Cook) {
    std::string extension = options.outputPath.extension().string();
    for (char& c : extension)
      c = static_cast< char >(std::toupper(static_cast< unsigned char >(c)));
    if (extension != ".TXTR" && extension != ".ANCS" && extension != ".DGRP" &&
        extension != ".CMDL" && extension != ".CSKR" && extension != ".CINF" &&
        extension != ".EVNT" && extension != ".PAK")
      throw std::invalid_argument("cook expects a Prime .TXTR, .ANCS, .CMDL, .DGRP, .CSKR, .CINF, "
                                  ".EVNT or .PAK output file");
  }
  const auto& documentPath =
      options.command == ECommand::Consume ? options.outputPath : options.inputPath;
  options.projectRoot = documentPath.parent_path();
  bool explicitRoot = false;

  for (int i = 4; i < argc; i += 2) {
    if (i + 1 == argc) {
      throw std::invalid_argument("missing option value");
    }
    const std::string_view flag = argv[i];
    const std::string_view value = argv[i + 1];
    if (flag == "--project-root") {
      options.projectRoot = fs::absolute(value);
      explicitRoot = true;
    } else if ((flag == "--endian" || flag == "-e") && options.command != ECommand::Cook) {
      if (value == "big") {
        options.byteOrder = athena::Endian::Big;
      } else if (value == "little") {
        options.byteOrder = athena::Endian::Little;
      } else {
        throw std::invalid_argument("expected --endian big or little");
      }
    } else if (flag == "--target" && options.command == ECommand::Cook) {
      if (value == "gamecube")
        options.target = retro::EPrimeCookTarget::GameCube;
      else if (value == "trilogy")
        options.target = retro::EPrimeCookTarget::Trilogy;
      else
        throw std::invalid_argument("expected --target gamecube or trilogy");
    } else if (flag == "--animation-source" && options.command == ECommand::Cook) {
      options.animationSource = fs::canonical(value);
    } else if (flag == "--name-map" && options.command == ECommand::Consume) {
      options.nameMap = value;
    } else if (flag == "--asset-id" && options.command == ECommand::Consume) {
      options.assetId = value;
    } else if (flag == "--texture-definition" && options.command == ECommand::Consume) {
      options.textureDefinition = fs::absolute(value);
    } else if (flag == "--format" && options.command == ECommand::Consume) {
      if (value.empty()) {
        throw std::invalid_argument("missing output format");
      }
      std::string format(value);
      format.front() =
          static_cast< char >(std::tolower(static_cast< unsigned char >(format.front())));
      if (value == "RetroAncs")
        options.documentType = "retro_ancs";
      else if (value == "RetroAncsPart")
        options.documentType = "retro_ancs_part";
      else if (value == "RetroCinf")
        options.documentType = "retro_cinf";
      else if (value == "RetroCmdl")
        options.documentType = "retro_cmdl";
      else if (value == "RetroCskr")
        options.documentType = "retro_cskr";
      else if (value == "RetroEvnt")
        options.documentType = "retro_evnt";
      else if (value == "RetroDgrp")
        options.documentType = "retro_dgrp";
      else if (value == "RetroTexture")
        options.documentType = "retro_texture";
      else if (value == "RetroMaterial")
        options.documentType = "retro_material";
      else if (value == "RetroMaterialSet")
        options.documentType = "retro_material_set";
      else
        options.documentType = "chirp_" + format;
    } else {
      throw std::invalid_argument("unknown option " + std::string(flag));
    }
  }
  if (options.textureDefinition && !options.documentType.empty() &&
      options.documentType != "retro_texture")
    throw std::invalid_argument("--texture-definition produces RetroTexture");
  if (options.assetId && !options.nameMap)
    throw std::invalid_argument("--asset-id requires --name-map");
  if (options.nameMap) {
    if (!fs::is_directory(options.outputPath))
      throw std::invalid_argument("--name-map requires an output directory");
    const auto id = options.assetId.value_or(options.inputPath.stem().string());
    const auto name = retro::CResourceNames(*options.nameMap).Find(id);
    auto digits = std::string_view(id);
    if (digits.starts_with("0x") || digits.starts_with("0X"))
      digits.remove_prefix(2);
    if (digits.size() == 8) {
      u32 numeric;
      auto result = std::from_chars(digits.begin(), digits.end(), numeric, 16);
      if (result.ec != std::errc{} || result.ptr != digits.end())
        throw std::invalid_argument("invalid asset ID");
      options.identity = numeric;
      if (name) {
        auto path = "$/" + name->generic_string();
        if (retro::PrimeAssetId(path) == numeric)
          options.identity = path;
      }
    }
    if (!explicitRoot)
      options.projectRoot = options.outputPath;
    options.outputPath = retro::ResolveProjectPath(
        options.outputPath,
        "$/" + (name ? name->generic_string() : std::string(digits)) + ".chirm");
    if (fs::weakly_canonical(options.inputPath) == fs::weakly_canonical(options.outputPath))
      throw std::invalid_argument("input and restored output must differ");
  }
  return options;
}

void ConvertFile(const SOptions& options) {
  chirp::binary::ChirpBinaryIOOptions binaryOptions;
  binaryOptions.SetEndianness(options.byteOrder);

  const chirp::ChirpTemporaryFolder directory(options.outputPath.parent_path());
  const fs::path stagedPath = directory.GetPath() / "output";
  std::ofstream output(stagedPath, std::ios::binary);
  output.exceptions(std::ios::badbit | std::ios::failbit);

  if (options.command == ECommand::Cook) {
    auto ext = options.outputPath.extension().string();
    for (auto& c : ext)
      c = static_cast< char >(std::toupper(static_cast< unsigned char >(c)));
    if (ext == ".TXTR")
      retro::CookPrimeTxtr(options.inputPath, options.projectRoot, output);
    else if (ext == ".PAK")
      retro::CookPrimePak(retro::ReadProjectDocument(options.inputPath, options.projectRoot),
                          options.projectRoot, options.animationSource, options.target, output);
    else {
      auto doc = retro::ReadProjectDocument(options.inputPath, options.projectRoot);
      auto type = "retro_" + ext.substr(1);
      std::ranges::transform(type, type.begin(),
                             [](unsigned char c) { return char(std::tolower(c)); });
      if (type == "retro_cmdl" && doc.mTypeName == "chirp_model")
        doc = retro::CompilePrimeModel(doc, options.projectRoot, options.target);
      if (type == "retro_cinf" && doc.mTypeName == "chirp_armature")
        doc = retro::PrimeSkeleton(doc);
      if (type == "retro_cskr")
        retro::ResolveSkinBones(doc, options.projectRoot);
      retro::Require(type == doc.mTypeName, "native output type differs from source document");
      if (doc.mTypeName == "retro_ancs")
        retro::ExpandAncs(doc, options.projectRoot);
      auto bytes = retro::CookPrimeAsset(doc);
      output.write(reinterpret_cast< const char* >(bytes.data()), bytes.size());
    }
    output.close();
    // Publish the completed asset only if the destination is still available.
    fs::create_hard_link(stagedPath, options.outputPath);
    return;
  }
  if (options.command == ECommand::Format) {
    retro::FormatChirm(options.inputPath, output);
  } else if (options.command == ECommand::Produce) {
    auto binary = retro::Consume(options.inputPath, options.projectRoot);
    athena::io::VectorWriter writer;
    if (!binary.Export(writer, binaryOptions) || writer.hasError()) {
      throw std::runtime_error("cannot export CHIRB");
    }
    output.write(reinterpret_cast< const char* >(writer.data().data()), writer.length());
  } else {
    chirp::binary::ChirpBinary binary;
    if (!binary.Import(options.inputPath, binaryOptions)) {
      throw std::runtime_error("cannot import CHIRB");
    }
    chirp::text::ChirpTextDocument document;
    if (options.textureDefinition) {
      const auto* section = binary.FindSection< chirp::binary::ChirpBinaryTextures >("CTEX");
      if (!section || section->GetTextures().size() != 1 ||
          binary.GetSectionCount() != (binary.HasSectionType("CUSR") ? 2 : 1))
        throw std::runtime_error("--texture-definition requires a single CTEX texture");
      document = retro::DescribeRetroTexture(*section->GetTextures().begin()->second,
                                             *options.textureDefinition, options.projectRoot);
    } else {
      document = retro::Produce(binary, options.projectRoot, options.documentType);
    }
    if (options.identity) {
      auto value =
          std::visit([](const auto& id) { return retro::MakeValue(id); }, *options.identity);
      if (retro::IsPrimeDocument(document.mTypeName)) {
        auto& props = document.mSections[0].mProperties;
        std::erase_if(props, [](const auto& field) {
          return field.mName == "assetID" || field.mName == "resourceIdentity";
        });
        if (std::holds_alternative< u32 >(*options.identity))
          props.push_back({"assetID", value, {}});
      } else if (document.mTypeName == "chirp_armature") {
        auto block = std::ranges::find(document.mUserData, "retro",
                                       &retro::Document::UserData::mNamespaceName);
        if (block == document.mUserData.end()) {
          block = document.mUserData.emplace(document.mUserData.end());
          block->mNamespaceName = "retro";
        }
        std::erase_if(block->mFields, [](const auto& f) {
          return f.mName == "assetID" || f.mName == "resourceIdentity";
        });
        if (std::holds_alternative< u32 >(*options.identity))
          block->mFields.push_back({"assetID", value, {}});
      } else if (document.mTypeName == "chirp_model") {
        auto* section = document.FindSection("userdata");
        retro::Tuple* members = nullptr;
        if (section)
          for (auto& row : section->mRows)
            if (retro::AsString(row.mFields.at(0)) == "retro")
              members = &std::get< retro::Tuple >(row.mFields.at(1).mData);
        if (members) {
          std::erase_if(*members, [](const auto& entry) {
            return retro::AsString(retro::AsTuple(entry).at(0)) == "resourceIdentity";
          });
          members->push_back(retro::MakeTuple(std::string("resourceIdentity"), value));
        } else {
          auto block = std::ranges::find(document.mUserData, "retro",
                                         &retro::Document::UserData::mNamespaceName);
          if (block == document.mUserData.end()) {
            block = document.mUserData.emplace(document.mUserData.end());
            block->mNamespaceName = "retro";
          }
          std::erase_if(block->mFields,
                        [](const auto& field) { return field.mName == "resourceIdentity"; });
          block->mFields.push_back({"resourceIdentity", value, {}});
        }
      }
    }
    retro::WriteDocument(output, document);
  }

  output.close();
  fs::rename(stagedPath, options.outputPath);
}

} // namespace

int main(int argc, char** argv) {
  try {
    if (argc >= 2 && (std::string_view(argv[1]) == "uncook-paks" ||
                      std::string_view(argv[1]) == "uncook-asset")) {
      std::optional< retro::SObjectTag > rootAsset;
      bool single = std::string_view(argv[1]) == "uncook-asset";
      if (single) {
        if (argc < 6 || std::string_view(argv[4]).size() != 4)
          throw std::invalid_argument("usage: retro-chirp uncook-asset OUTPUT_PROJECT INPUT.pak "
                                      "TYPE HEX_ID [--name-map JSON]");
        std::string_view hex = argv[5];
        u32 id;
        auto result = std::from_chars(hex.data(), hex.data() + hex.size(), id, 16);
        if (hex.size() != 8 || result.ec != std::errc{} || result.ptr != hex.end())
          throw std::invalid_argument("expected an eight-digit hex asset ID");
        rootAsset = retro::SObjectTag{chirp::FourCC(argv[4]), id};
      }
      if (argc < 4)
        throw std::invalid_argument(
            "usage: retro-chirp uncook-paks OUTPUT_PROJECT INPUT.pak... [--name-map JSON]");
      fs::path materialCatalog;
      std::vector< fs::path > paks;
      std::optional< retro::CResourceNames > names;
      if (single)
        paks.emplace_back(argv[3]);
      for (int i = single ? 6 : 3; i < argc; ++i) {
        if (std::string_view(argv[i]) == "--name-map") {
          if (names || ++i == argc)
            throw std::invalid_argument("expected one name map");
          names.emplace(argv[i]);
        } else if (std::string_view(argv[i]) == "--material-names") {
          if (!materialCatalog.empty() || ++i == argc)
            throw std::invalid_argument("expected one material name catalog");
          materialCatalog = argv[i];
        } else
          paks.emplace_back(argv[i]);
      }
      if (materialCatalog.empty()) {
        std::error_code ec;
        auto exe = fs::read_symlink("/proc/self/exe", ec);
        if (ec)
          exe = fs::absolute(argv[0]);
        materialCatalog = exe.parent_path() / "data" / "prime1-material-names.json";
        if (!fs::exists(materialCatalog))
          materialCatalog = exe.parent_path().parent_path() / "data" / "prime1-material-names.json";
      }
      retro::ExportPrimePaks(std::move(paks), fs::absolute(argv[2]), names ? &*names : nullptr,
                             rootAsset, materialCatalog);
      return 0;
    }
    const SOptions options = ParseArguments(argc, argv);
    chirp::Init();
    retro::RegisterPrimeSections();
    ConvertFile(options);
    return 0;
  } catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
  }
}
