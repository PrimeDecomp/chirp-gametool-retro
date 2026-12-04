#include "retro/PakFactory.hpp"

#include <mutex>
#include <nod.h>
#include <stdexcept>

namespace retro {
namespace {
using Handle = std::unique_ptr< NodHandle, decltype(&nod_free) >;
void ThrowNodError(std::string_view operation) {
  const auto* error = nod_error_message();
  throw std::runtime_error(std::string(operation) + (error ? std::string(": ") + error : ""));
}
class CDiscPak final : public IPakSource {
  Handle m_disc{nullptr, nod_free}, m_partition{nullptr, nod_free}, m_file{nullptr, nod_free};
  u32 m_size = 0;
  mutable std::mutex m_mutex;

public:
  CDiscPak(const std::filesystem::path& image, std::string_view pakPath) {
    NodHandle* result = nullptr;
    const auto path = image.u8string();
    if (nod_disc_open(reinterpret_cast< const char* >(path.c_str()), nullptr, &result) !=
        NOD_RESULT_OK)
      ThrowNodError("cannot open disc image");
    m_disc.reset(result);
    if (nod_disc_open_partition_kind(m_disc.get(), NOD_PARTITION_KIND_DATA, nullptr, &result) !=
        NOD_RESULT_OK)
      ThrowNodError("cannot open data partition");
    m_partition.reset(result);
    NodNodeKind kind;
    const auto index =
        nod_partition_find_file(m_partition.get(), std::string(pakPath).c_str(), &kind, &m_size);
    if (index == NOD_FST_STOP || kind != NOD_NODE_KIND_FILE)
      throw std::runtime_error("missing PAK file in disc data partition: " + std::string(pakPath));
    if (nod_partition_open_file(m_partition.get(), index, &result) != NOD_RESULT_OK)
      ThrowNodError("cannot open disc PAK");
    m_file.reset(result);
  }
  u64 Size() const override { return m_size; }
  void Read(u64 offset, std::span< u8 > out) const override {
    if (offset > m_size || out.size() > m_size - offset)
      throw std::runtime_error("read outside disc PAK");
    std::lock_guard guard(m_mutex);
    if (nod_seek(m_file.get(), static_cast< int64_t >(offset), SEEK_SET) < 0)
      ThrowNodError("disc PAK seek failed");
    while (!out.empty()) {
      auto got = nod_read(m_file.get(), out.data(), out.size());
      if (got < 0)
        ThrowNodError("disc PAK read failed");
      if (!got)
        throw std::runtime_error("unexpected end of disc PAK");
      out = out.subspan(got);
    }
  }
};
} // namespace
std::shared_ptr< const IPakSource > OpenDiscPak(const std::filesystem::path& image,
                                                std::string_view pakPath) {
  return std::make_shared< CDiscPak >(image, pakPath);
}
} // namespace retro
