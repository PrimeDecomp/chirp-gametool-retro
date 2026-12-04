#include "Sections.hpp"
#include "libchirp/section/ChirpBinaryTextures.hpp"
#include "retro/Adapters.hpp"
#include "retro/ResourceNames.hpp"
#include "retro/RetroTexture.hpp"

#include "libchirp/ChirpTemporaryFolder.hpp"
#include "libchirp/libchirp.hpp"

#include <athena/VectorWriter.hpp>
#include <cctype>
#include <fstream>
#include <iostream>
#include <stdexcept>

namespace {
namespace fs = std::filesystem;

enum class ECommand { Produce, Consume, Cook };

struct SOptions {
  ECommand command;
  fs::path inputPath;
  fs::path outputPath;
  fs::path projectRoot;
  std::string documentType;
  std::optional< fs::path > textureDefinition;
  std::optional< fs::path > nameMap;
  std::optional< std::string > assetId;
  athena::Endian byteOrder = athena::Endian::Little;
};

SOptions ParseArguments(int argc, char** argv) {
  if (argc < 4) {
    throw std::invalid_argument(
        "usage: retro-chirp produce|consume INPUT OUTPUT [--project-root "
        "DIR] [--endian big|little] [--format "
        "Model|Texture|Material|Armature|RetroTexture|RetroMaterial|RetroMaterialSet] "
        "[--texture-definition CHIRM] [--name-map JSON [--asset-id HEX]]\n"
        "       retro-chirp cook INPUT.chirm OUTPUT.TXTR [--project-root DIR]");
  }

  SOptions options;
  const std::string_view command = argv[1];
  if (command == "produce") {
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
    if (extension != ".TXTR")
      throw std::invalid_argument("cook expects a Prime .TXTR output file");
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
      if (value == "RetroTexture")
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
    if (!name)
      throw std::runtime_error("unknown resource ID: " + id);
    if (!explicitRoot)
      options.projectRoot = options.outputPath;
    options.outputPath =
        retro::ResolveProjectPath(options.outputPath, "$/" + name->generic_string() + ".chirm");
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
    retro::CookPrimeTxtr(options.inputPath, options.projectRoot, output);
    output.close();
    // Publish the completed asset only if the destination is still available.
    fs::create_hard_link(stagedPath, options.outputPath);
    return;
  }
  if (options.command == ECommand::Produce) {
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
    retro::WriteDocument(output, document);
  }

  output.close();
  fs::rename(stagedPath, options.outputPath);
}

} // namespace

int main(int argc, char** argv) {
  try {
    const SOptions options = ParseArguments(argc, argv);
    chirp::Init();
    ConvertFile(options);
    return 0;
  } catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
  }
}
