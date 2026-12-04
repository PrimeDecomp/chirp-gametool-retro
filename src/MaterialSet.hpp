#pragma once

#include "Sections.hpp"
#include "retro/MaterialSet.hpp"

namespace retro {
Document ReadProjectDocument(const fs::path& path, const fs::path& root);
void PackModelMaterialSets(Document& document);
void UnpackModelMaterialSets(Document& document);
std::shared_ptr< const SMaterialBinding > ReadPrimeMaterialBinding(const Document&, const fs::path&,
                                                                   SAssetPools&);
bool IsMaterialExtension(std::string_view type);
void ValidateMaterialExtension(const Document& document, const fs::path& root, SAssetPools& pools);
binary::ChirpBinary EncodeMaterialExtension(const Document& doc);
Document DecodeMaterialExtension(binary::ChirpBinary& file, const fs::path& root,
                                 std::string_view type);
bool HasExtension(const binary::ChirpBinary& file, std::string_view type);
} // namespace retro
