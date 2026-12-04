#include "PrimeProject.hpp"
#include "libchirp/ChirpTemporaryFolder.hpp"
#include <algorithm>
#include <fstream>
#include <iostream>

namespace retro {
Value WriteReference(const SObjectTag& tag, const SChildReference& ref) {
  auto identity = std::visit([](const auto& value) { return MakeValue(value); }, ref.identity);
  return MakeTuple(tag.type.toString(), identity, ref.document);
}

SObjectTag ReadReference(const Value& value) {
  const auto& fields = AsTuple(value);
  Require(fields.size() == 3, "expected resource type, identity and document");
  const auto& type = AsString(fields[0]);
  Require(type.size() == 4, "expected a resource FourCC");
  const auto& document = AsString(fields[2]);
  Require(document.starts_with("$/") && document.ends_with(".chirm") &&
              fs::path(document).lexically_normal().generic_string() == document &&
              document.find_first_of("\\:") == document.npos,
          "invalid child document path");
  PrimeIdentity identity;
  if (auto path = std::get_if< std::string >(&fields[1].mData))
    identity = *path;
  else {
    auto id = AsInteger(fields[1]);
    Require(id >= 0 && id <= UINT32_MAX, "Prime asset ID out of range");
    identity = static_cast< u32 >(id);
  }
  return {chirp::FourCC(type.c_str()), PrimeAssetId(identity)};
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
  std::map< std::string, std::set< const SMount* > > m_groupOwners;
  std::set< std::string > m_written;
  std::set< std::string > m_inProgress;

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
    auto* source = Source(mount, tag);
    auto load = [&](const SObjectTag& t) { return source->factory.ReadResource(t); };
    std::optional< std::string > named;
    if (auto it = mount.groupNames.find(tag); it != mount.groupNames.end())
      named = it->second;
    auto ref =
        source ? m_pool.Resolve(tag, load, m_names, named) : DescribePrimeReference(tag, m_names);
    if (!source)
      std::cerr << std::format("Missing {} {:08X} in supplied PAKs, retaining reference {}\n",
                               tag.type.toString(), tag.id, ref.document);
    mount.resolved.emplace(tag, ref);
    return ref;
  }
  void DiscoverGroups(SMount& owner, const SObjectTag& tag) {
    if (tag.type != "DGRP" || !owner.discovered.insert(tag).second)
      return;
    auto ref = Resolve(owner, tag);
    m_groupOwners[ref.document].insert(&owner);
    if (auto* source = Source(owner, tag)) {
      ReadPrimeAsset("retro_dgrp", source->factory.ReadResource(tag), [&](const SObjectTag& child) {
        DiscoverGroups(owner, child);
        return Resolve(owner, child);
      });
    }
  }
  void Save(const std::string& reference, const Document* doc) {
    auto path = ResolveProjectPath(m_root, reference);
    fs::create_directories(path.parent_path());
    Require(!fs::exists(path), "conflicting output path " + reference);
    std::ofstream out(path, std::ios::binary);
    out.exceptions(std::ios::badbit | std::ios::failbit);
    if (doc)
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
    auto type = "retro_" + tag.type.toString();
    std::ranges::transform(type, type.begin(),
                           [](unsigned char c) { return char(std::tolower(c)); });
    if (auto* source = Source(mount, tag); source && IsPrimeDocument(type)) {
      auto bytes = source->factory.ReadResource(tag);
      auto resolve = [&](const SObjectTag& child) { return Visit(mount, child); };
      auto doc = ReadPrimeAsset(type, bytes, resolve);
      doc.mSections[0].mProperties.push_back(
          {"resourceIdentity",
           std::visit([](const auto& v) { return MakeValue(v); }, ref.identity),
           {}});
      Save(ref.document, &doc);
    }
    m_inProgress.erase(ref.document);
    m_written.insert(ref.document);
    return ref;
  }

public:
  CProject(std::vector< fs::path > inputs, fs::path root, const CResourceNames* names)
  : m_names(names), m_root(std::move(root)) {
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
                  rootAsset->type == "ANIM",
              "unsupported standalone asset type");
      Visit(*m_mounts.front(), *rootAsset);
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
        DiscoverGroups(*mount, tag);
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
          AddRow(roots, MakeFields(name, std::string("group"), identity, members,
                                   group.mSections[0].mProperties[0].mValue));
        } else {
          AddRow(roots, MakeFields(name, std::string("reference"),
                                   WriteReference(tag, Visit(*mount, tag))));
        }
      }
      Save("$/" + mount->path.filename().string() + ".chirm", &pak);
    }
  }
};
} // namespace
void ExportPrimePaks(std::vector< fs::path > inputs, const fs::path& project,
                     const CResourceNames* names, std::optional< SObjectTag > rootAsset) {
  Require(!inputs.empty(), "expected at least one Prime PAK");
  Require(!fs::exists(project), "output project already exists");
  chirp::ChirpTemporaryFolder staging(project.parent_path());
  auto exportRoot = staging.GetPath() / "project";
  fs::create_directory(exportRoot);
  if (!rootAsset)
    std::ranges::sort(inputs);
  CProject(std::move(inputs), exportRoot, names).Export(rootAsset);
  fs::rename(exportRoot, project);
}
} // namespace retro
