#pragma once

#include "Sections.hpp"
#include "retro/RetroTexture.hpp"

namespace retro {
struct STextureReferences {
  std::string texture;
  std::optional< std::string > palette;
  std::optional< size_t > storedImageBytes;
  std::vector< std::optional< std::string > > mipmaps;
};

Document MakeTextureDocument(const STextureReferences& refs);
STextureReferences ReadTextureReferences(const Document& document);
binary::ChirpBinary ConsumeTextureReferences(STextureReferences references, const fs::path& root);
SRetroTexture ResolveTextureReferences(STextureReferences& references, const fs::path& root);
bool IsRetroTexture(const binary::ChirpBinary& binary);
Document ProduceTextureReferences(binary::ChirpBinary& binary, const fs::path&, std::string_view);
gx::ChirpTexture LoadTextureComponent(const std::string& reference, const fs::path& root);
} // namespace retro
