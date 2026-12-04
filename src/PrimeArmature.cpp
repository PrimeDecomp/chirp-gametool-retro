#include "PrimeArmature.hpp"
#include <algorithm>
#include <array>
#include <charconv>
#include <map>
#include <set>

namespace retro {
namespace {
constexpr int Root = 3, Character = 2, NoParent = 65535;
using Vec = std::array< float, 3 >;
template < class T >
auto& Member(T& record, std::string_view name) {
  for (auto& v : std::get< Tuple >(record.mData)) {
    auto& p = std::get< Tuple >(v.mData);
    if (AsString(p.at(0)) == name)
      return p.at(1);
  }
  throw std::runtime_error("missing CINF field " + std::string(name));
}
int Segment(const Value& value) {
  auto n = AsInteger(value);
  Require(n >= Root && n < 255, "segment outside the Prime joint range");
  return static_cast< int >(n);
}
std::string Fallback(int id) { return "Segment_" + std::to_string(id); }
Vec Position(const Value& value) {
  const auto& v = AsTuple(value);
  return {AsFloat(v.at(0)), AsFloat(v.at(1)), AsFloat(v.at(2))};
}
Value Vector(const Vec& v) { return MakeTuple(v[0], v[1], v[2]); }
struct Bone {
  int parent = Root;
  std::string name;
  Vec origin{};
  std::vector< int > links, children;
  bool stored = false;
};
using Bones = std::map< int, Bone >;
struct LayoutBone {
  int parent;
  std::string name;
  Vec origin;
};
using Layout = std::map< int, LayoutBone >;

Layout ReadLayout(const Document& doc) {
  Layout out;
  for (const auto& r : doc.mSections.at(0).mRows) {
    auto& v = r.mFields.at(0);
    out.emplace(
        Segment(Member(v, "id")),
        LayoutBone{int(AsInteger(Member(v, "parent"))), {}, Position(Member(v, "position"))});
  }
  for (const auto& v : AsTuple(Member(doc.mSections.at(1).mRows.at(0).mFields.at(0), "names"))) {
    auto i = out.find(Segment(Member(v, "bone")));
    if (i != out.end())
      i->second.name = AsString(Member(v, "name"));
  }
  return out;
}

// A compatible sibling layout must identify every surviving joint at the same
// ID and reproduce every parent edge after removal of the intervening gaps.
bool Fits(const Layout& candidate, const Bones& bones) {
  size_t anchors = 0;
  for (const auto& [id, b] : bones)
    if (b.stored) {
      auto it = candidate.find(id);
      if (it == candidate.end() || b.name.empty() || b.name != it->second.name)
        return false;
      if (id > 4)
        ++anchors;
      int p = it->second.parent;
      std::set< int > seen;
      while (p != Character && p != b.parent && !(bones.contains(p) && bones.at(p).stored)) {
        if (!seen.insert(p).second || !candidate.contains(p))
          return false;
        p = candidate.at(p).parent;
      }
      if (p != b.parent)
        return false;
    }
  return anchors != 0;
}

Value List(const std::vector< int >& ids, const Bones& bones) {
  Tuple out;
  for (int id : ids)
    out.push_back(MakeValue(bones.at(id).name));
  return MakeValue(std::move(out));
}
bool SequenceField(std::string_view name) {
  return name == "bodyPartsToKeep" || name == "cinfNodeOrder" || name == "cinfConnections" ||
         name == "cinfParents" || name == "cinfNames";
}
Value MapList(const Value& v, bool packing) {
  if (!std::holds_alternative< Tuple >(v.mData))
    return v;
  const auto& input = AsTuple(v);
  Tuple out(input.size());
  for (size_t i = 0; i < input.size(); ++i) {
    if (packing)
      out[i] = MakeTuple(std::to_string(i), MapList(input[i], true));
    else {
      const auto& pair = AsTuple(input[i]);
      const auto& key = AsString(pair.at(0));
      size_t n = 0;
      auto [end, error] = std::from_chars(key.data(), key.data() + key.size(), n);
      Require(error == std::errc{} && end == key.data() + key.size() && n < out.size() &&
                  key == std::to_string(n),
              "invalid armature list index");
      out[n] = MapList(pair.at(1), false);
    }
  }
  return MakeValue(std::move(out));
}
std::map< std::string, Value > Metadata(const Document& doc) {
  std::map< std::string, Value > fields;
  for (const auto& block : doc.mUserData)
    if (block.mNamespaceName == "retro")
      for (const auto& f : block.mFields)
        fields.emplace(f.mName, f.mValue);
  return fields;
}
} // namespace

void PackArmatureMetadata(Document& doc) {
  for (auto& block : doc.mUserData)
    if (block.mNamespaceName == "retro")
      for (auto& field : block.mFields)
        if (SequenceField(field.mName))
          field.mValue = MapList(field.mValue, true);
}
void UnpackArmatureMetadata(Document& doc) {
  auto* sec = doc.FindSection("userdata");
  if (!sec)
    return;
  for (auto i = sec->mRows.begin(); i != sec->mRows.end(); ++i)
    if (AsString(i->mFields.at(0)) == "retro") {
      auto& block = doc.mUserData.emplace_back();
      block.mNamespaceName = "retro";
      for (const auto& f : AsTuple(i->mFields.at(1))) {
        const auto& pair = AsTuple(f);
        const auto& name = AsString(pair.at(0));
        block.mFields.push_back(
            {name, SequenceField(name) ? MapList(pair.at(1), false) : pair.at(1), {}});
      }
      sec->mRows.erase(i);
      if (sec->mRows.empty())
        std::erase_if(doc.mSections, [](const auto& s) { return s.mName == "userdata"; });
      else
        sec->mCounts.front().mValue = sec->mRows.size();
      break;
    }
}

Document PrimeArmature(const Document& cinf,
                       const std::function< const std::vector< Document >&() >& related) {
  const auto& rows = cinf.mSections.at(0);
  const auto& directory = cinf.mSections.at(1).mRows.at(0).mFields.at(0);
  Bones bones;
  std::vector< int > order, build;
  std::vector< std::pair< std::string, int > > directoryNames;
  for (const auto& row : rows.mRows) {
    const auto& record = row.mFields.at(0);
    int id = Segment(Member(record, "id"));
    auto& b = bones[id];
    Require(!b.stored, "duplicate CINF segment");
    b.stored = true;
    order.push_back(id);
    auto& p = Member(record, "parent");
    b.parent = AsInteger(p) == Character ? Character : Segment(p);
    if (b.parent != Character)
      bones.try_emplace(b.parent);
    b.origin = Position(Member(record, "position"));
    for (const auto& v : AsTuple(Member(record, "linkedBones"))) {
      int link = AsInteger(v) == Character ? Character : Segment(v);
      b.links.push_back(link);
      if (link != Character)
        bones.try_emplace(link);
    }
  }
  for (auto& v : AsTuple(Member(directory, "buildOrder"))) {
    int id = Segment(v);
    build.push_back(id);
    bones.try_emplace(id);
  }
  for (auto& v : AsTuple(Member(directory, "names"))) {
    auto id = Segment(Member(v, "bone"));
    auto& name = AsString(Member(v, "name"));
    directoryNames.emplace_back(name, id);
    if (bones[id].name.empty())
      bones[id].name = name;
  }
  // Body rows use native segment minus Root as their stable CHIRP joint index.
  // Null, Character and Invalid are runtime sentinels and have no joint row.
  int last = bones.empty() ? Character : bones.rbegin()->first;
  std::vector< Layout > candidates;
  const bool sparse = int(order.size()) < last - Root + 1;
  if (sparse && related)
    for (const auto& other : related()) {
      auto layout = ReadLayout(other);
      bool suppliesGap = false;
      for (auto& [id, b] : layout)
        if (id >= Root && id <= last && (!bones.contains(id) || !bones.at(id).stored))
          suppliesGap = true;
      if (suppliesGap && Fits(layout, bones))
        candidates.push_back(std::move(layout));
    }
  std::set< int > inferred;
  for (int id = Root; id <= last; ++id) {
    if (bones[id].stored)
      continue;
    std::optional< LayoutBone > match;
    bool conflict = false;
    for (auto& layout : candidates)
      if (auto it = layout.find(id); it != layout.end()) {
        const auto& other = it->second;
        if (other.name.empty() || other.parent > last ||
            (match && (other.name != match->name || other.parent != match->parent ||
                       other.origin != match->origin))) {
          conflict = true;
          break;
        }
        if (!bones[id].name.empty() && bones[id].name != other.name) {
          conflict = true;
          break;
        }
        match = other;
      }
    if (match && !conflict) {
      auto& b = bones[id];
      b.name = match->name;
      b.parent = match->parent;
      b.origin = match->origin;
      inferred.insert(id);
    }
  }
  // Restore a bypassed parent only if the matching layouts agree throughout the chain.
  std::map< int, int > cookedParents;
  for (int id : order) {
    auto& b = bones.at(id);
    cookedParents[id] = b.parent;
    std::set< int > parents;
    for (auto& candidate : candidates)
      parents.insert(candidate.at(id).parent);
    if (parents.size() == 1 && inferred.contains(*parents.begin())) {
      int p = *parents.begin();
      std::set< int > seen;
      while (inferred.contains(p) && seen.insert(p).second)
        p = bones.at(p).parent;
      if (p == b.parent)
        b.parent = *parents.begin();
    }
  }
  std::set< std::string > names;
  for (auto& [id, b] : bones)
    if (!b.name.empty())
      Require(names.insert(b.name).second, "duplicate CINF bone name");
  if (!bones.empty())
    for (int id = Root; id <= bones.rbegin()->first; ++id) {
      auto& b = bones[id];
      if (b.name.empty()) {
        b.name = Fallback(id);
        while (!names.insert(b.name).second)
          b.name += "_";
      }
      if (!b.stored && !inferred.contains(id)) {
        std::set< int > candidates;
        for (const auto& [other, a] : bones)
          if (a.stored && a.parent != id && std::ranges::find(a.links, id) != a.links.end())
            candidates.insert(other);
        b.parent = id == Root ? Character : candidates.size() == 1 ? *candidates.begin() : Root;
      }
    }
  // CHierarchyPoseBuilder::BuildIntoHeirarchy recursively inserts the parent
  // first, then prepends each new child to the sibling chain.
  std::set< int > done, active;
  auto insert = [&](auto& self, int id) -> void {
    if (done.contains(id))
      return;
    Require(active.insert(id).second, "cycle in CINF parents");
    auto& b = bones.at(id);
    if (b.parent != Character) {
      self(self, b.parent);
      auto& p = bones.at(b.parent);
      p.children.insert(p.children.begin(), id);
      if (!b.stored && !inferred.contains(id))
        b.origin = p.origin;
    }
    done.insert(id);
    active.erase(id);
  };
  for (int id : build)
    insert(insert, id);
  for (auto& [id, b] : bones)
    insert(insert, id);
  Document doc;
  doc.mTypeName = "chirp_armature";
  auto& meta = doc.mUserData.emplace_back();
  meta.mNamespaceName = "retro";
  for (const auto& p : rows.mProperties)
    if (p.mName == "assetID" || p.mName == "resourceIdentity")
      meta.mFields.push_back(p);
  meta.mFields.push_back({"bodyPartsToKeep", List(build, bones), {}});
  std::set< int > kept(build.begin(), build.end());
  std::vector< int > defaultOrder;
  for (auto& [id, b] : bones)
    if (id != Root && kept.contains(id))
      defaultOrder.push_back(id);
  if (kept.contains(Root))
    defaultOrder.push_back(Root);
  if (order != defaultOrder)
    meta.mFields.push_back({"cinfNodeOrder", List(order, bones), {}});
  Tuple parentOverrides;
  for (int id : order)
    if (cookedParents.at(id) != Character && !bones.at(cookedParents.at(id)).stored)
      parentOverrides.push_back(MakeTuple(bones.at(id).name, bones.at(cookedParents.at(id)).name));
  if (!parentOverrides.empty())
    meta.mFields.push_back({"cinfParents", MakeValue(parentOverrides), {}});
  Tuple linkOverrides;
  for (int id : order) {
    auto& b = bones.at(id);
    std::vector< int > expected{cookedParents.at(id)};
    for (int child : order)
      if (cookedParents.at(child) == id)
        expected.push_back(child);
    std::sort(expected.begin() + 1, expected.end());
    if (expected != b.links) {
      Tuple linkNames;
      for (int link : b.links)
        linkNames.push_back(link == Character ? Value{} : MakeValue(bones.at(link).name));
      linkOverrides.push_back(MakeTuple(b.name, linkNames));
    }
  }
  if (!linkOverrides.empty())
    meta.mFields.push_back({"cinfConnections", MakeValue(linkOverrides), {}});
  std::vector< std::pair< std::string, int > > expectedNames;
  for (int id : order)
    expectedNames.emplace_back(bones.at(id).name, id);
  std::ranges::sort(expectedNames);
  if (directoryNames != expectedNames) {
    Tuple names;
    for (auto& [name, id] : directoryNames)
      names.push_back(MakeTuple(name, bones.at(id).name));
    meta.mFields.push_back({"cinfNames", MakeValue(std::move(names)), {}});
  }
  doc.mSections.resize(2);
  auto& joints = doc.mSections[0];
  joints.mName = "joints";
  auto& skin = doc.mSections[1];
  skin.mName = "skin";
  Tuple matrices;
  for (auto& [id, b] : bones) {
    Vec local = b.origin;
    if (b.parent != Character)
      for (size_t k = 0; k < 3; ++k)
        local[k] -= bones.at(b.parent).origin[k];
    Tuple children;
    for (int c : b.children)
      children.push_back(MakeValue(c - Root));
    AddRow(joints, MakeFields(b.name, b.parent == Character ? NoParent : b.parent - Root, children,
                              0, Vector(local), MakeTuple(0, 0, 0, 1), MakeTuple(1, 1, 1)));
    matrices.push_back(
        MakeTuple(1, 0, 0, -b.origin[0], 0, 1, 0, -b.origin[1], 0, 0, 1, -b.origin[2]));
  }
  AddRow(skin, MakeFields(Tuple{}, matrices));
  return doc;
}

Document PrimeSkeleton(const Document& doc) {
  auto fields = Metadata(doc);
  auto* joints = doc.FindSection("joints");
  auto* skin = doc.FindSection("skin");
  Require(joints && skin && fields.contains("bodyPartsToKeep"),
          "expected a Prime armature with bodyPartsToKeep and bind matrices");
  const auto& matrices = AsTuple(skin->mRows.at(0).mFields.at(1));
  size_t count = joints->mRows.size();
  Require(count <= 255 - Root && matrices.size() == count, "wrong number of Prime bind matrices");
  Bones bones;
  std::map< std::string, int > ids;
  std::vector< Vec > bind(count), local(count);
  for (size_t i = 0; i < count; ++i) {
    auto& f = joints->mRows[i].mFields;
    auto id = int(i) + Root;
    auto& b = bones[id];
    b.name = AsString(f.at(0));
    Require(ids.emplace(b.name, id).second, "duplicate armature name");
    auto parent = AsInteger(f.at(1));
    Require(parent == NoParent || (parent >= 0 && size_t(parent) < count), "invalid joint parent");
    b.parent = parent == NoParent ? Character : int(parent) + Root;
    local[i] = Position(f.at(4));
    auto& mat = AsTuple(matrices[i]);
    for (size_t k = 0; k < 3; ++k)
      bind[i][k] = -AsFloat(mat.at(4 * k + 3));
    for (size_t k = 0; k < 4; ++k)
      Require(AsFloat(AsTuple(f.at(5)).at(k)) == float(k == 3),
              "Prime 1 CINF cannot encode joint rotation");
    for (auto& v : AsTuple(f.at(6)))
      Require(AsFloat(v) == 1, "Prime 1 CINF cannot encode joint scale");
  }
  std::set< int > reached, active;
  auto build = [&](auto& self, int id) -> void {
    if (reached.contains(id))
      return;
    Require(active.insert(id).second, "cycle in armature parents");
    auto& b = bones.at(id);
    Vec parent{}, parentBind{};
    if (b.parent != Character) {
      self(self, b.parent);
      parent = bones.at(b.parent).origin;
      parentBind = bind.at(b.parent - Root);
    }
    size_t i = id - Root;
    for (size_t k = 0; k < 3; ++k) {
      // Local subtraction can discard low bits. The inverse bind translation
      // gives the exact native rest origin when the authored offset is unchanged.
      if (local[i][k] == bind[i][k] - parentBind[k])
        b.origin[k] =
            parent[k] == parentBind[k] ? bind[i][k] : bind[i][k] + (parent[k] - parentBind[k]);
      else
        b.origin[k] = parent[k] + local[i][k];
    }
    reached.insert(id);
    active.erase(id);
  };
  auto idFor = [&](const Value& v) {
    auto i = ids.find(AsString(v));
    Require(i != ids.end(), "unknown CINF bone name " + AsString(v));
    return i->second;
  };
  std::vector< int > keep, order;
  for (auto& v : AsTuple(fields.at("bodyPartsToKeep"))) {
    auto id = idFor(v);
    keep.push_back(id);
    build(build, id);
  }
  if (fields.contains("cinfNodeOrder"))
    for (auto& v : AsTuple(fields.at("cinfNodeOrder")))
      order.push_back(idFor(v));
  else {
    std::set< int > stored(keep.begin(), keep.end());
    for (int id : stored)
      if (id != Root)
        order.push_back(id);
    if (stored.contains(Root))
      order.push_back(Root);
  }
  auto pair = [](const char* key, Value v) { return MakeTuple(std::string(key), v); };
  Document raw;
  raw.mTypeName = "retro_cinf";
  raw.mSections.resize(2);
  auto& rows = raw.mSections[0];
  rows.mName = "bones";
  for (auto key : {"assetID", "resourceIdentity"})
    if (fields.contains(key))
      rows.mProperties.push_back({key, fields.at(key), {}});
  std::map< int, Tuple > overrides;
  if (fields.contains("cinfConnections"))
    for (auto& entry : AsTuple(fields.at("cinfConnections"))) {
      auto& p = AsTuple(entry);
      for (auto& target : AsTuple(p.at(1)))
        overrides[idFor(p[0])].push_back(MakeValue(
            std::holds_alternative< std::nullptr_t >(target.mData) ? Character : idFor(target)));
      overrides.try_emplace(idFor(p[0]));
    }
  std::set< int > present(order.begin(), order.end());
  Require(present.size() == order.size(), "duplicate CINF record");
  std::map< int, int > nativeParent;
  for (int id : order) {
    build(build, id);
    int parent = bones.at(id).parent;
    while (parent != Character && !present.contains(parent))
      parent = bones.at(parent).parent;
    nativeParent[id] = parent;
  }
  if (fields.contains("cinfParents"))
    for (auto& v : AsTuple(fields.at("cinfParents"))) {
      auto& pair = AsTuple(v);
      nativeParent.at(idFor(pair.at(0))) = idFor(pair.at(1));
    }
  for (int id : order) {
    auto& b = bones.at(id);
    Tuple links{MakeValue(nativeParent.at(id))};
    for (int c : present)
      if (nativeParent.at(c) == id)
        links.push_back(MakeValue(c));
    if (overrides.contains(id))
      links = overrides.at(id);
    AddRow(rows,
           {MakeTuple(pair("id", MakeValue(id)), pair("parent", MakeValue(nativeParent.at(id))),
                      pair("position", Vector(b.origin)), pair("linkedBones", MakeValue(links)))});
  }
  Tuple buildIds, names;
  for (int id : keep)
    buildIds.push_back(MakeValue(id));
  auto addName = [&](const std::string& name, int id) {
    names.push_back(MakeTuple(pair("name", MakeValue(name)), pair("bone", MakeValue(id))));
  };
  if (fields.contains("cinfNames"))
    for (auto& v : AsTuple(fields.at("cinfNames"))) {
      auto& p = AsTuple(v);
      addName(AsString(p.at(0)), idFor(p.at(1)));
    }
  else
    for (const auto& [name, id] : ids)
      if (present.contains(id))
        addName(name, id);
  auto& dir = raw.mSections[1];
  dir.mName = "bone_directory";
  AddRow(dir,
         {MakeTuple(pair("buildOrder", MakeValue(buildIds)), pair("names", MakeValue(names)))});
  return raw;
}

void NameSkinBones(Document& doc, const Document* armature, const std::string& path) {
  auto& sec = doc.mSections.at(0);
  sec.mProperties.push_back({"armature", armature ? MakeValue(path) : Value{}, {}});
  for (auto& row : sec.mRows)
    for (auto& w : std::get< Tuple >(Member(row.mFields.at(0), "weights").mData)) {
      auto& bone = Member(w, "bone");
      int id = Segment(bone);
      const auto* joints = armature ? armature->FindSection("joints") : nullptr;
      bone = joints && size_t(id - Root) < joints->mRows.size()
                 ? joints->mRows[id - Root].mFields.at(0)
                 : MakeValue(Fallback(id));
    }
}
void ResolveSkinBones(Document& doc, const fs::path& root) {
  auto& sec = doc.mSections.at(0);
  auto prop = std::ranges::find(sec.mProperties, "armature", &Document::PropertyStatement::mName);
  if (prop == sec.mProperties.end())
    return;
  std::map< std::string, int > ids;
  if (auto path = std::get_if< std::string >(&prop->mValue.mData)) {
    auto arm = ReadProjectDocument(ResolveProjectPath(root, *path), root);
    Require(arm.mTypeName == "chirp_armature" && arm.FindSection("joints"),
            "CSKR requires a CHIRP armature");
    int id = Root;
    for (auto& row : arm.FindSection("joints")->mRows)
      ids.emplace(AsString(row.mFields[0]), id++);
  }
  sec.mProperties.erase(prop);
  for (auto& row : sec.mRows)
    for (auto& w : std::get< Tuple >(Member(row.mFields.at(0), "weights").mData)) {
      auto& bone = Member(w, "bone");
      auto name = AsString(bone);
      if (auto it = ids.find(name); it != ids.end())
        bone = MakeValue(it->second);
      else {
        Require(name.starts_with("Segment_"), "skin bone absent from armature: " + name);
        int id = 0;
        auto [end, error] = std::from_chars(name.data() + 8, name.data() + name.size(), id);
        Require(error == std::errc{} && end == name.data() + name.size() && id >= Root &&
                    id < 255 && name == Fallback(id),
                "invalid generated segment name");
        bone = MakeValue(id);
      }
    }
}
} // namespace retro
