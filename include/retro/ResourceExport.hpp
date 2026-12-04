#pragma once

#include "retro/ObjectStore.hpp"
#include "retro/ResourceNames.hpp"

#include <functional>
#include <set>
#include <span>
#include <variant>
#include <vector>

namespace retro {
// A known cooked path is sufficient to reconstruct its Prime ID. An unmapped
// resource explicitly retains the ID found in the game.
using PrimeIdentity = std::variant< u32, std::string >;
u32 PrimeAssetId(const PrimeIdentity& identity);
u64 ResourceHash(std::span< const u8 > bytes);

struct SChildReference {
  PrimeIdentity identity;
  std::string document;
};

SChildReference DescribePrimeReference(const SObjectTag& tag, const CResourceNames* names);

class CResourceExportPool {
public:
  using Hash = u64 (*)(std::span< const u8 >);
  using Loader = std::function< std::vector< u8 >(const SObjectTag&) >;
  explicit CResourceExportPool(Hash hash = ResourceHash) : m_hash(hash) {}
  SChildReference Resolve(const SObjectTag& tag, const Loader& load, const CResourceNames* names,
                          std::optional< std::string > namedDocument = {},
                          bool (*isEmpty)(const SObjectTag&, std::span< const u8 >) = nullptr,
                          std::function< std::vector< u8 >() > reopen = {});

private:
  struct SEntry {
    std::function< std::vector< u8 >() > read;
    size_t size;
    std::string document;
  };
  Hash m_hash;
  std::map< SObjectTag, std::vector< SEntry > > m_byIdentity;
  std::map< std::pair< chirp::FourCC, u64 >, std::vector< SEntry > > m_content;
  std::set< std::string > m_paths;
};
} // namespace retro
