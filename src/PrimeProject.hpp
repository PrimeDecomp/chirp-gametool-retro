#pragma once
#include "Sections.hpp"
#include "retro/PakFactory.hpp"
#include "retro/ResourceExport.hpp"
#include <set>

namespace retro {
using RefResolver = std::function< SChildReference(const SObjectTag&) >;
Value WriteReference(const SObjectTag& tag, const SChildReference& reference);
Value ChildPath(const SChildReference&);
SChildReference ParseChildPath(const Value&, std::string_view type);
SChildReference ParseTypedReference(const Value&);
SObjectTag ReadReference(const Value& value);
void ExportPrimePaks(std::vector< fs::path > inputs, const fs::path& project,
                     const CResourceNames* names, std::optional< SObjectTag > rootAsset = {},
                     const fs::path& materialCatalog = {});
using PartCallback = std::function< void(std::string_view, std::span< const u8 >, Value&) >;
bool EmptyAncsComponent(std::string_view, const Value&);
void TrimPrimeStoragePadding(const SObjectTag&, std::vector< u8 >&);
bool EmptyPrimeResource(const SObjectTag&, std::span< const u8 >);
bool IsPartReference(const Value&, std::string_view kind = {});
void NormalizePartLinks(Value&, unsigned depth = 0);
void ConvertMixedLinks(Document&, bool compact);
void ExpandAncs(Document&, const fs::path&);
using MaterialNames = std::map< std::string, std::string >;
using MaterialWriter = std::function< void(const std::string&, const Document&) >;
std::vector< std::span< const u8 > > PrimeMaterialSections(std::span< const u8 >, bool area);
std::vector< SObjectTag > PrimeModelTextures(std::span< const u8 >, bool area);
void UncookPrimeMaterialSet(std::span< const u8 > section, const std::string& folder,
                            const std::string& setName, const MaterialNames&, const RefResolver&,
                            const MaterialWriter&, std::map< std::string, std::string >& programs);
std::optional< Document > ReadPrimeTexture(std::span< const u8 >, const fs::path&,
                                           const SChildReference&);
bool IsPrimeDocument(std::string_view type);
Document ReadPrimeAsset(std::string_view type, std::span< const u8 > input,
                        const RefResolver& resolve, const PartCallback& part = {});
std::vector< u8 > CookPrimeAsset(const Document& doc,
                                 const std::function< void(const Value&) >& visit = {});
enum class EPrimeCookTarget { GameCube, Trilogy };
Document CompilePrimeModel(const Document& model, const fs::path& root, EPrimeCookTarget target);
Document ReadProjectDocument(const fs::path& path, const fs::path& root);
void CookPrimePak(const Document& doc, const fs::path& project,
                  const std::optional< fs::path >& animationSource, EPrimeCookTarget target,
                  std::ostream& output);
binary::ChirpBinary EncodePrime(const Document& doc);
Document DecodePrime(binary::ChirpBinary& file, const fs::path&, std::string_view type);
} // namespace retro
