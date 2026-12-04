#pragma once

#include "libchirp-text/ChirpTextDocument.hpp"
#include "libchirp/ChirpBinary.hpp"

namespace retro {

// Register the Retro binary section readers before importing a CHIRB with libchirp.
void RegisterPrimeSections();

// Read a CHIRM project and construct a binary from its registered sections.
chirp::binary::ChirpBinary Consume(const std::filesystem::path& source,
                                   const std::filesystem::path& projectRoot);

// Convert a binary to a CHIRM document and extract its referenced image files.
chirp::text::ChirpTextDocument Produce(chirp::binary::ChirpBinary& binary,
                                       const std::filesystem::path& projectRoot,
                                       std::string_view format = {});

void WriteDocument(std::ostream& stream, const chirp::text::ChirpTextDocument& document);
} // namespace retro
