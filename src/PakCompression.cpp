#include "retro/PakFactory.hpp"
#include <athena/MemoryReader.hpp>
#include <lzokay.hpp>
#include <zlib.h>

namespace retro {
namespace {
u32 ReadSize(std::span< const u8 > bytes) {
  if (bytes.size() < 4)
    throw std::runtime_error("missing PAK decompressed size");
  athena::io::MemoryReader in(bytes.data(), bytes.size());
  return in.readUint32Big();
}
size_t ReadLzoSegments(std::span< const u8 > stored, std::span< u8 > result) {
  athena::io::MemoryReader reader(stored.data(), stored.size());
  size_t written = 0;
  while (written < result.size()) {
    if (reader.position() + 2 > stored.size())
      throw std::runtime_error("truncated LZO segment");
    const int segment = reader.readInt16Big();
    const size_t count = std::abs(segment);
    if (!count || count > stored.size() - reader.position())
      throw std::runtime_error("invalid LZO segment");
    const auto source = stored.subspan(reader.position(), count);
    const auto limit = std::min< size_t >(0x4000, result.size() - written);
    size_t decoded = count;
    if (segment < 0) {
      if (count > limit)
        throw std::runtime_error("oversized literal LZO segment");
      std::copy(source.begin(), source.end(), result.begin() + written);
    } else if (lzokay::decompress(source.data(), source.size(), result.data() + written, limit,
                                  decoded) != lzokay::EResult::Success ||
               !decoded) {
      throw std::runtime_error("invalid compressed LZO segment");
    }
    written += decoded;
    reader.seek(count, athena::SeekOrigin::Current);
  }
  return reader.position();
}
} // namespace
std::vector< u8 > DecompressZlib(const SPakEntry&, std::span< const u8 > bytes) {
  const auto size = ReadSize(bytes);
  std::vector< u8 > result(std::max< u32 >(1, size));
  uLongf length = result.size();
  if (uncompress(result.data(), &length, bytes.data() + 4, bytes.size() - 4) != Z_OK ||
      length != size)
    throw std::runtime_error("invalid zlib PAK resource");
  result.resize(size);
  return result;
}
std::vector< u8 > DecompressLzo(const SPakEntry&, std::span< const u8 > bytes) {
  std::vector< u8 > result(ReadSize(bytes));
  ReadLzoSegments(bytes.subspan(4), result);
  return result;
}
std::vector< u8 > DecompressCmpd(const SPakEntry&, std::span< const u8 > bytes) {
  if (bytes.size() < 8 || std::memcmp(bytes.data(), "CMPD", 4) != 0)
    throw std::runtime_error("missing CMPD header");
  athena::io::MemoryReader in(bytes.data() + 4, bytes.size() - 4);
  const auto count = in.readUint32Big();
  if (count > (bytes.size() - 8) / 8)
    throw std::runtime_error("truncated CMPD directory");
  auto data = bytes.subspan(8 + size_t(count) * 8);
  std::vector< u8 > result;
  for (u32 i = 0; i < count; ++i) {
    const auto packed = in.readUint32Big() & 0xffffff;
    const auto size = in.readUint32Big();
    if (packed > data.size() || size > result.max_size() - result.size())
      throw std::runtime_error("invalid CMPD block extent");
    const auto start = result.size();
    result.resize(start + size);
    if (packed == size)
      std::copy_n(data.begin(), size, result.begin() + start);
    else if (ReadLzoSegments(data.first(packed), std::span(result).subspan(start)) != packed)
      throw std::runtime_error("CMPD block length mismatch");
    data = data.subspan(packed);
  }
  return result;
}
} // namespace retro
