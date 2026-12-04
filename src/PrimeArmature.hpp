#pragma once
#include "PrimeProject.hpp"

namespace retro {
Document PrimeArmature(const Document& cinf,
                       const std::function< const std::vector< Document >&() >& related = {});
Document PrimeSkeleton(const Document& armature);
void PackArmatureMetadata(Document&);
void UnpackArmatureMetadata(Document&);
void NameSkinBones(Document&, const Document* armature, const std::string& path);
void ResolveSkinBones(Document&, const fs::path& root);
} // namespace retro
