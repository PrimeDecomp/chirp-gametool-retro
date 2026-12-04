#pragma once
#include "PrimeProject.hpp"

namespace retro {
Document ReadPrimeCmdl(std::span< const u8 >, const RefResolver&);
std::vector< u8 > CookPrimeCmdl(const Document&,
                                const std::function< void(const Value&) >& visit = {});
void RegisterPrimeCmdlSection();
binary::ChirpBinary EncodePrimeCmdl(const Document&);
Document DecodePrimeCmdl(binary::ChirpBinary&, const fs::path&, std::string_view);
} // namespace retro
