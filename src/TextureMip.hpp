#pragma once

#include "libchirp/gx/Texture.hpp"
#include <optional>
#include <span>

namespace retro {
bool ValidTextureIndices(const chirp::gx::ChirpTexture& image, size_t count);
size_t TextureLevelSize(chirp::gx::TexFmt format, unsigned width, unsigned height);
std::optional< std::vector< u8 > > GenerateTextureMip(chirp::gx::TexFmt format, unsigned width,
                                                      unsigned height,
                                                      std::span< const u8 > previous);
} // namespace retro
