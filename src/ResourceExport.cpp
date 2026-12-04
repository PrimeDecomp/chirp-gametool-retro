#include "retro/ResourceExport.hpp"
#define XXH_INLINE_ALL
#include <xxhash.h>
#include <zlib.h>

namespace retro {
u32 PrimeAssetId(const PrimeIdentity& identity) {
  if (auto id = std::get_if< u32 >(&identity))
    return *id;
  auto path = std::get< std::string >(identity);
  if (!path.starts_with("$/") || path.size() <= 2 || path.find_first_of("\\:") != path.npos ||
      path.find('\0') != path.npos ||
      std::filesystem::path(path).lexically_normal().generic_string() != path)
    throw std::invalid_argument("expected the project-relative cooked resource path");
  for (char& c : path)
    if (c >= 'A' && c <= 'Z')
      c += 'a' - 'A';
  return static_cast< u32 >(
             crc32_z(0, reinterpret_cast< const Bytef* >(path.data()), path.size())) ^
         0xffffffffu;
}

u64 ResourceHash(std::span< const u8 > bytes) { return XXH64(bytes.data(), bytes.size(), 0); }

SChildReference DescribePrimeReference(const SObjectTag& tag, const CResourceNames* names) {
  if (tag.id > UINT32_MAX)
    throw std::invalid_argument("expected a Prime 32-bit asset ID");
  auto hex = std::format("{:08X}", tag.id);
  PrimeIdentity identity = static_cast< u32 >(tag.id);
  auto path = std::format("$/assets/{}/{}.chirm", tag.type.toString(), hex);
  if (auto name = names ? names->Find(hex) : std::nullopt) {
    identity = "$/" + name->generic_string();
    if (PrimeAssetId(identity) != tag.id)
      throw std::runtime_error("cooked path does not reproduce asset ID " + hex);
    path = std::get< std::string >(identity) + ".chirm";
  }
  return {identity, path};
}

SChildReference CResourceExportPool::Resolve(const SObjectTag& tag, const Loader& load,
                                             const CResourceNames* names,
                                             std::optional< std::string > namedDocument) {
  auto [identity, path] = DescribePrimeReference(tag, names);
  if (namedDocument && std::holds_alternative< u32 >(identity))
    path = *namedDocument;
  auto bytes = load(tag);
  auto& bucket = m_content[{tag.type, m_hash(bytes)}];
  auto match = std::ranges::find(bucket, bytes, &SEntry::bytes);
  if (match == bucket.end()) {
    if (m_paths.contains(path)) {
      const auto base = path.substr(0, path.size() - 6);
      path = std::format("{}-{:016X}.chirm", base, m_hash(bytes));
      for (size_t i = 1; m_paths.contains(path); ++i)
        path = std::format("{}-{:016X}-{}.chirm", base, m_hash(bytes), i);
    }
    m_paths.insert(path);
    bucket.push_back({std::move(bytes), path});
  } else
    path = match->document;
  return {identity, path};
}
} // namespace retro
