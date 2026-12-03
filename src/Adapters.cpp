#include "Sections.hpp"
#include "libchirp-text/ChirpTextLexer.hpp"
#include "libchirp-text/ChirpTextParser.hpp"
#include <charconv>
#include <fstream>
#include <set>
#include <sstream>

namespace retro {
namespace {
using Version = std::pair< u16, u16 >;
Version VersionOf(const Value& value) {
  auto& t = Items(value);
  return {Int(t.at(0)), Int(t.at(1))};
}
Value Namespace(const Document::UserData& ns) {
  Tuple members;
  for (auto& prop : ns.mFields)
    members.push_back(Group(prop.mName, prop.mValue));
  for (auto& child : ns.mChildren)
    members.push_back(Namespace(child));
  return Group(ns.mNamespaceName, members);
}
void CheckErrors(const chirp::ChirpDiagnosticBag& bag) {
  if (!bag.HasErrors())
    return;
  std::ostringstream message;
  for (auto& d : bag.AllDiagnostics())
    message << std::format("{}:{}:{}: {}\n", d.mSpan.mBegin.mFile, d.mSpan.mBegin.mLine,
                           d.mSpan.mBegin.mColumn, d.mMessage);
  throw std::runtime_error(message.str());
}
void Validate(const Document& document) {
  const auto* schema = chirp::text::FindBinarySchema(document.mTypeName);
  Require(schema, "unknown CHIRM document type");
  chirp::ChirpDiagnosticBag errors;
  schema->Validate(document, errors);
  CheckErrors(errors);
}
Document Load(const fs::path& path, const fs::path& root, std::set< fs::path >& stack) {
  auto file = fs::canonical(path);
  Require(stack.insert(file).second, "cyclic CHIRM include");
  std::ifstream in(file, std::ios::binary);
  Require(bool(in), "cannot open CHIRM");
  std::string input{std::istreambuf_iterator< char >(in), {}};
  chirp::ChirpDiagnosticBag errors;
  chirp::text::ChirpTextLexer lexer(std::move(input), file.string());
  auto tokens = lexer.tokenize(errors);
  CheckErrors(errors);
  for (auto& t : tokens)
    if (t.mKind == chirp::text::ChirpTextTokenKind::Integer) {
      std::string_view n = t.mText;
      if (n.starts_with('+'))
        n.remove_prefix(1);
      s64 value;
      auto result = std::from_chars(n.data(), n.data() + n.size(), value);
      Require(result.ec == std::errc{} && result.ptr == n.data() + n.size(),
              "invalid CHIRM integer");
    }
  chirp::text::ChirpTextParser parser(std::move(tokens));
  auto doc = parser.Parse(errors);
  CheckErrors(errors);
  Validate(doc);
  for (auto& include : doc.mIncludes) {
    fs::path target(include.mPath);
    if (include.mPath.starts_with("$/")) {
      target = fs::canonical(root / include.mPath.substr(2));
      auto rel = target.lexically_relative(root);
      Require(!rel.empty() && *rel.begin() != "..", "include escapes root");
    } else
      Require(target.is_absolute(), "expected an absolute or $/ include");
    include.mResolved = std::make_shared< Document >(Load(target, root, stack));
  }
  stack.erase(file);
  return doc;
}
template < class T >
T& Create(binary::ChirpBinary& bin, const char (&code)[5], const Section& s) {
  auto* section = bin.CreateSection< T >(chirp::FourCC(code));
  Require(section, "duplicate binary section");
  auto version = s.mProperties.empty() ? Version{0, 1} : VersionOf(s.mProperties.front().mValue);
  section->SetVersion(version.first, version.second);
  return *section;
}
bool Gather(const Document& document, std::vector< const Section* >& sections, Section& userdata) {
  bool hasUserdata = false;
  for (auto& section : document.mSections) {
    if (section.mName == "userdata") {
      hasUserdata = true;
      if (!section.mProperties.empty()) {
        if (!userdata.mProperties.empty())
          Require(VersionOf(userdata.mProperties[0].mValue) ==
                      VersionOf(section.mProperties[0].mValue),
                  "conflicting userdata versions");
        userdata.mProperties = section.mProperties;
      }
      userdata.mRows.insert(userdata.mRows.end(), section.mRows.begin(), section.mRows.end());
    } else
      sections.push_back(&section);
  }
  for (auto& ns : document.mUserData)
    if (ns.mNamespaceName != "chirp")
      AddRow(userdata, Items(Namespace(ns)));
  for (auto& include : document.mIncludes)
    hasUserdata |= Gather(*include.mResolved, sections, userdata);
  return hasUserdata || !userdata.mRows.empty();
}
template < class T, class F >
void Output(binary::ChirpBinary& binary, Document& document, const char (&code)[5],
            const char* name, F fill) {
  if (!binary.HasSectionType(chirp::FourCC(code)))
    return;
  auto* s = binary.GetSection< T >(chirp::FourCC(code));
  Section section;
  section.mName = name;
  section.mProperties.push_back({"version", Group(s->GetMajorVersion(), s->GetMinorVersion()), {}});
  fill(*s, section);
  section.mCounts.push_back({static_cast< s64 >(section.mRows.size()), {}});
  document.mSections.push_back(std::move(section));
}
} // namespace
binary::ChirpBinary Consume(const fs::path& path, const fs::path& projectRoot) {
  auto root = fs::canonical(projectRoot);
  std::set< fs::path > active;
  auto doc = Load(path, root, active);
  binary::ChirpBinary bin;
  Version version{0, 1};
  for (auto& ns : doc.mUserData)
    if (ns.mNamespaceName == "chirp")
      version = VersionOf(ns.mFields.at(0).mValue);
  bin.SetVersion(version.first, version.second);
  Section userdata;
  userdata.mName = "userdata";
  std::vector< const Section* > sections;
  if (Gather(doc, sections, userdata))
    sections.push_back(&userdata);
  for (auto* s : sections) {
    auto& name = s->mName;
    if (name == "materials")
      throw std::runtime_error("CMAT binary export is not implemented by CHIRP");
    if (name == "meshes")
      ConsumeMeshes(Create< binary::ChirpBinaryGeo >(bin, "CGEO", *s), *s);
    else if (name == "vertex_attributes")
      ConsumeVertices(Create< binary::ChirpBinaryVat >(bin, "CVAT", *s), *s);
    else if (name == "joints")
      ConsumeJoints(Create< binary::ChirpBinaryJoints >(bin, "CJNT", *s), *s);
    else if (name == "skin")
      ConsumeSkin(Create< binary::ChirpBinarySkin >(bin, "CSKN", *s), *s);
    else if (name == "textures")
      ConsumeTextures(Create< binary::ChirpBinaryTextures >(bin, "CTEX", *s), *s, root);
    else if (name == "userdata")
      ConsumeUserdata(Create< binary::ChirpBinaryUserdata >(bin, "CUSR", *s), *s);
    else
      throw std::runtime_error("no Retro adapter for section " + name);
  }
  return bin;
}
Document Produce(binary::ChirpBinary& bin, const fs::path& root, std::string_view requested) {
  Document d;
  unsigned count = bin.GetSectionCount() - (bin.HasSectionType("CUSR") ? 1 : 0);
  bool arm = bin.HasSectionType("CJNT") || bin.HasSectionType("CSKN");
  if (!requested.empty())
    d.mTypeName = requested;
  else if (count == 1 && bin.HasSectionType("CTEX"))
    d.mTypeName = "chirp_texture";
  else if (count == 1 && bin.HasSectionType("CMAT"))
    d.mTypeName = "chirp_material";
  else if (arm &&
           count == unsigned(bin.HasSectionType("CJNT")) + unsigned(bin.HasSectionType("CSKN")))
    d.mTypeName = "chirp_armature";
  else
    d.mTypeName = "chirp_model";
  Document::UserData header;
  header.mNamespaceName = "chirp";
  header.mFields.push_back({"version", Group(bin.GetMajorVersion(), bin.GetMinorVersion()), {}});
  d.mUserData.push_back(std::move(header));
  Output< binary::ChirpBinaryVat >(bin, d, "CVAT", "vertex_attributes", ProduceVertices);
  Output< binary::ChirpBinaryGeo >(bin, d, "CGEO", "meshes", ProduceMeshes);
  Output< binary::ChirpBinaryJoints >(bin, d, "CJNT", "joints", ProduceJoints);
  Output< binary::ChirpBinarySkin >(bin, d, "CSKN", "skin", ProduceSkin);
  Output< binary::ChirpBinaryMaterials >(bin, d, "CMAT", "materials", ProduceMaterials);
  Output< binary::ChirpBinaryUserdata >(bin, d, "CUSR", "userdata", ProduceUserdata);
  std::vector< ImageOutput > images;
  Output< binary::ChirpBinaryTextures >(
      bin, d, "CTEX", "textures", [&](auto& t, auto& s) { ProduceTextures(t, s, root, images); });
  Require(d.mSections.size() == bin.GetSectionCount(), "binary contains an unsupported section");
  Validate(d);
  for (const auto& [texture, path] : images)
    texture->ExportImage(path);
  return d;
}
} // namespace retro
