#pragma once
#include "PrimeProject.hpp"

namespace retro {
struct PrimeSlot {
  u32 descriptor;
  bool packedUv;
};
std::vector< PrimeSlot > CookModelMaterialSets(const Tuple& paths, const fs::path& root,
                                               Section& destination);
} // namespace retro
