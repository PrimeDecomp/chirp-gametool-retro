#pragma once

#include "libchirp-text/ChirpTextDocument.hpp"
#include "libchirp/gx/Texture.hpp"

#include "retro/AssetPools.hpp"
#include <iosfwd>
#include <optional>

namespace retro {

// The index image and palette retain their own dimensions and texture formats.
struct SRetroTexture {
  chirp::gx::ChirpTexture texture;
  std::shared_ptr< const chirp::gx::ChirpTexture > palette;

  // Palette entries in row order, ready for a GX TLUT.
  std::vector< u8 > GetPaletteData() const;
};

SRetroTexture LoadRetroTexture(const std::filesystem::path& path,
                               const std::filesystem::path& projectRoot);

SRetroTexture LoadRetroTexture(const std::filesystem::path& path,
                               const std::filesystem::path& projectRoot, SAssetPools& pools);

// Write a native Prime CMPR TXTR from a texture CHIRM or its Retro wrapper.
void CookPrimeTxtr(const std::filesystem::path& path, const std::filesystem::path& projectRoot,
                   std::ostream& output);

// Recover the stored payload extent and mip choices from an existing texture.
chirp::text::ChirpTextDocument DescribeRetroTexture(const chirp::gx::ChirpTexture& original,
                                                    const std::filesystem::path& definition,
                                                    const std::filesystem::path& projectRoot);

} // namespace retro
