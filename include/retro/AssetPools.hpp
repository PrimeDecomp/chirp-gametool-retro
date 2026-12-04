#pragma once

#include "libchirp/gx/Texture.hpp"

#include <memory>
#include <string>
#include <unordered_map>

namespace retro {
// Keys are complete content descriptions. unordered_map compares them on a hash collision.
template < class T, class Hash = std::hash< std::string > >
class CAssetPool {
public:
  std::shared_ptr< const T > Intern(std::string key, T value) {
    auto existing = m_entries.find(key);
    if (existing != m_entries.end())
      return existing->second;
    auto shared = std::make_shared< const T >(std::move(value));
    m_entries.emplace(std::move(key), shared);
    return shared;
  }
  std::shared_ptr< const T > Find(const std::string& key) const {
    auto found = m_entries.find(key);
    return found == m_entries.end() ? nullptr : found->second;
  }
  size_t Size() const { return m_entries.size(); }

private:
  std::unordered_map< std::string, std::shared_ptr< const T >, Hash > m_entries;
};

struct SMaterialBinding;
struct STevSetup;
struct SAssetPools {
  CAssetPool< std::string > commonData;
  CAssetPool< chirp::gx::ChirpTexture > palettes;
  CAssetPool< STevSetup > tevSetups;
  CAssetPool< SMaterialBinding > materials;
};
} // namespace retro
