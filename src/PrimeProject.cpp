#include "PrimeProject.hpp"
#include "PrimeArmature.hpp"
#include "libchirp/ChirpTemporaryFolder.hpp"
#include <algorithm>
#include <charconv>
#include <fstream>
#include <iostream>
#include <nlohmann/json.hpp>

namespace retro {
namespace {
void CheckChildPath(const std::string& document) {
  Require(document.starts_with("$/") && document.ends_with(".chirm") && document.size() > 8 &&
              fs::path(document).lexically_normal().generic_string() == document &&
              document.find_first_of("\\:") == document.npos,
          "invalid child document path");
}
std::optional< u32 > DesignatedId(const std::string& path, std::string_view type) {
  auto prefix = "$/assets/" + std::string(type) + "/";
  if (!path.starts_with(prefix) || path.size() != prefix.size() + 8 + 6)
    return {};
  auto begin = path.data() + prefix.size();
  u32 id;
  auto end = begin + 8;
  auto parsed = std::from_chars(begin, end, id, 16);
  if (parsed.ec != std::errc{} || parsed.ptr != end)
    return {};
  return id;
}
PrimeIdentity ParseIdentity(const Value& v) {
  if (auto path = std::get_if< std::string >(&v.mData)) {
    PrimeAssetId(*path);
    return *path;
  }
  auto n = AsInteger(v);
  Require(n >= 0 && n <= UINT32_MAX, "invalid Prime asset ID");
  return u32(n);
}
} // namespace
Value ChildPath(const SChildReference& ref) {
  CheckChildPath(ref.document);
  if (auto canonical = std::get_if< std::string >(&ref.identity);
      canonical && *canonical + ".chirm" == ref.document)
    return MakeValue(ref.document);
  const auto id = PrimeAssetId(ref.identity);
  if (!ref.document.starts_with("$/assets/") &&
      PrimeAssetId(ref.document.substr(0, ref.document.size() - 6)) == id)
    return MakeValue(ref.document);
  return MakeValue(id);
}
SChildReference ParseChildPath(const Value& v, std::string_view type) {
  if (auto path = std::get_if< std::string >(&v.mData)) {
    CheckChildPath(*path);
    if (auto id = DesignatedId(*path, type))
      return {*id, *path};
    return {path->substr(0, path->size() - 6), *path};
  }
  if (std::holds_alternative< s64 >(v.mData)) {
    Require(type.size() == 4, "expected resource FourCC");
    auto id = PrimeAssetId(ParseIdentity(v));
    return DescribePrimeReference({chirp::FourCC(std::string(type).c_str()), id}, nullptr);
  }
  auto& fields = AsTuple(v);
  if (fields.size() == 3) {
    Require(AsString(fields[0]) == type, "unexpected legacy resource type");
    auto path = AsString(fields[2]);
    CheckChildPath(path);
    return {ParseIdentity(fields[1]), path};
  }
  Require(fields.size() == 2, "expected a CHIRM path and designated asset ID");
  auto path = AsString(fields[0]);
  CheckChildPath(path);
  Require(std::holds_alternative< s64 >(fields[1].mData), "expected a numeric designated asset ID");
  return {ParseIdentity(fields[1]), path};
}
Value WriteReference(const SObjectTag& tag, const SChildReference& ref) {
  return MakeTuple(tag.type.toString(), ChildPath(ref));
}
SChildReference ParseTypedReference(const Value& v) {
  auto& fields = AsTuple(v);
  Require(fields.size() == 2 || fields.size() == 3, "invalid typed resource reference");
  auto& type = AsString(fields[0]);
  Require(type.size() == 4, "expected resource FourCC");
  return ParseChildPath(fields.size() == 2 ? fields[1] : v, type);
}
SObjectTag ReadReference(const Value& v) {
  auto ref = ParseTypedReference(v);
  return {chirp::FourCC(AsString(AsTuple(v)[0]).c_str()), PrimeAssetId(ref.identity)};
}

namespace {
std::string InferredType(const Value& link) {
  const auto* path = std::get_if< std::string >(&link.mData);
  if (!path || !path->ends_with(".chirm"))
    return {};
  const auto native = fs::path(*path).stem();
  const auto ext = native.extension().string();
  if (ext == ".acs")
    return "ANCS";
  if (ext == ".cin")
    return "CINF";
  if (ext == ".ani")
    return "ANIM";
  if (ext == ".rpff")
    return "FONT";
  if (ext == ".mwld")
    return "MLVL";
  if (ext.empty() && native.string().starts_with("DGRP_"))
    return "DGRP";
  if (ext.size() != 5)
    return {};
  auto type = ext.substr(1);
  std::ranges::transform(type, type.begin(), [](unsigned char c) { return char(std::toupper(c)); });
  return type;
}
} // namespace

// DGRP and PAK members can have different native FourCCs. Preserve the type only
// where the reference itself cannot supply it (including unknown numeric IDs).
void ConvertMixedLinks(Document& doc, bool compact) {
  if (doc.mTypeName != "retro_pak" && doc.mTypeName != "retro_dgrp")
    return;
  Require(doc.mSections.size() == 1, "expected a single PAK or DGRP section");
  auto& section = doc.mSections.front();
  std::map< s64, std::string > hints;
  Tuple outputHints;
  auto property =
      std::ranges::find(section.mProperties, "referenceTypes", &Document::PropertyStatement::mName);
  if (property != section.mProperties.end()) {
    for (const auto& item : AsTuple(property->mValue)) {
      const auto& entry = AsTuple(item);
      Require(entry.size() == 2 && AsString(entry[1]).size() == 4 &&
                  hints.emplace(AsInteger(entry[0]), AsString(entry[1])).second,
              "invalid reference type hint");
    }
    section.mProperties.erase(property);
  }
  s64 ordinal = 0;
  auto convert = [&](Value& value) {
    const bool typed = std::holds_alternative< Tuple >(value.mData);
    std::string type;
    Value link;
    if (typed) {
      type = AsString(AsTuple(value).at(0));
      link = ChildPath(ParseTypedReference(value));
    } else {
      link = value;
      type = InferredType(link);
    }
    if (auto it = hints.find(ordinal); it != hints.end()) {
      Require(!typed || type == it->second, "conflicting resource type hint");
      type = it->second;
      hints.erase(it);
    }
    Require(type.size() == 4, "unknown resource type requires a referenceTypes entry");
    if (compact) {
      if (InferredType(link) != type)
        outputHints.push_back(MakeTuple(ordinal, type));
      value = std::move(link);
    } else if (!typed) {
      value = MakeTuple(type, link);
    }
    ++ordinal;
  };
  for (auto& row : section.mRows) {
    auto& fields = row.mFields;
    if (doc.mTypeName == "retro_dgrp")
      convert(fields.at(0));
    else if (AsString(fields.at(1)) == "reference")
      convert(fields.at(2));
    else {
      Require(AsString(fields.at(1)) == "group", "invalid PAK row kind");
      for (auto& member : std::get< Tuple >(fields.at(3).mData))
        convert(member);
    }
  }
  Require(hints.empty(), "unused resource type hint");
  if (!outputHints.empty())
    section.mProperties.push_back({"referenceTypes", MakeValue(std::move(outputHints)), {}});
}

void NormalizePartLinks(Value& value, unsigned depth) {
  Require(depth < 256, "ANCS component nesting limit");
  auto* tuple = std::get_if< Tuple >(&value.mData);
  if (!tuple)
    return;
  if (tuple->size() == 3) {
    auto type = std::get_if< std::string >(&(*tuple)[0].mData);
    auto path = std::get_if< std::string >(&(*tuple)[2].mData);
    if (type && type->size() == 4 && path && path->starts_with("$/") && path->ends_with(".chirm")) {
      value = ChildPath(ParseChildPath(value, *type));
      return;
    }
  }
  if (tuple->size() == 2) {
    auto path = std::get_if< std::string >(&(*tuple)[0].mData);
    if (path && path->starts_with("$/") && path->ends_with(".chirm") &&
        std::holds_alternative< s64 >((*tuple)[1].mData)) {
      value = ChildPath(ParseChildPath(value, {}));
      return;
    }
  }
  for (auto& child : *tuple)
    NormalizePartLinks(child, depth + 1);
}

std::string PartKind(const std::string& path) {
  fs::path file(path);
  if (path.starts_with("$/components/ANCS/"))
    return file.parent_path().filename().string();
  if (file.parent_path().extension() == ".parts")
    return file.stem().string();
  return {};
}
bool IsPartReference(const Value& value, std::string_view expected) {
  auto path = std::get_if< std::string >(&value.mData);
  if (!path || !path->starts_with("$/") || !path->ends_with(".chirm"))
    return false;
  auto kind = PartKind(*path);
  if (kind.empty())
    return false;
  CheckChildPath(*path);
  return expected.empty() || kind == expected;
}

void ExpandAncs(Document& doc, const fs::path& root) {
  if (doc.mTypeName != "retro_ancs")
    return;
  std::map< std::string, std::pair< std::string, Value > > cache;
  std::set< std::string > active;
  auto expand = [&](auto&& self, Value& value, unsigned depth) -> void {
    Require(depth < 384, "ANCS component nesting limit");
    if (IsPartReference(value)) {
      auto path = AsString(value), kind = PartKind(path);
      if (!cache.contains(path)) {
        Require(active.insert(path).second, "cyclic ANCS component " + path);
        auto child = ReadProjectDocument(ResolveProjectPath(root, path), root);
        Require(child.mTypeName == "retro_ancs_part" && child.mSections.size() == 1,
                "expected ANCS component " + path);
        auto& sec = child.mSections[0];
        Require(sec.mName == "component" && sec.mRows.size() == 1 &&
                    sec.mRows[0].mFields.size() == 2,
                "invalid ANCS component " + path);
        auto& f = sec.mRows[0].mFields;
        auto label = AsString(f[0]);
        self(self, f[1], depth + 1);
        cache.emplace(path, std::make_pair(label, std::move(f[1])));
        active.erase(path);
      }
      auto& [label, resolved] = cache.at(path);
      Require(label == kind, "wrong ANCS component type " + path);
      value = resolved;
    } else if (auto tuple = std::get_if< Tuple >(&value.mData))
      for (auto& child : *tuple)
        self(self, child, depth + 1);
  };
  for (auto& s : doc.mSections) {
    bool charset = s.mName == "character_set" && s.mRows.size() == 1 &&
                   s.mRows[0].mFields.size() == 1 &&
                   IsPartReference(s.mRows[0].mFields[0], "CharacterSet");
    for (auto& row : s.mRows)
      for (auto& v : row.mFields)
        expand(expand, v, 0);
    if (charset) {
      auto records = std::move(std::get< Tuple >(s.mRows[0].mFields[0].mData));
      s.mRows.clear();
      s.mCounts.clear();
      for (auto& record : records)
        AddRow(s, {std::move(record)});
    }
  }
}

namespace {
struct SMount {
  fs::path path;
  SPakDirectory directory;
  CPakFactory factory{std::make_shared< CResourceDecoders >()};
  std::map< SObjectTag, SChildReference > resolved;
  std::set< SObjectTag > discovered;
  std::set< SObjectTag > present;
  std::map< SObjectTag, std::string > groupNames;
  explicit SMount(const fs::path& filename) : path(filename) {
    factory.AddPak(
        OpenPakFile(path),
        [this](const IPakSource& source) {
          directory = ReadPak35(source);
          for (const auto& entry : directory.entries)
            present.insert(entry.tag);
          for (const auto& [name, tag] : directory.names)
            if (tag.type == "DGRP") {
              auto path = name.starts_with("$/") ? name : "$/" + name;
              if (path.find_first_of("\\:") == path.npos &&
                  fs::path(path).lexically_normal().generic_string() == path && path.size() > 2 &&
                  path.back() != '/')
                groupNames.try_emplace(tag, path + ".chirm");
            }
          return directory;
        },
        DecompressZlib);
  }
};
bool IsRootName(std::string_view name) {
  if (name.starts_with("$/"))
    name.remove_prefix(2);
  return !name.empty() && name.find_first_of("/\\") == name.npos;
}

class CProject {
  std::vector< std::unique_ptr< SMount > > m_mounts;
  CResourceExportPool m_pool;
  const CResourceNames* m_names;
  fs::path m_root;
  fs::path m_materialCatalog;
  std::optional< MaterialNames > m_materialNames;
  std::map< std::string, std::string > m_programs;
  const MaterialNames& Catalog() {
    if (!m_materialNames) {
      std::ifstream input(m_materialCatalog);
      Require(bool(input),
              "cannot open Prime material name catalog: " + m_materialCatalog.string());
      m_materialNames = nlohmann::json::parse(input).get< MaterialNames >();
    }
    return *m_materialNames;
  }
  std::map< std::string, std::set< const SMount* > > m_groupOwners;
  std::set< std::string > m_written;
  std::set< std::string > m_inProgress;
  using PathIndex = std::map< SObjectTag, std::string >;
  PathIndex IndexFor(const SMount& mount) const {
    PathIndex index;
    for (const auto& [tag, ref] : mount.resolved)
      if (std::holds_alternative< u32 >(ref.identity) && m_written.contains(ref.document) &&
          ref.document != DescribePrimeReference(tag, nullptr).document)
        index.emplace(tag, ref.document);
    return index;
  }
  void SaveIndex(const PathIndex& index, const std::string& path) {
    if (index.empty())
      return;
    Document doc;
    doc.mTypeName = "retro_resource_paths";
    auto& sec = doc.mSections.emplace_back();
    sec.mName = "resources";
    for (const auto& [tag, file] : index)
      AddRow(sec, MakeFields(tag.type.toString(), tag.id, file));
    Save(path, &doc);
  }

  SMount* Source(SMount& mount, const SObjectTag& tag) {
    if (mount.present.contains(tag))
      return &mount;
    auto it =
        std::ranges::find_if(m_mounts, [&](const auto& m) { return m->present.contains(tag); });
    return it == m_mounts.end() ? nullptr : it->get();
  }
  SChildReference Resolve(SMount& mount, const SObjectTag& tag) {
    if (auto it = mount.resolved.find(tag); it != mount.resolved.end())
      return it->second;
    Require(!m_planned, "unplanned native resource");
    auto* source = Source(mount, tag);
    auto load = [source](const SObjectTag& t) {
      auto bytes = source->factory.ReadResource(t);
      TrimPrimeStoragePadding(t, bytes);
      return bytes;
    };
    std::optional< std::string > named;
    if (auto it = mount.groupNames.find(tag); it != mount.groupNames.end())
      named = it->second;
    auto ref = source ? m_pool.Resolve(tag, load, m_names, named, EmptyPrimeResource,
                                       [load, tag] { return load(tag); })
                      : DescribePrimeReference(tag, m_names);
    if (!source)
      std::cerr << std::format("Missing {} {:08X} in supplied PAKs, retaining reference {}\n",
                               tag.type.toString(), tag.id, ref.document);
    mount.resolved.emplace(tag, ref);
    return ref;
  }
  struct Part {
    std::string kind;
    u64 hash;
    std::vector< u8 > bytes;
    unsigned uses = 0;
    bool seen = false;
    std::string path;
  };
  std::map< std::pair< std::string, u64 >, std::vector< std::unique_ptr< Part > > > m_parts;
  std::map< std::string, std::vector< SObjectTag > > m_dependencies;
  bool m_planned = false;
  std::map< SObjectTag, std::set< SObjectTag > > m_skinRigs;
  void RememberCharacter(const Value& value) {
    std::optional< SObjectTag > rig;
    std::vector< SObjectTag > skins;
    for (const auto& entry : AsTuple(value)) {
      const auto& pair = AsTuple(entry);
      const auto& key = AsString(pair.at(0));
      const auto& ref = pair.at(1);
      if (key != "skin" && key != "frozenSkin" && key != "skeleton")
        continue;
      if (std::holds_alternative< std::nullptr_t >(ref.mData) ||
          (std::holds_alternative< s64 >(ref.mData) && AsInteger(ref) == 0))
        continue;
      auto type = key == "skeleton" ? "CINF" : "CSKR";
      auto child = ParseChildPath(ref, type);
      SObjectTag tag{chirp::FourCC(type), PrimeAssetId(child.identity)};
      if (key == "skeleton")
        rig = tag;
      else
        skins.push_back(tag);
    }
    if (rig)
      for (auto skin : skins)
        m_skinRigs[skin].insert(*rig);
  }
  std::optional< std::vector< Document > > m_rigTemplates;
  Document MakeArmature(const Document& raw) {
    return PrimeArmature(raw, [&]() -> const std::vector< Document >& {
      if (!m_rigTemplates) {
        m_rigTemplates.emplace();
        std::set< SObjectTag > seen;
        for (auto& mount : m_mounts)
          for (const auto& tag : mount->present)
            if (tag.type == "CINF" && seen.insert(tag).second)
              m_rigTemplates->push_back(
                  ReadPrimeAsset("retro_cinf", mount->factory.ReadResource(tag), {}));
      }
      return *m_rigTemplates;
    });
  }
  void FindStandaloneSkinRigs() {
    std::set< SObjectTag > seen;
    for (auto& mount : m_mounts)
      for (const auto& tag : mount->present)
        if (tag.type == "ANCS" && seen.insert(tag).second) {
          auto doc = ReadPrimeAsset(
              "retro_ancs", mount->factory.ReadResource(tag),
              [&](const SObjectTag& t) { return DescribePrimeReference(t, nullptr); });
          for (const auto& row : doc.mSections[0].mRows)
            RememberCharacter(row.mFields.at(0));
        }
  }

  Part& Component(std::string_view kind, std::span< const u8 > bytes) {
    auto key = std::make_pair(std::string(kind), ResourceHash(bytes));
    auto& bucket = m_parts[key];
    for (auto& p : bucket)
      if (std::ranges::equal(p->bytes, bytes))
        return *p;
    Require(!m_planned, "unplanned ANCS component");
    bucket.push_back(std::make_unique< Part >(
        Part{key.first, key.second, {bytes.begin(), bytes.end()}, 0, false, {}}));
    return *bucket.back();
  }
  void Discover(SMount& owner, const SObjectTag& tag) {
    if (!owner.discovered.insert(tag).second)
      return;
    auto ref = Resolve(owner, tag);
    if (tag.type == "DGRP")
      m_groupOwners[ref.document].insert(&owner);
    auto* source = Source(owner, tag);
    if (!source)
      return;
    // A content alias contributes archive ownership but its children are counted only once.
    auto [entry, first] = m_dependencies.try_emplace(ref.document);
    if (first) {
      auto type = DocumentType(tag);
      if (tag.type == "CMDL" || tag.type == "MREA")
        entry->second = PrimeModelTextures(source->factory.ReadResource(tag), tag.type == "MREA");
      else if (IsPrimeDocument(type)) {
        auto bytes = source->factory.ReadResource(tag);
        struct Occurrence {
          size_t start, end;
          Part* part;
        };
        std::vector< Occurrence > stack;
        ReadPrimeAsset(
            type, bytes,
            [&](const SObjectTag& child) {
              entry->second.push_back(child);
              return Resolve(owner, child);
            },
            [&](std::string_view kind, std::span< const u8 > record, Value& value) {
              if (kind == "Character")
                RememberCharacter(value);
              if (EmptyAncsComponent(kind, value))
                return;
              auto& p = Component(kind, record);
              size_t start = record.data() - bytes.data(), end = start + record.size();
              // Postorder callbacks delimit immediate children by their native byte ranges.
              // Count edges inside an identical parent only on its first occurrence.
              while (!stack.empty() && stack.back().start >= start && stack.back().end <= end) {
                if (!p.seen)
                  ++stack.back().part->uses;
                stack.pop_back();
              }
              stack.push_back({start, end, &p});
              p.seen = true;
            });
        for (auto& node : stack)
          ++node.part->uses;
      }
    }
    for (const auto& child : entry->second)
      Discover(owner, child);
  }
  void FinishPlan() {
    for (auto& mount : m_mounts) {
      auto visited = mount->discovered;
      for (const auto& tag : visited)
        if (tag.type == "CSKR")
          for (const auto& rig : m_skinRigs[tag])
            if (Source(*mount, rig))
              Discover(*mount, rig);
    }
    for (auto& [key, bucket] : m_parts) {
      std::ranges::sort(bucket, {}, [](const auto& p) -> const auto& { return p->bytes; });
      for (size_t i = 0; i < bucket.size(); ++i) {
        auto& p = *bucket[i];
        if (p.uses > 1 || p.kind == "CharacterSet" || p.kind == "AnimationSet")
          p.path = std::format("$/components/ANCS/{}/{:016X}{}.chirm", p.kind, p.hash,
                               i ? std::format("-{}", i) : "");
      }
    }
    m_planned = true;
  }
  static std::string DocumentType(const SObjectTag& tag) {
    auto type = "retro_" + tag.type.toString();
    std::ranges::transform(type, type.begin(),
                           [](unsigned char c) { return char(std::tolower(c)); });
    return type;
  }
  void Save(const std::string& reference, const Document* doc) {
    auto path = ResolveProjectPath(m_root, reference);
    fs::create_directories(path.parent_path());
    Require(!fs::exists(path), "conflicting output path " + reference);
    std::ofstream out(path, std::ios::binary);
    out.exceptions(std::ios::badbit | std::ios::failbit);
    if (doc && (doc->mTypeName == "retro_pak" || doc->mTypeName == "retro_dgrp")) {
      auto text = *doc;
      ConvertMixedLinks(text, true);
      WriteDocument(out, text);
    } else if (doc)
      WriteDocument(out, *doc);
    out.close();
  }
  SChildReference Visit(SMount& mount, const SObjectTag& tag) {
    auto ref = Resolve(mount, tag);
    if (m_written.contains(ref.document) || m_inProgress.contains(ref.document))
      return ref;
    m_inProgress.insert(ref.document);
    if (tag.type == "ANIM")
      Save(ref.document, nullptr);
    if (auto* source = Source(mount, tag); source && (tag.type == "CMDL" || tag.type == "MREA")) {
      for (const auto& texture : m_dependencies.at(ref.document))
        Visit(mount, texture);
      auto bytes = source->factory.ReadResource(tag);
      size_t index = 0;
      for (auto section : PrimeMaterialSections(bytes, tag.type == "MREA")) {
        auto base = ref.document.substr(0, ref.document.size() - 6) + ".materials";
        auto folder = index ? base + "/Set " + std::to_string(index) : base;
        UncookPrimeMaterialSet(
            section, folder, "Default", Catalog(),
            [&](const SObjectTag& child) { return Resolve(mount, child); },
            [&](const std::string& path, const Document& doc) { Save(path, &doc); }, m_programs);
        ++index;
      }
    }
    if (tag.type == "TXTR") {
      if (auto* source = Source(mount, tag)) {
        auto texture = ReadPrimeTexture(source->factory.ReadResource(tag), m_root, ref);
        if (texture)
          Save(ref.document, &*texture);
      }
    }
    auto type = DocumentType(tag);
    if (auto* source = Source(mount, tag); source && IsPrimeDocument(type)) {
      auto bytes = source->factory.ReadResource(tag);
      auto resolve = [&](const SObjectTag& child) { return Visit(mount, child); };
      auto doc = ReadPrimeAsset(
          type, bytes, resolve, [&](std::string_view kind, std::span< const u8 > bytes, Value& v) {
            std::string path;
            auto bucket = m_parts.find({std::string(kind), ResourceHash(bytes)});
            if (bucket != m_parts.end()) {
              for (const auto& candidate : bucket->second)
                if (std::ranges::equal(candidate->bytes, bytes)) {
                  path = candidate->path;
                  break;
                }
            }
            if (path.empty() && (kind == "CharacterSet" || kind == "AnimationSet"))
              path = ref.document + ".parts/" + std::string(kind) + ".chirm";
            if (path.empty())
              return;
            if (m_written.insert(path).second) {
              Document child;
              child.mTypeName = "retro_ancs_part";
              auto& section = child.mSections.emplace_back();
              section.mName = "component";
              AddRow(section, {MakeValue(std::string(kind)), std::move(v)});
              Save(path, &child);
            }
            v = MakeValue(path);
          });
      if (auto id = std::get_if< u32 >(&ref.identity))
        doc.mSections[0].mProperties.push_back({"assetID", MakeValue(*id), {}});
      if (tag.type == "CINF")
        doc = MakeArmature(doc);
      if (tag.type == "CSKR") {
        std::optional< Document > rig;
        std::string path;
        for (const auto& rigTag : m_skinRigs[tag])
          if (auto* src = Source(mount, rigTag)) {
            path = Visit(mount, rigTag).document;
            auto raw = ReadPrimeAsset("retro_cinf", src->factory.ReadResource(rigTag), resolve);
            rig = MakeArmature(raw);
            break;
          }
        NameSkinBones(doc, rig ? &*rig : nullptr, path);
      }
      Save(ref.document, &doc);
    }
    m_inProgress.erase(ref.document);
    m_written.insert(ref.document);
    return ref;
  }

public:
  CProject(std::vector< fs::path > inputs, fs::path root, const CResourceNames* names,
           fs::path materialCatalog)
  : m_names(names), m_root(std::move(root)), m_materialCatalog(std::move(materialCatalog)) {
    for (auto& p : inputs)
      p = fs::canonical(p);
    // Input order establishes mount precedence for single-resource extraction.
    std::set< std::string > filenames;
    for (const auto& path : inputs) {
      Require(filenames.insert(path.filename().string()).second, "duplicate PAK manifest filename");
      m_mounts.emplace_back(std::make_unique< SMount >(path));
    }
  }
  void Export(std::optional< SObjectTag > rootAsset) {
    if (rootAsset) {
      Require(Source(*m_mounts.front(), *rootAsset) != nullptr,
              "requested root asset missing from supplied PAKs");
      Require(rootAsset->type == "ANCS" || rootAsset->type == "CINF" || rootAsset->type == "CSKR" ||
                  rootAsset->type == "DGRP" || rootAsset->type == "EVNT" ||
                  rootAsset->type == "ANIM" || rootAsset->type == "TXTR" ||
                  rootAsset->type == "CMDL" || rootAsset->type == "MREA",
              "unsupported standalone asset type");
      if (rootAsset->type == "CSKR")
        FindStandaloneSkinRigs();
      Discover(*m_mounts.front(), *rootAsset);
      FinishPlan();
      Visit(*m_mounts.front(), *rootAsset);
      SaveIndex(IndexFor(*m_mounts.front()), "$/resource_paths.chirm");
      return;
    }
    // Count distinct archive owners of the exact DGRP contents, including unnamed entries.
    for (auto& mount : m_mounts)
      for (const auto& [tag, name] : mount->groupNames)
        Resolve(*mount, tag);
    for (auto& mount : m_mounts)
      for (const auto& tag : mount->present)
        if (tag.type == "DGRP")
          m_groupOwners[Resolve(*mount, tag).document].insert(mount.get());
    for (auto& mount : m_mounts)
      for (const auto& [name, tag] : mount->directory.names)
        Discover(*mount, tag);
    // Include unnamed content even for root formats whose dependencies are not yet decoded.
    // present is keyed by (FourCC, asset ID); repeated seek-table entries never reach this pass.
    for (auto& mount : m_mounts)
      for (const auto& tag : mount->present)
        Discover(*mount, tag);
    FinishPlan();
    for (auto& mount : m_mounts) {
      Document pak;
      pak.mTypeName = "retro_pak";
      auto& roots = pak.mSections.emplace_back();
      roots.mName = "named_resources";
      for (const auto& [name, tag] : mount->directory.names) {
        const auto ref = Resolve(*mount, tag);
        bool root = IsRootName(name);
        if (auto known = std::get_if< std::string >(&ref.identity))
          root = root && IsRootName(*known);
        if (tag.type == "DGRP" && root && Source(*mount, tag) &&
            m_groupOwners.at(ref.document).size() == 1) {
          auto group =
              ReadPrimeAsset("retro_dgrp", Source(*mount, tag)->factory.ReadResource(tag),
                             [&](const SObjectTag& child) { return Visit(*mount, child); });
          Tuple members;
          for (auto& row : group.mSections[0].mRows)
            members.push_back(std::move(row.mFields[0]));
          auto identity = std::visit([](const auto& v) { return MakeValue(v); }, ref.identity);
          AddRow(roots, MakeFields(name, std::string("group"), identity, members));
        } else {
          AddRow(roots, MakeFields(name, std::string("reference"),
                                   WriteReference(tag, Visit(*mount, tag))));
        }
      }
      auto index = IndexFor(*mount);
      if (!index.empty()) {
        auto path = "$/" + mount->path.filename().string() + ".resource_paths.chirm";
        roots.mProperties.push_back({"resourcePaths", MakeValue(path), {}});
        SaveIndex(index, path);
      }
      Save("$/" + mount->path.filename().string() + ".chirm", &pak);
    }
  }
};
} // namespace
void ExportPrimePaks(std::vector< fs::path > inputs, const fs::path& project,
                     const CResourceNames* names, std::optional< SObjectTag > rootAsset,
                     const fs::path& materialCatalog) {
  Require(!inputs.empty(), "expected at least one Prime PAK");
  Require(!fs::exists(project), "output project already exists");
  chirp::ChirpTemporaryFolder staging(project.parent_path());
  auto exportRoot = staging.GetPath() / "project";
  fs::create_directory(exportRoot);
  if (!rootAsset)
    std::ranges::sort(inputs);
  CProject(std::move(inputs), exportRoot, names, materialCatalog).Export(rootAsset);
  fs::rename(exportRoot, project);
}
} // namespace retro
