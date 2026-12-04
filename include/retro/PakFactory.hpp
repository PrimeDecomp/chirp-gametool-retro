#pragma once

#include "retro/ObjectStore.hpp"

#include <filesystem>
#include <functional>
#include <shared_mutex>
#include <span>
#include <vector>

namespace retro {
struct SCookedModel;
class IPakSource {
public:
  virtual ~IPakSource() = default;
  virtual u64 Size() const = 0;
  virtual void Read(u64 offset, std::span< u8 > out) const = 0;
};
std::shared_ptr< const IPakSource > OpenPakFile(const std::filesystem::path& path);

std::shared_ptr< const IPakSource > OpenDiscPak(const std::filesystem::path& image,
                                                std::string_view pakPath);

struct SPakEntry {
  SObjectTag tag;
  u64 offset;
  size_t size;
  u32 compression;
};
struct SPakDirectory {
  std::map< std::string, SObjectTag, std::less<> > names;
  std::vector< SPakEntry > entries;
};
using PakReader = std::function< SPakDirectory(const IPakSource&) >;
using PakDecompressor = std::function< std::vector< u8 >(const SPakEntry&, std::span< const u8 >) >;

SPakDirectory ReadPak35(const IPakSource& source);
SPakDirectory ReadPakV2(const IPakSource& source);
std::vector< u8 > DecompressZlib(const SPakEntry&, std::span< const u8 > bytes);
std::vector< u8 > DecompressLzo(const SPakEntry&, std::span< const u8 > bytes);
std::vector< u8 > DecompressCmpd(const SPakEntry&, std::span< const u8 > bytes);

class CResourceDecoders {
public:
  using Decoder =
      std::function< std::any(const SObjectTag&, std::span< const u8 >, const CVParamTransfer&) >;
  explicit CResourceDecoders(std::shared_ptr< const CResourceDecoders > common = {})
  : m_common(std::move(common)) {}
  void Register(chirp::FourCC type, Decoder decoder);
  using ModelDecoder = std::function< SCookedModel(const SObjectTag&, std::span< const u8 >,
                                                   const CVParamTransfer&) >;
  void RegisterModel(chirp::FourCC type, ModelDecoder decode);
  const Decoder* Find(chirp::FourCC type) const;

private:
  std::shared_ptr< const CResourceDecoders > m_common;
  std::map< chirp::FourCC, Decoder > m_decoders;
  mutable std::shared_mutex m_mutex;
};

class CPakFactory final : public IFactory {
public:
  explicit CPakFactory(std::shared_ptr< const CResourceDecoders > decoders);
  void AddPak(std::shared_ptr< const IPakSource > pak, const PakReader& readDirectory,
              PakDecompressor decompress);
  std::vector< u8 > ReadResource(const SObjectTag& tag) const;
  bool CanBuild(const SObjectTag& tag) const override;
  std::optional< SObjectTag > GetResourceIdByName(std::string_view name) const override;
  std::shared_ptr< const std::any > Build(const SObjectTag&, const CVParamTransfer&) override;

private:
  struct SMount {
    std::shared_ptr< const IPakSource > source;
    PakDecompressor decompress;
  };
  struct SResource {
    std::shared_ptr< const SMount > mount;
    SPakEntry entry;
  };
  mutable std::shared_mutex m_mutex;
  std::map< SObjectTag, SResource > m_resources;
  std::map< std::string, SObjectTag, std::less<> > m_names;
  std::shared_ptr< const CResourceDecoders > m_decoders;
};
} // namespace retro
