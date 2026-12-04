#include "retro/PakFactory.hpp"

#include <fstream>

namespace retro {
namespace {
class CFileSource final : public IPakSource {
  std::filesystem::path m_path;
  u64 m_size;

public:
  explicit CFileSource(const std::filesystem::path& path)
  : m_path(path), m_size(std::filesystem::file_size(path)) {}
  u64 Size() const override { return m_size; }
  void Read(u64 offset, std::span< u8 > out) const override {
    std::ifstream stream(m_path, std::ios::binary);
    if (offset > m_size || out.size() > m_size - offset ||
        !stream.seekg(offset).read(reinterpret_cast< char* >(out.data()), out.size()))
      throw std::runtime_error("cannot read PAK file");
  }
};

} // namespace

std::shared_ptr< const IPakSource > OpenPakFile(const std::filesystem::path& path) {
  return std::make_shared< CFileSource >(path);
}

void CPakFactory::AddPak(std::shared_ptr< const IPakSource > source, const PakReader& readDirectory,
                         PakDecompressor decompress) {
  if (!source || !readDirectory || !decompress)
    throw std::invalid_argument("incomplete PAK mount");
  auto directory = readDirectory(*source);
  auto mount = std::make_shared< SMount >(SMount{source, std::move(decompress)});
  decltype(m_resources) entries;
  for (const auto& entry : directory.entries) {
    if (entry.offset > source->Size() || entry.size > source->Size() - entry.offset)
      throw std::runtime_error("invalid PAK resource extent");
    entries.try_emplace(entry.tag, SResource{mount, entry});
  }
  std::unique_lock guard(m_mutex);
  m_resources.merge(entries);
  m_names.merge(directory.names);
}

void CResourceDecoders::Register(chirp::FourCC type, Decoder decoder) {
  std::unique_lock guard(m_mutex);
  if (!decoder || !m_decoders.emplace(type, std::move(decoder)).second)
    throw std::invalid_argument("empty or duplicate resource decoder");
}

const CResourceDecoders::Decoder* CResourceDecoders::Find(chirp::FourCC type) const {
  std::shared_lock guard(m_mutex);
  auto it = m_decoders.find(type);
  if (it != m_decoders.end())
    return &it->second;
  return m_common ? m_common->Find(type) : nullptr;
}

CPakFactory::CPakFactory(std::shared_ptr< const CResourceDecoders > decoders)
: m_decoders(std::move(decoders)) {
  if (!m_decoders)
    throw std::invalid_argument("PAK factory requires a decoder registry");
}

std::vector< u8 > CPakFactory::ReadResource(const SObjectTag& tag) const {
  std::shared_lock guard(m_mutex);
  auto it = m_resources.find(tag);
  if (it == m_resources.end())
    throw std::runtime_error("resource is absent from mounted PAKs");
  const auto [mount, entry] = it->second;
  guard.unlock();
  std::vector< u8 > data(entry.size);
  mount->source->Read(entry.offset, data);
  return entry.compression ? mount->decompress(entry, data) : std::move(data);
}
bool CPakFactory::CanBuild(const SObjectTag& tag) const {
  std::shared_lock guard(m_mutex);
  return m_resources.contains(tag) && m_decoders->Find(tag.type);
}
std::optional< SObjectTag > CPakFactory::GetResourceIdByName(std::string_view name) const {
  std::shared_lock guard(m_mutex);
  auto it = m_names.find(name);
  if (it == m_names.end())
    return {};
  return it->second;
}
std::shared_ptr< const std::any > CPakFactory::Build(const SObjectTag& tag,
                                                     const CVParamTransfer& params) {
  const auto* decoder = m_decoders->Find(tag.type);
  if (!decoder)
    throw std::runtime_error("no decoder for " + tag.type.toString());
  auto data = ReadResource(tag);
  return std::make_shared< const std::any >((*decoder)(tag, data, params));
}
} // namespace retro
