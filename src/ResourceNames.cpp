#include "retro/ResourceNames.hpp"

#include <algorithm>
#include <fstream>
#include <nlohmann/json.hpp>
#include <stdexcept>

namespace retro {
namespace {
std::string NormalizeId(std::string_view id) {
  if (id.starts_with("0x") || id.starts_with("0X"))
    id.remove_prefix(2);
  if ((id.size() != 8 && id.size() != 16) ||
      id.find_first_not_of("0123456789abcdefABCDEF") != id.npos)
    throw std::runtime_error("expected an 8- or 16-digit hexadecimal resource ID");
  std::string result(id);
  for (char& c : result)
    if (c >= 'A' && c <= 'F')
      c += 'a' - 'A';
  return result;
}
} // namespace

CResourceNames::CResourceNames(const std::filesystem::path& map) {
  std::ifstream input(map);
  if (!input)
    throw std::runtime_error("cannot open resource name map: " + map.string());
  auto entries = nlohmann::json::parse(input);
  if (!entries.is_object())
    throw std::runtime_error("expected a prime-dehashing path-to-ID object");
  for (auto& [name, id] : entries.items()) {
    if (!name.starts_with("$/") || name.find_first_of("\\:") != name.npos ||
        name.find('\0') != name.npos)
      throw std::runtime_error("invalid resource filename: " + name);
    std::filesystem::path path(name.substr(2));
    if (path.empty() || path.is_absolute() || !path.has_filename() ||
        std::ranges::find(path, "..") != path.end() || std::ranges::find(path, ".") != path.end())
      throw std::runtime_error("invalid resource filename: " + name);
    m_paths[NormalizeId(id.get< std::string >())].push_back(std::move(path));
  }
}
std::optional< std::filesystem::path > CResourceNames::Find(std::string_view id) const {
  auto found = m_paths.find(NormalizeId(id));
  if (found == m_paths.end())
    return {};
  if (found->second.size() != 1)
    throw std::runtime_error("ambiguous resource ID: " + std::string(id));
  return found->second.front();
}
} // namespace retro
