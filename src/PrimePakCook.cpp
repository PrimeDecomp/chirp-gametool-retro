#include "PrimeArmature.hpp"
#include "PrimeProject.hpp"
#include "retro/RetroTexture.hpp"
#include <fstream>
#include <sstream>

namespace retro {
namespace {
void Word(std::ostream& out, u32 n) {
  std::array< u8, 4 > bytes{u8(n >> 24), u8(n >> 16), u8(n >> 8), u8(n)};
  out.write(reinterpret_cast< const char* >(bytes.data()), 4);
}
void Tag(std::ostream& out, const SObjectTag& tag) {
  out.write(tag.type.getChars(), 4);
  Word(out, tag.id);
}
void Align(std::ostream& out) {
  while (static_cast< u64 >(out.tellp()) % 32)
    out.put(char(0xff));
}

class CPakCook {
  const fs::path& m_root;
  EPrimeCookTarget m_target;
  const std::optional< fs::path >& m_animations;
  std::map< std::string, SObjectTag > m_names;
  std::map< SObjectTag, std::vector< u8 > > m_payloads;
  std::map< SObjectTag, std::string > m_paths;

  std::map< SObjectTag, std::string > m_index;
  void ReadIndex(const std::string& path) {
    Require(path.starts_with("$/"), "expected project-relative resource index");
    auto doc = ReadProjectDocument(ResolveProjectPath(m_root, path), m_root);
    Require(doc.mTypeName == "retro_resource_paths" && doc.mSections.size() == 1 &&
                doc.mSections[0].mName == "resources",
            "invalid resource path index");
    for (const auto& row : doc.mSections[0].mRows) {
      auto& f = row.mFields;
      Require(f.size() == 3, "invalid resource path entry");
      auto tag = ReadReference(MakeTuple(AsString(f[0]), f[1]));
      auto file = AsString(f[2]);
      Require(file.starts_with("$/") && file.ends_with(".chirm"), "invalid indexed document");
      Require(m_index.emplace(tag, file).second, "duplicate indexed resource ID");
    }
  }
  void Collect(const Value& ref) {
    auto tag = ReadReference(ref);
    auto resource = ParseTypedReference(ref);
    auto document = resource.document;
    if (std::holds_alternative< u32 >(resource.identity)) {
      if (auto i = m_index.find(tag); i != m_index.end())
        document = i->second;
    }
    auto [it, created] = m_paths.emplace(tag, document);
    Require(created || it->second == document, "conflicting documents for one cooked identity");
    if (!created)
      return;
    auto path = ResolveProjectPath(m_root, document);
    std::vector< u8 > bytes;
    if (tag.type == "ANIM") {
      Require(fs::is_regular_file(path) && fs::file_size(path) == 0, "expected empty ANIM CHIRM");
      Require(m_animations.has_value(),
              "native animation source required to cook a PAK with ANIM children");
      auto source = *m_animations / std::format("{:08X}.ANIM", tag.id);
      std::ifstream file(source, std::ios::binary);
      Require(bool(file), "missing animation source " + source.string());
      bytes.assign(std::istreambuf_iterator< char >(file), {});
      Require(!file.bad(), "cannot read animation source");
    } else if (tag.type == "TXTR") {
      std::ostringstream output;
      CookPrimeTxtr(path, m_root, output);
      auto data = output.str();
      bytes.assign(data.begin(), data.end());
    } else {
      auto child = ReadProjectDocument(path, m_root);
      if (tag.type == "CMDL" && child.mTypeName == "chirp_model")
        child = CompilePrimeModel(child, m_root, m_target);
      if (tag.type == "CINF" && child.mTypeName == "chirp_armature")
        child = PrimeSkeleton(child);
      if (tag.type == "CSKR")
        ResolveSkinBones(child, m_root);
      auto expected = "retro_" + tag.type.toString();
      for (char& c : expected)
        c = std::tolower(static_cast< unsigned char >(c));
      Require(child.mTypeName == expected && IsPrimeDocument(expected),
              "no Prime cooker for " + tag.type.toString());
      if (child.mTypeName == "retro_ancs")
        ExpandAncs(child, m_root);
      bytes = CookPrimeAsset(child, [&](const Value& ref) { Collect(ref); });
    }
    auto [stored, inserted] = m_payloads.try_emplace(tag, std::move(bytes));
    Require(inserted || stored->second == bytes, "conflicting payload for one resource ID");
  }

public:
  CPakCook(const fs::path& root, const std::optional< fs::path >& animations,
           EPrimeCookTarget target)
  : m_root(root), m_target(target), m_animations(animations) {}
  void Cook(const Document& pak, std::ostream& out) {
    Require(pak.mTypeName == "retro_pak" && pak.mUserData.empty() && pak.mIncludes.empty() &&
                pak.mSections.size() == 1,
            "expected retro_pak");
    auto& named = pak.mSections[0];
    Require(named.mName == "named_resources" && named.mProperties.size() <= 1,
            "expected named_resources section");
    if (!named.mProperties.empty()) {
      Require(named.mProperties[0].mName == "resourcePaths", "invalid PAK property");
      ReadIndex(AsString(named.mProperties[0].mValue));
    }
    Require(named.mCounts.size() == 1 &&
                named.mCounts.front().mValue == static_cast< s64 >(named.mRows.size()),
            "invalid PAK name count");
    for (const auto& row : named.mRows) {
      auto& f = row.mFields;
      Require(f.size() >= 3 && f.size() <= 5, "invalid PAK row");
      auto& name = AsString(f[0]);
      Require(!name.empty() && name.find('\0') == name.npos, "invalid PAK name");
      SObjectTag tag;
      if (AsString(f[1]) == "reference" && f.size() == 3) {
        tag = ReadReference(f[2]);
        Collect(f[2]);
      } else {
        Require(AsString(f[1]) == "group" && f.size() >= 4, "invalid inline DGRP");
        tag = ReadReference(MakeTuple(std::string("DGRP"), f[2], std::string("$/group.chirm")));
        Document group;
        group.mTypeName = "retro_dgrp";
        auto& members = group.mSections.emplace_back();
        members.mName = "members";
        for (const auto& member : AsTuple(f[3])) {
          AddRow(members, {member});
          Collect(member);
        }
        auto bytes = CookPrimeAsset(group);
        auto [found, added] = m_payloads.try_emplace(tag, std::move(bytes));
        Require(added || found->second == bytes, "conflicting inline DGRP");
      }
      Require(m_names.emplace(name, tag).second, "duplicate PAK resource name");
    }
    Word(out, 0x30005);
    Word(out, 0);
    Word(out, m_names.size());
    for (const auto& [name, tag] : m_names) {
      Tag(out, tag);
      Word(out, name.size());
      out.write(name.data(), name.size());
    }
    Word(out, m_payloads.size());
    u64 offset = (static_cast< u64 >(out.tellp()) + 20 * m_payloads.size() + 31) & ~u64(31);
    for (const auto& [tag, bytes] : m_payloads) {
      Require(offset + bytes.size() <= UINT32_MAX, "Prime PAK exceeds 32-bit size");
      Word(out, 0);
      Tag(out, tag);
      Word(out, bytes.size());
      Word(out, offset);
      offset = (offset + bytes.size() + 31) & ~u64(31);
    }
    Align(out);
    for (const auto& [tag, bytes] : m_payloads) {
      out.write(reinterpret_cast< const char* >(bytes.data()), bytes.size());
      Align(out);
    }
  }
};
} // namespace
void CookPrimePak(const Document& doc, const fs::path& root,
                  const std::optional< fs::path >& animations, EPrimeCookTarget target,
                  std::ostream& out) {
  auto typed = doc;
  ConvertMixedLinks(typed, false);
  CPakCook(root, animations, target).Cook(typed, out);
}
} // namespace retro
