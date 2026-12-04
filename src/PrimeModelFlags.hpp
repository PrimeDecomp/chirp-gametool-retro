#pragma once
#include "Sections.hpp"
#include <array>
#include <format>

namespace retro {
inline constexpr std::array< std::pair< std::string_view, u32 >, 3 > kPrimeModelFlags{
    {{"CMDL.Skinned", 1}, {"CMDL.FixedPointNormals", 2}, {"CMDL.PackedUVs", 4}}};

inline std::optional< s64 > FindPrimeModelFlag(std::string_view name) {
  for (auto [symbol, bit] : kPrimeModelFlags)
    if (name == symbol)
      return bit;
  return {};
}

inline std::string FormatPrimeModelFlags(const Value& value, bool symbolic) {
  auto mask = AsInteger(value);
  Require(mask >= 0 && u64(mask) <= UINT32_MAX, "CMDL model flags exceed 32 bits");
  u32 remaining = u32(mask);
  std::string result;
  auto append = [&](std::string_view term) {
    if (!result.empty())
      result += " | ";
    result += term;
  };
  for (auto [symbol, bit] : kPrimeModelFlags) {
    if (remaining & bit) {
      append(symbolic ? std::string(symbol) : std::format("0x{:X}", bit));
      remaining &= ~bit;
    }
  }
  if (remaining || result.empty())
    append(std::format("0x{:X}", remaining));
  return result;
}
} // namespace retro
