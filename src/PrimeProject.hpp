#pragma once
#include "Sections.hpp"
#include "retro/PakFactory.hpp"
#include "retro/ResourceExport.hpp"
#include <set>

namespace retro {
using RefResolver = std::function< SChildReference(const SObjectTag&) >;
Value WriteReference(const SObjectTag& tag, const SChildReference& reference);
SObjectTag ReadReference(const Value& value);
void ExportPrimePaks(std::vector< fs::path > inputs, const fs::path& project,
                     const CResourceNames* names, std::optional< SObjectTag > rootAsset = {});
bool IsPrimeDocument(std::string_view type);
Document ReadPrimeAsset(std::string_view type, std::span< const u8 > input,
                        const RefResolver& resolve);
std::vector< u8 > CookPrimeAsset(const Document& doc,
                                 const std::function< void(const Value&) >& visit = {});
Document ReadProjectDocument(const fs::path& path, const fs::path& root);
void CookPrimePak(const Document& doc, const fs::path& project,
                  const std::optional< fs::path >& animationSource, std::ostream& output);
binary::ChirpBinary EncodePrime(const Document& doc);
Document DecodePrime(binary::ChirpBinary& file, const fs::path&, std::string_view type);
} // namespace retro
