#include "retro/PakFactory.hpp"

namespace retro {
namespace {
// Cache the directory in pages so opening a disc archive does not seek for every word.
class CDirectoryReader {
  const IPakSource& m_source;
  std::array< u8, 8192 > m_page;
  u64 m_position = 0;
  size_t m_available = 0;
  size_t m_cursor = 0;
  u64 m_end;

public:
  explicit CDirectoryReader(const IPakSource& source)
  : CDirectoryReader(source, 0, source.Size()) {}
  CDirectoryReader(const IPakSource& source, u64 offset, u64 size)
  : m_source(source), m_position(offset), m_end(offset + size) {}
  u64 Position() const { return m_position; }
  u64 Remaining() const { return m_end - m_position; }
  u8 ReadByte() {
    if (!m_available) {
      m_available = std::min< u64 >(m_page.size(), Remaining());
      if (!m_available)
        throw std::runtime_error("truncated PAK directory");
      m_cursor = 0;
      m_source.Read(m_position, std::span(m_page).first(m_available));
    }
    --m_available;
    ++m_position;
    return m_page[m_cursor++];
  }
  u32 ReadWord() {
    u32 result = 0;
    for (int i = 0; i < 4; ++i)
      result = result << 8 | ReadByte();
    return result;
  }
  chirp::FourCC ReadType() {
    char type[4];
    for (auto& c : type)
      c = char(ReadByte());
    return chirp::FourCC(type);
  }
  SObjectTag ReadTag(bool wide) {
    auto type = ReadType();
    u64 id = ReadWord();
    if (wide)
      id = (id << 32) | ReadWord();
    return {type, id};
  }
  std::string ReadCString() {
    std::string result;
    while (char c = char(ReadByte()))
      result.push_back(c);
    return result;
  }
  std::string ReadName() {
    const auto size = ReadWord();
    if (size > Remaining())
      throw std::runtime_error("truncated PAK name");
    std::string name(size, '\0');
    for (auto& c : name)
      c = char(ReadByte());
    return name;
  }
};

void ReadEntries(CDirectoryReader& reader, SPakDirectory& directory, bool wide, u64 base,
                 u64 extent) {
  const u32 count = reader.ReadWord();
  if (count > reader.Remaining() / (wide ? 24 : 20))
    throw std::runtime_error("truncated PAK entry table");
  for (u32 i = 0; i < count; ++i) {
    const auto compression = reader.ReadWord();
    const auto tag = reader.ReadTag(wide);
    const auto size = reader.ReadWord(), offset = reader.ReadWord();
    if (offset > extent || size > extent - offset)
      throw std::runtime_error("entry extends beyond PAK data");
    directory.entries.push_back({tag, base + offset, size, compression});
  }
}
} // namespace
SPakDirectory ReadPak35(const IPakSource& source) {
  CDirectoryReader reader(source);
  if (reader.ReadWord() != 0x00030005 || reader.ReadWord() != 0)
    throw std::runtime_error("expected PAK 3.5");
  SPakDirectory directory;
  for (auto count = reader.ReadWord(); count; --count) {
    const auto tag = reader.ReadTag(false);
    if (!directory.names.emplace(reader.ReadName(), tag).second)
      throw std::runtime_error("duplicate PAK resource name");
  }
  ReadEntries(reader, directory, false, 0, source.Size());
  return directory;
}
SPakDirectory ReadPakV2(const IPakSource& source) {
  CDirectoryReader header(source);
  if (header.ReadWord() != 2)
    throw std::runtime_error("expected PAK version 2");
  auto headerSize = header.ReadWord();
  if (headerSize < 24 || headerSize % 64 || headerSize > source.Size())
    throw std::runtime_error("invalid PAK header size");
  CDirectoryReader toc(source, headerSize, source.Size() - headerSize);
  const auto count = toc.ReadWord();
  if (count > toc.Remaining() / 8)
    throw std::runtime_error("truncated PAK section table");
  u64 offset = (toc.Position() + 8ull * count + 63) & ~u64(63);
  std::map< chirp::FourCC, std::pair< u64, u32 > > sections;
  for (u32 i = 0; i < count; ++i) {
    auto type = toc.ReadType();
    auto size = toc.ReadWord();
    if (offset > source.Size() || size > source.Size() - offset ||
        !sections.try_emplace(type, offset, size).second)
      throw std::runtime_error("invalid PAK section");
    offset += size;
  }
  constexpr chirp::FourCC namesType("STRG"), tableType("RSHD"), dataType("DATA");
  if (!sections.contains(namesType) || !sections.contains(tableType) ||
      !sections.contains(dataType))
    throw std::runtime_error("missing PAK directory section");
  auto [namesOffset, namesSize] = sections.at(namesType);
  CDirectoryReader names(source, namesOffset, namesSize);
  SPakDirectory directory;
  for (auto n = names.ReadWord(); n; --n) {
    auto name = names.ReadCString();
    if (!directory.names.emplace(std::move(name), names.ReadTag(true)).second)
      throw std::runtime_error("duplicate PAK resource name");
  }
  auto [tableOffset, tableSize] = sections.at(tableType);
  auto [dataOffset, dataSize] = sections.at(dataType);
  CDirectoryReader table(source, tableOffset, tableSize);
  ReadEntries(table, directory, true, dataOffset, dataSize);
  return directory;
}
} // namespace retro
