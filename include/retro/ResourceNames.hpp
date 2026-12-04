#pragma once

#include <filesystem>
#include <map>
#include <optional>
#include <string>
#include <vector>

namespace retro {
class CResourceNames {
public:
  explicit CResourceNames(const std::filesystem::path& map);
  // Returns the project-relative filename. Ambiguous IDs report an error.
  std::optional< std::filesystem::path > Find(std::string_view id) const;

private:
  std::map< std::string, std::vector< std::filesystem::path >, std::less<> > m_paths;
};
} // namespace retro
