#include "Sections.hpp"
#include "libchirp-text/ChirpTextLexer.hpp"
#include "libchirp-text/ChirpTextParser.hpp"
#include "retro/DocumentFactory.hpp"

#include <charconv>
#include <format>
#include <fstream>
#include <set>
#include <sstream>

namespace retro {
namespace {

constexpr chirp::FourCC kGeometrySection("CGEO");
constexpr chirp::FourCC kVertexAttributesSection("CVAT");
constexpr chirp::FourCC kJointsSection("CJNT");
constexpr chirp::FourCC kSkinSection("CSKN");
constexpr chirp::FourCC kMaterialsSection("CMAT");
constexpr chirp::FourCC kTexturesSection("CTEX");
constexpr chirp::FourCC kUserdataSection("CUSR");

using Version = std::pair< u16, u16 >;

Version ReadVersion(const Value& value) {
  auto& components = AsTuple(value);
  return {AsInteger(components.at(0)), AsInteger(components.at(1))};
}

Value MakeNamespaceEntry(const Document::UserData& userData) {
  Tuple members;
  for (const auto& property : userData.mFields) {
    members.push_back(MakeTuple(property.mName, property.mValue));
  }
  for (const auto& child : userData.mChildren) {
    members.push_back(MakeNamespaceEntry(child));
  }
  return MakeTuple(userData.mNamespaceName, members);
}

void ThrowOnErrors(const chirp::ChirpDiagnosticBag& bag) {
  if (!bag.HasErrors()) {
    return;
  }
  std::ostringstream message;
  for (const auto& diagnostic : bag.AllDiagnostics()) {
    message << std::format("{}:{}:{}: {}\n", diagnostic.mSpan.mBegin.mFile,
                           diagnostic.mSpan.mBegin.mLine, diagnostic.mSpan.mBegin.mColumn,
                           diagnostic.mMessage);
  }
  throw std::runtime_error(message.str());
}

void ValidateDocument(const Document& document) {
  const auto* schema = chirp::text::FindBinarySchema(document.mTypeName);
  Require(schema, "unknown CHIRM document type");
  chirp::ChirpDiagnosticBag errors;
  schema->Validate(document, errors);
  ThrowOnErrors(errors);
}

void ValidateIntegerTokens(const std::vector< chirp::text::ChirpTextToken >& tokens) {
  for (const auto& token : tokens) {
    if (token.mKind != chirp::text::ChirpTextTokenKind::Integer) {
      continue;
    }
    std::string_view number = token.mText;
    if (number.starts_with('+')) {
      number.remove_prefix(1);
    }
    s64 value;
    auto result = std::from_chars(number.data(), number.data() + number.size(), value);
    Require(result.ec == std::errc{} && result.ptr == number.data() + number.size(),
            "invalid CHIRM integer");
  }
}

Document LoadDocument(const fs::path& path, const fs::path& root,
                      std::set< fs::path >& activeIncludes) {
  auto sourcePath = fs::canonical(path);
  Require(activeIncludes.insert(sourcePath).second, "cyclic CHIRM include");
  std::ifstream in(sourcePath, std::ios::binary);
  Require(bool(in), "cannot open CHIRM");
  std::string input{std::istreambuf_iterator< char >(in), {}};
  chirp::ChirpDiagnosticBag errors;
  chirp::text::ChirpTextLexer lexer(std::move(input), sourcePath.string());
  auto tokens = lexer.tokenize(errors);
  ThrowOnErrors(errors);
  ValidateIntegerTokens(tokens);

  chirp::text::ChirpTextParser parser(std::move(tokens));
  auto document = parser.Parse(errors);
  ThrowOnErrors(errors);
  ValidateDocument(document);

  for (auto& include : document.mIncludes) {
    fs::path target(include.mPath);
    if (include.mPath.starts_with("$/")) {
      target = fs::canonical(root / include.mPath.substr(2));
      auto relative = target.lexically_relative(root);
      Require(!relative.empty() && *relative.begin() != "..", "include escapes root");
    } else {
      Require(target.is_absolute(), "expected an absolute or $/ include");
    }
    include.mResolved = std::make_shared< Document >(LoadDocument(target, root, activeIncludes));
  }
  activeIncludes.erase(sourcePath);
  return document;
}

template < typename T >
T& CreateBinarySection(binary::ChirpBinary& binaryFile, chirp::FourCC fourCC,
                       const Section& inputSection) {
  auto* section = binaryFile.CreateSection< T >(fourCC);
  Require(section, "duplicate binary section");
  auto version = inputSection.mProperties.empty()
                     ? Version{0, 1}
                     : ReadVersion(inputSection.mProperties.front().mValue);
  section->SetVersion(version.first, version.second);
  return *section;
}

bool CollectSections(const Document& document, std::vector< const Section* >& sections,
                     Section& userdata) {
  bool hasUserdata = false;
  for (auto& section : document.mSections) {
    if (section.mName == "userdata") {
      hasUserdata = true;
      if (!section.mProperties.empty()) {
        if (!userdata.mProperties.empty()) {
          Require(ReadVersion(userdata.mProperties[0].mValue) ==
                      ReadVersion(section.mProperties[0].mValue),
                  "conflicting userdata versions");
        }
        userdata.mProperties = section.mProperties;
      }
      userdata.mRows.insert(userdata.mRows.end(), section.mRows.begin(), section.mRows.end());
    } else {
      sections.push_back(&section);
    }
  }
  for (auto& userData : document.mUserData) {
    if (userData.mNamespaceName != "chirp") {
      AddRow(userdata, AsTuple(MakeNamespaceEntry(userData)));
    }
  }
  for (auto& include : document.mIncludes) {
    hasUserdata |= CollectSections(*include.mResolved, sections, userdata);
  }
  return hasUserdata || !userdata.mRows.empty();
}

template < typename T, typename WriteRows >
void AppendSection(binary::ChirpBinary& binary, Document& document, chirp::FourCC fourCC,
                   const char* name, WriteRows writeRows) {
  if (!binary.HasSectionType(fourCC)) {
    return;
  }
  auto* binarySection = binary.GetSection< T >(fourCC);
  Section section;
  section.mName = name;
  const Value version =
      MakeTuple(binarySection->GetMajorVersion(), binarySection->GetMinorVersion());
  section.mProperties.push_back({"version", version, {}});
  writeRows(*binarySection, section);
  section.mCounts.push_back({static_cast< s64 >(section.mRows.size()), {}});
  document.mSections.push_back(std::move(section));
}

void ReadSection(binary::ChirpBinary& binaryFile, const Section& section,
                 const fs::path& projectRoot) {
  if (section.mName == "vertex_attributes") {
    auto& destination = CreateBinarySection< binary::ChirpBinaryVat >(
        binaryFile, kVertexAttributesSection, section);
    ConsumeVertices(destination, section);
  } else if (section.mName == "meshes") {
    auto& destination =
        CreateBinarySection< binary::ChirpBinaryGeo >(binaryFile, kGeometrySection, section);
    ConsumeMeshes(destination, section);
  } else if (section.mName == "joints") {
    auto& destination =
        CreateBinarySection< binary::ChirpBinaryJoints >(binaryFile, kJointsSection, section);
    ConsumeJoints(destination, section);
  } else if (section.mName == "skin") {
    auto& destination =
        CreateBinarySection< binary::ChirpBinarySkin >(binaryFile, kSkinSection, section);
    ConsumeSkin(destination, section);
  } else if (section.mName == "textures") {
    auto& destination =
        CreateBinarySection< binary::ChirpBinaryTextures >(binaryFile, kTexturesSection, section);
    ConsumeTextures(destination, section, projectRoot);
  } else if (section.mName == "userdata") {
    auto& destination =
        CreateBinarySection< binary::ChirpBinaryUserdata >(binaryFile, kUserdataSection, section);
    ConsumeUserdata(destination, section);
  } else if (section.mName == "materials") {
    throw std::runtime_error("CMAT binary export is not implemented by CHIRP");
  } else {
    throw std::runtime_error("no Retro adapter for section " + section.mName);
  }
}

} // namespace

binary::ChirpBinary Consume(const fs::path& path, const fs::path& projectRoot) {
  auto root = fs::canonical(projectRoot);
  std::set< fs::path > activeIncludes;
  auto document = LoadDocument(path, root, activeIncludes);
  binary::ChirpBinary binaryFile;
  Version version{0, 1};
  for (auto& userData : document.mUserData) {
    if (userData.mNamespaceName == "chirp") {
      version = ReadVersion(userData.mFields.at(0).mValue);
    }
  }
  binaryFile.SetVersion(version.first, version.second);

  Section userdata;
  userdata.mName = "userdata";
  std::vector< const Section* > sections;
  if (CollectSections(document, sections, userdata)) {
    sections.push_back(&userdata);
  }

  for (const Section* section : sections) {
    ReadSection(binaryFile, *section, root);
  }
  return binaryFile;
}

namespace {

Document BuildDocument(binary::ChirpBinary& binaryFile, const fs::path& root,
                       std::string_view requestedFormat) {
  Document document;
  document.mTypeName = requestedFormat;

  Document::UserData header;
  header.mNamespaceName = "chirp";
  header.mFields.push_back(
      {"version", MakeTuple(binaryFile.GetMajorVersion(), binaryFile.GetMinorVersion()), {}});
  document.mUserData.push_back(std::move(header));

  AppendSection< binary::ChirpBinaryVat >(binaryFile, document, kVertexAttributesSection,
                                          "vertex_attributes", ProduceVertices);
  AppendSection< binary::ChirpBinaryGeo >(binaryFile, document, kGeometrySection, "meshes",
                                          ProduceMeshes);
  AppendSection< binary::ChirpBinaryJoints >(binaryFile, document, kJointsSection, "joints",
                                             ProduceJoints);
  AppendSection< binary::ChirpBinarySkin >(binaryFile, document, kSkinSection, "skin", ProduceSkin);
  AppendSection< binary::ChirpBinaryMaterials >(binaryFile, document, kMaterialsSection,
                                                "materials", ProduceMaterials);
  AppendSection< binary::ChirpBinaryUserdata >(binaryFile, document, kUserdataSection, "userdata",
                                               ProduceUserdata);
  std::vector< SImageOutput > images;
  AppendSection< binary::ChirpBinaryTextures >(binaryFile, document, kTexturesSection, "textures",
                                               [&](auto& textureSection, auto& textSection) {
                                                 ProduceTextures(textureSection, textSection, root,
                                                                 images);
                                               });
  Require(document.mSections.size() == binaryFile.GetSectionCount(),
          "binary contains an unsupported section");
  ValidateDocument(document);

  for (const auto& [texture, path] : images) {
    texture->ExportImage(path);
  }
  return document;
}

CDocumentFactory RegisterRetroDocuments() {
  CDocumentFactory factory;
  factory.RegisterDocument("chirp_texture", {kTexturesSection}, {kUserdataSection}, BuildDocument);
  factory.RegisterDocument("chirp_material", {kMaterialsSection}, {kUserdataSection},
                           BuildDocument);
  factory.RegisterDocument("chirp_armature", {kJointsSection, kSkinSection}, {kUserdataSection},
                           BuildDocument);
  factory.RegisterDocument(
      "chirp_model", {kGeometrySection, kVertexAttributesSection},
      {kTexturesSection, kMaterialsSection, kJointsSection, kSkinSection, kUserdataSection},
      BuildDocument);
  return factory;
}

} // namespace

const CDocumentFactory& GetRetroDocumentFactory() {
  static const CDocumentFactory factory = RegisterRetroDocuments();
  return factory;
}

Document Produce(binary::ChirpBinary& binaryFile, const fs::path& root,
                 std::string_view requestedFormat) {
  return GetRetroDocumentFactory().CreateDocument(binaryFile, root, requestedFormat);
}

} // namespace retro
