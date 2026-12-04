#include "DocumentFields.hpp"
#include "MaterialSet.hpp"
#include "PrimeArmature.hpp"
#include "PrimeProject.hpp"
#include "RetroTexture.hpp"
#include "Sections.hpp"
#include "libchirp-text/ChirpTextLexer.hpp"
#include "libchirp-text/ChirpTextParser.hpp"
#include "retro/DocumentFactory.hpp"

#include <array>
#include <athena/MemoryWriter.hpp>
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

Document ParseSource(const fs::path& sourcePath, bool preserveComments = false) {
  std::ifstream in(sourcePath, std::ios::binary);
  Require(bool(in), "cannot open CHIRM");
  std::string input{std::istreambuf_iterator< char >(in), {}};
  chirp::ChirpDiagnosticBag errors;
  chirp::text::ChirpTextLexer lexer(std::move(input), sourcePath.string());
  auto tokens = lexer.tokenize(errors);
  ThrowOnErrors(errors);
  ValidateIntegerTokens(tokens);

  // The syntax reader skips comments inside namespace blocks. Keep user notes
  // when formatting, including notes on extension fields unknown to this tool.
  std::vector< Document::Comment > notes;
  if (preserveComments)
    for (const auto& token : tokens)
      if (token.mKind == chirp::text::ChirpTextTokenKind::Hash)
        notes.push_back({token.mText, token.mSpan});
  chirp::text::ChirpTextParser parser(std::move(tokens));
  auto document = parser.Parse(errors);
  ThrowOnErrors(errors);
  if (preserveComments)
    for (const auto& note : notes)
      for (const auto& block : document.mUserData)
        if (note.mSpan.mBegin.mLine >= block.mSpan.mBegin.mLine &&
            note.mSpan.mEnd.mLine <= block.mSpan.mEnd.mLine) {
          const auto colon = note.mText.find(": ");
          auto name = std::string_view(note.mText).substr(0, colon);
          if (name.starts_with(" "))
            name.remove_prefix(1);
          auto guide = kFieldGuide.find(name);
          if (guide == kFieldGuide.end() || colon == note.mText.npos ||
              note.mText.substr(colon + 2) != guide->second)
            document.mComments.push_back(note);
          break;
        }
  return document;
}

Document LoadDocument(const fs::path& path, const fs::path& root,
                      std::set< fs::path >& activeIncludes) {
  auto sourcePath = fs::canonical(path);
  Require(activeIncludes.insert(sourcePath).second, "cyclic CHIRM include");
  auto document = ParseSource(sourcePath);
  if (document.mTypeName == "retro_texture") {
    ReadTextureReferences(document);
  } else if (document.mTypeName != "retro_resource_paths" && document.mTypeName != "retro_pak" &&
             !IsPrimeDocument(document.mTypeName) && !IsMaterialExtension(document.mTypeName)) {
    if (document.mTypeName == "chirp_model")
      PackModelMaterialSets(document);
    if (document.mTypeName == "chirp_armature") {
      auto packed = document;
      PackArmatureMetadata(packed);
      ValidateDocument(packed);
    } else
      ValidateDocument(document);
  }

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
    Require(include.mResolved->mTypeName != "retro_texture" &&
                !IsMaterialExtension(include.mResolved->mTypeName),
            "Retro reference documents cannot be flattened into a CHIRP include");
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
    auto& destination =
        CreateBinarySection< binary::ChirpBinaryMaterials >(binaryFile, kMaterialsSection, section);
    ConsumeMaterials(destination, section);
  } else {
    throw std::runtime_error("no Retro adapter for section " + section.mName);
  }
}

binary::ChirpBinary ConsumeDocument(const Document& document, const fs::path& root) {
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

gx::ChirpTexture TextureFromDocument(const Document& doc, const fs::path& root) {
  Require(doc.mTypeName == "chirp_texture",
          "Retro texture component must reference a normal chirp_texture CHIRM");
  auto binary = ConsumeDocument(doc, root);
  auto* section = binary.FindSection< binary::ChirpBinaryTextures >(kTexturesSection);
  Require(section && section->GetTextures().size() == 1,
          "component CHIRM must contain exactly one texture");
  return std::move(*section->GetTextures().begin()->second);
}

} // namespace

void FormatChirm(const fs::path& path, std::ostream& output) {
  if (!fs::file_size(path))
    return;
  auto doc = ParseSource(path, true);
  if (IsPrimeDocument(doc.mTypeName) && !doc.mSections.empty())
    std::erase_if(doc.mSections[0].mProperties,
                  [](const auto& f) { return f.mName == "nativeAlignment"; });
  if (doc.mTypeName == "retro_pak" && !doc.mSections.empty())
    for (auto& row : doc.mSections[0].mRows)
      if (row.mFields.size() == 5 && AsString(row.mFields[1]) == "group")
        row.mFields.resize(4);
  ConvertMixedLinks(doc, true);
  if (doc.mTypeName == "retro_ancs" || doc.mTypeName == "retro_ancs_part")
    for (auto& section : doc.mSections)
      for (auto& row : section.mRows)
        for (auto& value : row.mFields)
          NormalizePartLinks(value);
  WriteDocument(output, doc);
}

Document ReadProjectDocument(const fs::path& path, const fs::path& root) {
  std::set< fs::path > active;
  return LoadDocument(path, root, active);
}

gx::ChirpTexture LoadTextureComponent(const std::string& reference, const fs::path& root) {
  return TextureFromDocument(ReadProjectDocument(ResolveProjectPath(root, reference), root), root);
}

void CookPrimeTxtr(const fs::path& path, const fs::path& projectRoot, std::ostream& output) {
  const auto root = fs::canonical(projectRoot);
  auto doc = ReadProjectDocument(path, root);
  SAssetPools pools;
  auto texture = doc.mTypeName == "retro_texture"
                     ? ResolveTextureReferences(ReadTextureReferences(doc), root, pools).texture
                     : TextureFromDocument(doc, root);
  Require(texture.GetFormat() == gx::TexFmt::CMPR, "Prime TXTR cooking currently supports CMPR");
  constexpr u32 primeCmprFormat = 10;
  std::array< u8, 12 > header{};
  athena::io::MemoryWriter writer(header.data(), header.size());
  writer.writeUint32Big(primeCmprFormat);
  writer.writeUint16Big(texture.GetWidth());
  writer.writeUint16Big(texture.GetHeight());
  writer.writeUint32Big(texture.GetMipCount());
  output.write(reinterpret_cast< const char* >(header.data()), header.size());
  const auto& data = texture.GetImageData();
  output.write(reinterpret_cast< const char* >(data.data()), data.size());
  Require(output.good(), "cannot write Prime TXTR");
}

SRetroTexture LoadRetroTexture(const fs::path& path, const fs::path& projectRoot) {
  SAssetPools pools;
  return LoadRetroTexture(path, projectRoot, pools);
}

SRetroTexture LoadRetroTexture(const fs::path& path, const fs::path& projectRoot,
                               SAssetPools& pools) {
  auto root = fs::canonical(projectRoot);
  std::set< fs::path > active;
  auto refs = ReadTextureReferences(LoadDocument(path, root, active));
  return ResolveTextureReferences(refs, root, pools);
}

Document DescribeRetroTexture(const gx::ChirpTexture& original, const fs::path& definition,
                              const fs::path& projectRoot) {
  const auto root = fs::canonical(projectRoot);
  std::set< fs::path > active;
  auto refs = ReadTextureReferences(LoadDocument(definition, root, active));
  refs.storedImageBytes.reset();
  SAssetPools pools;
  auto rebuilt = ResolveTextureReferences(refs, root, pools);
  const auto& texture = rebuilt.texture;
  Require(original.GetWidth() == texture.GetWidth() &&
              original.GetHeight() == texture.GetHeight() &&
              original.GetFormat() == texture.GetFormat() &&
              original.GetMipCount() == texture.GetMipCount(),
          "CTexture dimensions, format or mip count differ from CHIRB");
  const auto& bytes = original.GetImageData();
  Require(bytes.size() <= texture.GetImageData().size() &&
              std::equal(bytes.begin(), bytes.end(), texture.GetImageData().begin()),
          "CTexture source cannot reproduce the stored GX bytes");
  if (!original.GetPaletteData().empty()) {
    Require(rebuilt.GetPaletteData() == original.GetPaletteData(),
            "CGraphicsPalette does not reproduce the stored palette");
  }
  if (bytes.size() != texture.GetImageData().size())
    refs.storedImageBytes = bytes.size();
  return MakeTextureDocument(refs);
}

binary::ChirpBinary Consume(const fs::path& path, const fs::path& projectRoot) {
  auto root = fs::canonical(projectRoot);
  std::set< fs::path > active;
  auto document = LoadDocument(path, root, active);
  if (document.mTypeName == "retro_cinf")
    document = PrimeArmature(document);
  if (document.mTypeName == "retro_cskr" &&
      std::ranges::none_of(document.mSections.at(0).mProperties,
                           [](const auto& p) { return p.mName == "armature"; }))
    NameSkinBones(document, nullptr, {});
  if (IsPrimeDocument(document.mTypeName))
    return EncodePrime(document);
  if (document.mTypeName == "retro_texture") {
    return ConsumeTextureReferences(ReadTextureReferences(document), root);
  }
  if (IsMaterialExtension(document.mTypeName)) {
    SAssetPools pools;
    ValidateMaterialExtension(document, root, pools);
    return EncodeMaterialExtension(document);
  }
  if (document.mTypeName == "chirp_armature")
    PackArmatureMetadata(document);
  return ConsumeDocument(document, root);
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
  if (document.mTypeName == "chirp_model")
    UnpackModelMaterialSets(document);
  if (document.mTypeName == "chirp_armature")
    UnpackArmatureMetadata(document);

  for (const auto& [texture, path, level] : images) {
    if (level)
      texture->GetMipImage(*level).ExportImage(path);
    else
      texture->ExportImage(path);
  }
  return document;
}

CDocumentFactory RegisterRetroDocuments() {
  CDocumentFactory factory;
  factory.RegisterDocument("retro_ancs_part", {chirp::FourCC("RPRT")}, {}, DecodePrime);
  factory.RegisterDocument("retro_ancs", {chirp::FourCC("RACS")}, {}, DecodePrime);
  factory.RegisterDocument("retro_evnt", {chirp::FourCC("REVT")}, {}, DecodePrime);
  factory.RegisterDocument("retro_cinf", {chirp::FourCC("RCIN")}, {}, DecodePrime);
  factory.RegisterDocument("retro_cmdl", {chirp::FourCC("RCMD")}, {}, DecodePrime);
  factory.RegisterDocument("retro_cskr", {chirp::FourCC("RCSK")}, {}, DecodePrime);
  factory.RegisterDocument("retro_dgrp", {chirp::FourCC("RDGP")}, {}, DecodePrime);
  for (const std::string type : {"retro_material", "retro_material_set"})
    factory.RegisterDocument(type, {kUserdataSection}, {}, DecodeMaterialExtension,
                             [type](const auto& file) { return HasExtension(file, type); });
  factory.RegisterDocument("retro_texture", {kUserdataSection}, {}, ProduceTextureReferences,
                           IsRetroTexture);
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
  if (requestedFormat == "retro_cinf" && binaryFile.HasSectionType(kJointsSection))
    requestedFormat = "chirp_armature";
  return GetRetroDocumentFactory().CreateDocument(binaryFile, root, requestedFormat);
}

} // namespace retro
