#include "retro/DocumentFactory.hpp"

#include "libchirp/section/ChirpBinaryGeo.hpp"
#include "libchirp/section/ChirpBinaryJoints.hpp"
#include "libchirp/section/ChirpBinaryMat.hpp"
#include "libchirp/section/ChirpBinarySkin.hpp"
#include "libchirp/section/ChirpBinaryTextures.hpp"
#include "libchirp/section/ChirpBinaryUserdata.hpp"
#include "libchirp/section/ChirpBinaryVat.hpp"

#include <iostream>
#include <stdexcept>

namespace {
using namespace chirp::binary;

void Check(bool condition, const char* message) {
  if (!condition) {
    throw std::runtime_error(message);
  }
}

void CheckRetroFormats() {
  const auto& factory = retro::GetRetroDocumentFactory();
  ChirpBinary binary;
  auto detect = [&] { return factory.DetectDocumentType(binary); };
  Check(detect().empty(), "empty binary identified");
  binary.CreateSection< ChirpBinaryUserdata >("CUSR");
  Check(detect().empty(), "userdata identified as a document type");
  binary.CreateSection< ChirpBinaryTextures >("CTEX");
  Check(detect() == "chirp_texture", "texture with userdata not identified");
  binary.CreateSection< ChirpBinaryMaterials >("CMAT");
  Check(detect().empty(), "texture and material identified without geometry");
  binary.CreateSection< ChirpBinaryVat >("CVAT");
  Check(detect() == "chirp_model", "CVAT model not identified");
  binary.CreateSection< ChirpBinaryUserdata >("TEST");
  Check(detect().empty(), "model with an unknown section identified");

  ChirpBinary mesh;
  mesh.CreateSection< ChirpBinaryGeo >("CGEO");
  Check(factory.DetectDocumentType(mesh) == "chirp_model", "CGEO model not identified");

  ChirpBinary armature;
  armature.CreateSection< ChirpBinarySkin >("CSKN");
  Check(factory.DetectDocumentType(armature) == "chirp_armature", "skin not identified");
  armature.CreateSection< ChirpBinaryJoints >("CJNT");
  Check(factory.DetectDocumentType(armature) == "chirp_armature", "armature not identified");
}

void CheckFactoryDispatch() {
  retro::CDocumentFactory factory;
  unsigned calls = 0;
  auto create = [&](ChirpBinary&, const std::filesystem::path&, std::string_view type) {
    ++calls;
    chirp::text::ChirpTextDocument result;
    result.mTypeName = type;
    return result;
  };
  Check(factory.RegisterDocument("first", {"TEST"}, {}, create), "could not register factory");
  Check(!factory.RegisterDocument("first", {"TEST"}, {}, create), "duplicate factory accepted");
  ChirpBinary binary;
  binary.CreateSection< ChirpBinaryUserdata >("TEST");
  Check(factory.CreateDocument(binary, {}).mTypeName == "first", "detected factory did not run");

  Check(factory.RegisterDocument("second", {"TEST"}, {}, create),
        "could not register second factory");
  Check(factory.DetectDocumentType(binary).empty(), "ambiguous match selected a factory");
  for (std::string_view format : {"", "unknown"}) {
    bool failed = false;
    try {
      factory.CreateDocument(binary, {}, format);
    } catch (const std::runtime_error&) {
      failed = true;
    }
    Check(failed, "expected factory lookup to fail");
  }
  Check(calls == 1, "a failed lookup invoked a factory");
  Check(factory.CreateDocument(binary, {}, "second").mTypeName == "second",
        "named factory did not run");
}
} // namespace

int main() {
  try {
    CheckRetroFormats();
    CheckFactoryDispatch();
    return 0;
  } catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
  }
}
