#include "TextureMip.hpp"

#include <algorithm>
#include <stdexcept>

namespace retro {
namespace {
using chirp::gx::TexFmt;

struct STile {
  unsigned width;
  unsigned height;
  unsigned bytes;
};

STile Layout(TexFmt format) {
  switch (format) {
  case TexFmt::C4:
  case TexFmt::I4:
  case TexFmt::CMPR:
    return {8, 8, 32};
  case TexFmt::I8:
  case TexFmt::C8:
  case TexFmt::IA4:
    return {8, 4, 32};
  case TexFmt::RGBA8:
    return {4, 4, 64};
  case TexFmt::IA8:
  case TexFmt::RGB565:
  case TexFmt::RGB5A3:
  case TexFmt::C14X2:
    return {4, 4, 32};
  default:
    throw std::runtime_error("unsupported GX mip format");
  }
}

size_t TileOffset(STile tile, unsigned width, unsigned x, unsigned y) {
  const size_t stride = (width + tile.width - 1) / tile.width;
  return ((y / tile.height) * stride + x / tile.width) * tile.bytes;
}
} // namespace

size_t TextureLevelSize(TexFmt format, unsigned width, unsigned height) {
  const auto tile = Layout(format);
  return size_t((width + tile.width - 1) / tile.width) *
         ((height + tile.height - 1) / tile.height) * tile.bytes;
}

bool ValidTextureIndices(const chirp::gx::ChirpTexture& image, size_t count) {
  auto bytes = std::span(image.GetImageData());
  const auto format = image.GetFormat();
  const auto tile = Layout(format);
  for (unsigned level = 0; level < image.GetMipCount() && !bytes.empty(); ++level) {
    const auto width = std::max(1u, unsigned(image.GetWidth()) >> level);
    const auto height = std::max(1u, unsigned(image.GetHeight()) >> level);
    const auto length = std::min(bytes.size(), TextureLevelSize(format, width, height));
    for (unsigned y = 0; y < height; ++y) {
      for (unsigned x = 0; x < width; ++x) {
        const auto pos = TileOffset(tile, width, x, y);
        const unsigned pixel = (y % tile.height) * tile.width + x % tile.width;
        const size_t offset = pos + (format == TexFmt::C4   ? pixel / 2
                                     : format == TexFmt::C8 ? pixel
                                                            : 2 * pixel);
        if (offset >= length || (format == TexFmt::C14X2 && offset + 1 >= length))
          continue;
        unsigned index = bytes[offset];
        if (format == TexFmt::C4)
          index = (index >> (pixel % 2 ? 0 : 4)) & 15;
        else if (format == TexFmt::C14X2)
          index = ((index << 8) | bytes[offset + 1]) & 0x3fff;
        if (index >= count)
          return false;
      }
    }
    bytes = bytes.subspan(length);
  }
  return true;
}

} // namespace retro
