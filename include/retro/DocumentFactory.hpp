#pragma once

#include "libchirp-text/ChirpTextDocument.hpp"
#include "libchirp/ChirpBinary.hpp"

#include <functional>
#include <map>
#include <set>
#include <string>
#include <string_view>

namespace retro {

class CDocumentFactory {
public:
  using FCreateDocument = std::function< chirp::text::ChirpTextDocument(
      chirp::binary::ChirpBinary&, const std::filesystem::path&, std::string_view) >;

  // Automatic detection requires at least one identifying section and allows any optional sections.
  using FMatchesDocument = std::function< bool(const chirp::binary::ChirpBinary&) >;

  bool RegisterDocument(std::string name, std::set< chirp::FourCC > identifyingSections,
                        std::set< chirp::FourCC > optionalSections, FCreateDocument create,
                        FMatchesDocument matches = {});
  // Returns an empty name unless exactly one registered format identifies the binary.
  std::string_view DetectDocumentType(const chirp::binary::ChirpBinary& binary) const;
  chirp::text::ChirpTextDocument CreateDocument(chirp::binary::ChirpBinary& binary,
                                                const std::filesystem::path& projectRoot,
                                                std::string_view requestedFormat = {}) const;

private:
  struct SRegistration {
    std::set< chirp::FourCC > identifyingSections;
    std::set< chirp::FourCC > allowedSections;
    FCreateDocument create;
    FMatchesDocument matches;

    bool Accepts(const chirp::binary::ChirpBinary& binary) const;
  };

  std::map< std::string, SRegistration, std::less<> > m_registrations;
};

const CDocumentFactory& GetRetroDocumentFactory();

} // namespace retro
