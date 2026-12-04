#include "retro/Adapters.hpp"

#include "libchirp/libchirp.hpp"

#include <athena/VectorWriter.hpp>
#include <cctype>
#include <fstream>
#include <iostream>
#include <random>
#include <stdexcept>

namespace {
namespace fs = std::filesystem;

enum class ECommand { Produce, Consume };

struct SOptions {
  ECommand command;
  fs::path inputPath;
  fs::path outputPath;
  fs::path projectRoot;
  std::string documentType;
  athena::Endian byteOrder = athena::Endian::Little;
};

class CTemporaryDirectory {
  fs::path m_path;

public:
  explicit CTemporaryDirectory(const fs::path& parent) {
    std::random_device random;
    do {
      m_path = parent / (".retro-chirp-" + std::to_string(random()));
    } while (!fs::create_directory(m_path));
  }

  CTemporaryDirectory(const CTemporaryDirectory&) = delete;
  CTemporaryDirectory& operator=(const CTemporaryDirectory&) = delete;

  ~CTemporaryDirectory() {
    std::error_code error;
    fs::remove_all(m_path, error);
  }

  const fs::path& GetPath() const { return m_path; }
};

SOptions ParseArguments(int argc, char** argv) {
  if (argc < 4) {
    throw std::invalid_argument(
        "usage: retro-chirp produce|consume INPUT OUTPUT [--project-root "
        "DIR] [--endian big|little] [--format Model|Texture|Material|Armature]");
  }

  SOptions options;
  const std::string_view command = argv[1];
  if (command == "produce") {
    options.command = ECommand::Produce;
  } else if (command == "consume") {
    options.command = ECommand::Consume;
  } else {
    throw std::invalid_argument("unknown command");
  }

  options.inputPath = fs::absolute(argv[2]);
  options.outputPath = fs::absolute(argv[3]);
  if (fs::weakly_canonical(options.inputPath) == fs::weakly_canonical(options.outputPath)) {
    throw std::invalid_argument("input and output must differ");
  }
  const auto& documentPath =
      options.command == ECommand::Produce ? options.inputPath : options.outputPath;
  options.projectRoot = documentPath.parent_path();

  for (int i = 4; i < argc; i += 2) {
    if (i + 1 == argc) {
      throw std::invalid_argument("missing option value");
    }
    const std::string_view flag = argv[i];
    const std::string_view value = argv[i + 1];
    if (flag == "--project-root") {
      options.projectRoot = fs::absolute(value);
    } else if (flag == "--endian" || flag == "-e") {
      if (value == "big") {
        options.byteOrder = athena::Endian::Big;
      } else if (value == "little") {
        options.byteOrder = athena::Endian::Little;
      } else {
        throw std::invalid_argument("expected --endian big or little");
      }
    } else if (flag == "--format" && options.command == ECommand::Consume) {
      if (value != "Model" && value != "Texture" && value != "Armature" && value != "Material") {
        throw std::invalid_argument("unknown output format");
      }
      std::string format(value);
      format.front() =
          static_cast< char >(std::tolower(static_cast< unsigned char >(format.front())));
      options.documentType = "chirp_" + format;
    } else {
      throw std::invalid_argument("unknown option " + std::string(flag));
    }
  }
  return options;
}

void ConvertFile(const SOptions& options) {
  chirp::binary::ChirpBinaryIOOptions binaryOptions;
  binaryOptions.SetEndianness(options.byteOrder);

  CTemporaryDirectory directory(options.outputPath.parent_path());
  const fs::path stagedPath = directory.GetPath() / "output";
  std::ofstream output(stagedPath, std::ios::binary);
  output.exceptions(std::ios::badbit | std::ios::failbit);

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
    auto document = retro::Produce(binary, options.projectRoot, options.documentType);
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
