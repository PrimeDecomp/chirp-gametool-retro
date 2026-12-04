#include "retro/DocumentFactory.hpp"

#include <algorithm>
#include <stdexcept>
#include <utility>

namespace retro {

bool CDocumentFactory::RegisterDocument(std::string name,
                                        std::set< chirp::FourCC > identifyingSections,
                                        std::set< chirp::FourCC > optionalSections,
                                        FCreateDocument create, FMatchesDocument matches) {
  if (name.empty() || identifyingSections.empty() || !create) {
    return false;
  }
  optionalSections.insert(identifyingSections.begin(), identifyingSections.end());
  return m_registrations
      .try_emplace(std::move(name),
                   SRegistration{std::move(identifyingSections), std::move(optionalSections),
                                 std::move(create), std::move(matches)})
      .second;
}

bool CDocumentFactory::SRegistration::Accepts(const chirp::binary::ChirpBinary& binary) const {
  const auto present = std::ranges::count_if(
      allowedSections, [&](chirp::FourCC type) { return binary.HasSectionType(type); });
  return std::cmp_equal(present, binary.GetSectionCount()) && (!matches || matches(binary));
}

std::string_view
CDocumentFactory::DetectDocumentType(const chirp::binary::ChirpBinary& binary) const {
  std::string_view match;
  for (const auto& [name, registration] : m_registrations) {
    if (!registration.Accepts(binary)) {
      continue;
    }
    const bool identified =
        std::ranges::any_of(registration.identifyingSections,
                            [&](chirp::FourCC type) { return binary.HasSectionType(type); });
    if (!identified) {
      continue;
    }
    if (!match.empty()) {
      return {};
    }
    match = name;
  }
  return match;
}

chirp::text::ChirpTextDocument
CDocumentFactory::CreateDocument(chirp::binary::ChirpBinary& binary,
                                 const std::filesystem::path& projectRoot,
                                 std::string_view requestedFormat) const {
  if (requestedFormat.empty()) {
    requestedFormat = DetectDocumentType(binary);
    if (requestedFormat.empty()) {
      throw std::runtime_error("cannot determine CHIRM document type from CHIRB sections");
    }
  }

  const auto found = m_registrations.find(requestedFormat);
  if (found == m_registrations.end()) {
    throw std::runtime_error("no CHIRM document factory registered for " +
                             std::string(requestedFormat));
  }
  if (!found->second.Accepts(binary)) {
    throw std::runtime_error("CHIRB sections are incompatible with " + found->first);
  }
  return found->second.create(binary, projectRoot, found->first);
}

} // namespace retro
