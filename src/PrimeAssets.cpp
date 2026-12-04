#include "PrimeArmature.hpp"
#include "PrimeCmdl.hpp"
#include "PrimeProject.hpp"
#include "libchirp/ChirpBinarySectionManager.hpp"

#include <bit>
#include <cmath>

namespace retro {
namespace {
enum class Asset { Ancs, Group, Skeleton, Skin, Events, Part };
struct Format {
  Asset kind;
  chirp::FourCC code;
  const char* type;
  const char* section;
};
constexpr Format formats[] = {{Asset::Ancs, "RACS", "retro_ancs", "character_set"},
                              {Asset::Group, "RDGP", "retro_dgrp", "members"},
                              {Asset::Skeleton, "RCIN", "retro_cinf", "bones"},
                              {Asset::Skin, "RCSK", "retro_cskr", "vertex_groups"},
                              {Asset::Events, "REVT", "retro_evnt", "events"},
                              {Asset::Part, "RPRT", "retro_ancs_part", "component"}};
constexpr auto& FormatOf(Asset kind) { return formats[static_cast< unsigned >(kind)]; }
Asset GetKind(std::string_view type) {
  for (const auto& format : formats)
    if (format.type == type)
      return format.kind;
  throw std::invalid_argument("unknown Prime document type");
}

// One grammar drives both directions. The CHIRB representation also writes the
// identity discriminator and document path at each resource reference.
class CFields {
  std::span< const u8 > m_input;
  std::vector< u8 >* m_output = nullptr;
  size_t m_offset = 0;
  bool m_little = false;
  bool m_interchange = false;
  RefResolver m_resolve;
  std::function< void(const Value&) > m_visit;

public:
  CFields(std::span< const u8 > input, bool little, bool interchange, RefResolver resolve = {})
  : m_input(input), m_little(little), m_interchange(interchange), m_resolve(std::move(resolve)) {}
  CFields(std::vector< u8 >& out, bool little, bool interchange,
          std::function< void(const Value&) > visit = {})
  : m_output(&out), m_little(little), m_interchange(interchange), m_visit(std::move(visit)) {}
  PartCallback part;
  size_t nativeSize = 0;
  std::span< const u8 > InputTail() const { return m_input.subspan(m_offset); }
  void Complete(std::string_view kind, std::span< const u8 > start, Value& value) {
    if (part && !kind.empty())
      part(kind, start.first(start.size() - Remaining()), value);
  }
  bool Reading() const { return !m_output; }
  size_t Remaining() const { return m_input.size() - m_offset; }
  u32 Word(unsigned width, u32 value = 0) {
    if (Reading())
      Require(width <= Remaining(), "truncated Prime resource field");
    u32 result = 0;
    for (unsigned n = 0; n < width; ++n) {
      auto shift = 8 * (m_little ? n : width - 1 - n);
      if (Reading())
        result |= u32(m_input[m_offset++]) << shift;
      else
        m_output->push_back(static_cast< u8 >(value >> shift));
    }
    return Reading() ? result : value;
  }
  u32 Number(Value& v, unsigned width = 4) {
    if (Reading()) {
      auto n = Word(width);
      v = MakeValue(n);
      return n;
    }
    auto n = AsInteger(v);
    Require(n >= 0 && u64(n) < (u64(1) << (width * 8)), "unsigned field out of range");
    return Word(width, static_cast< u32 >(n));
  }
  void Real(Value& v) {
    if (Reading()) {
      float f = std::bit_cast< float >(Word(4));
      Require(std::isfinite(f), "nonfinite Prime float");
      v = MakeValue(f);
    } else {
      auto f = AsFloat(v);
      Require(std::isfinite(f), "float out of range");
      Word(4, std::bit_cast< u32 >(f));
    }
  }
  void String(Value& v, unsigned fixed = 0) {
    if (Reading()) {
      std::string s;
      if (fixed)
        for (unsigned n = 0; n < fixed; ++n)
          s.push_back(char(Word(1)));
      else
        while (auto c = Word(1))
          s.push_back(char(c));
      v = MakeValue(s);
    } else {
      const auto& s = AsString(v);
      Require(s.find('\0') == s.npos && (!fixed || s.size() == fixed), "invalid native string");
      for (unsigned char c : s)
        Word(1, c);
      if (!fixed)
        Word(1, 0);
    }
  }
  void Ref(Value& value, const std::string& type, bool typed = false) {
    auto store = [&](const SChildReference& ref) {
      value = typed ? WriteReference({chirp::FourCC(type.c_str()), PrimeAssetId(ref.identity)}, ref)
                    : ChildPath(ref);
    };
    if (Reading()) {
      if (!m_interchange) {
        auto id = Word(4);
        if (id == UINT32_MAX)
          value = Value();
        else if (!id)
          value = MakeValue(0);
        else
          store(m_resolve({chirp::FourCC(type.c_str()), id}));
        return;
      }
      auto marker = Word(1);
      if (marker == 0) {
        value = Value();
        return;
      }
      if (marker == 3) {
        value = MakeValue(0);
        return;
      }
      Require(marker == 1 || marker == 2 || marker == 4 || marker == 5,
              "invalid child identity kind");
      Value identity, path;
      if (marker == 5) {
        Number(identity);
        value = typed ? MakeTuple(type, identity) : identity;
        return;
      }
      if (marker == 1)
        Number(identity);
      else if (marker == 2)
        String(identity);
      String(path);
      auto ref = marker == 4 ? ParseChildPath(path, type)
                             : ParseChildPath(MakeTuple(type, identity, path), type);
      store(ref);
      return;
    }
    if (std::holds_alternative< std::nullptr_t >(value.mData)) {
      Word(m_interchange ? 1 : 4, m_interchange ? 0 : UINT32_MAX);
      return;
    }
    if (std::holds_alternative< s64 >(value.mData) && AsInteger(value) == 0) {
      Word(m_interchange ? 1 : 4, m_interchange ? 3 : 0);
      return;
    }
    auto ref = typed ? ParseTypedReference(value) : ParseChildPath(value, type);
    auto id = PrimeAssetId(ref.identity);
    if (!m_interchange) {
      if (m_visit)
        m_visit(typed ? value : MakeTuple(type, value));
      Word(4, id);
      return;
    }
    auto link = ChildPath(ref);
    if (std::holds_alternative< s64 >(link.mData)) {
      Word(1, 5);
      Word(4, id);
    } else {
      Word(1, 4);
      String(link);
    }
  }
  u32 Count(size_t count) {
    Require(count <= UINT32_MAX, "too many entries");
    return Word(4, static_cast< u32 >(count));
  }
  template < class F >
  void Array(Value& value, F item, std::optional< u32 > fixed = {}) {
    if (Reading())
      value = Value(Tuple{});
    auto& a = std::get< Tuple >(value.mData);
    auto count = fixed ? *fixed : Count(a.size());
    if (Reading())
      Require(count <= Remaining(), "impossible array count");
    else
      Require(a.size() == count, "array length mismatch");
    for (u32 i = 0; i < count; ++i)
      item(Reading() ? a.emplace_back() : a[i]);
  }
  void Identity(Section& section, bool present) {
    if (m_interchange && Reading()) {
      auto kind = Word(1);
      Require(kind <= 2, "invalid document identity");
      if (kind) {
        Value value;
        if (kind == 1)
          Number(value);
        else {
          String(value);
          PrimeAssetId(AsString(value));
        }
        section.mProperties.push_back(
            {kind == 1 ? "assetID" : "resourceIdentity", std::move(value), {}});
      }
    } else if (present) {
      auto& v = section.mProperties.front().mValue;
      if (auto* text = std::get_if< std::string >(&v.mData)) {
        PrimeAssetId(*text);
        if (m_interchange) {
          Word(1, 2);
          String(v);
        }
      } else {
        auto n = AsInteger(v);
        Require(n >= 0 && n <= UINT32_MAX, "invalid document asset ID");
        if (m_interchange) {
          Word(1, 1);
          Number(v);
        }
      }
    } else if (m_interchange)
      Word(1, 0);
  }
  void FinishPayload() {
    if (m_interchange) {
      // Legacy section revisions carry a trailing alignment byte.
      const auto value = Word(1, 1);
      Require(value == 1 || value == 32, "invalid legacy alignment");
    } else if (Reading()) {
      nativeSize = m_offset;
      const auto n = Remaining();
      Require(!n || (n < 32 && m_input.size() % 32 == 0), "unexpected trailing native data");
      m_offset += n;
    }
  }
};

class CRecord {
  CFields& m_io;
  Value& m_value;
  std::string m_kind;
  std::span< const u8 > m_start;
  Tuple& m_members;
  size_t m_next = 0;

public:
  CRecord(CFields& io, Value& v, std::string kind = {})
  : m_io(io)
  , m_value(v)
  , m_kind(std::move(kind))
  , m_start(io.InputTail())
  , m_members([&]() -> Tuple& {
    if (io.Reading())
      v = Value(Tuple{});
    return std::get< Tuple >(v.mData);
  }()) {}
  Value& Field(std::string name) {
    if (m_io.Reading())
      m_members.push_back(MakeTuple(name, Value{}));
    Require(m_next < m_members.size(), "missing " + name);
    auto& pair = std::get< Tuple >(m_members[m_next++].mData);
    Require(pair.size() == 2 && AsString(pair[0]) == name, "expected field " + name);
    return pair[1];
  }
  u32 Number(std::string name, unsigned width = 4) { return m_io.Number(Field(name), width); }
  void Real(std::string name) { m_io.Real(Field(name)); }
  void String(std::string name) { m_io.String(Field(name)); }
  void Ref(std::string name, std::string type) { m_io.Ref(Field(name), type); }
  template < class F >
  void Array(std::string name, F item) {
    auto start = m_io.InputTail();
    auto& value = Field(name);
    m_io.Array(value, item);
    if (!m_kind.empty())
      m_io.Complete(m_kind + "." + name, start, value);
  }
  void End() {
    Require(m_next == m_members.size(), "unexpected fields in Prime record");
    m_io.Complete(m_kind, m_start, m_value);
  }
};

void Anim(CFields& io, Value& value, unsigned depth = 0) {
  Require(depth < 96, "meta-animation nesting limit");
  CRecord r(io, value, "MetaAnimation");
  auto child = [&](Value& v) { Anim(io, v, depth + 1); };
  switch (r.Number("kind")) {
  case 0:
    r.Ref("animation", "ANIM");
    r.Number("primitive");
    r.String("name");
    r.Real("time");
    r.Number("timeMode");
    break;
  case 1:
  case 2:
    child(r.Field("first"));
    child(r.Field("second"));
    r.Real("blend");
    r.Number("flag", 1);
    break;
  case 3:
    r.Array("choices", [&](Value& v) {
      CRecord c(io, v, "WeightedAnimation");
      child(c.Field("animation"));
      c.Number("weight");
      c.End();
    });
    break;
  case 4:
    r.Array("sequence", child);
    break;
  default:
    throw std::runtime_error("unknown meta-animation kind");
  }
  r.End();
}
void Transition(CFields& io, Value& value) {
  CRecord r(io, value, "MetaTransition");
  switch (r.Number("kind")) {
  case 0:
    Anim(io, r.Field("animation"));
    break;
  case 1:
  case 2:
    r.Real("duration");
    r.Number("durationMode");
    r.Number("flag", 1);
    r.Number("runA", 1);
    r.Number("flags");
    break;
  case 3:
    break;
  default:
    throw std::runtime_error("unknown transition kind");
  }
  r.End();
}
void Pas(CFields& io, Value& value) {
  auto start = io.InputTail();
  Value magic = MakeValue(std::string("PAS4"));
  io.String(magic, 4);
  Require(AsString(magic) == "PAS4", "invalid PAS database");
  CRecord r(io, value);
  auto& states = r.Field("states");
  auto count = io.Count(io.Reading() ? 0 : AsTuple(states).size());
  r.Number("defaultState");
  io.Array(
      std::get< Tuple >(std::get< Tuple >(value.mData)[0].mData)[1],
      [&](Value& sv) {
        CRecord state(io, sv, "PASState");
        state.Number("state");
        auto& pv = state.Field("parameters");
        auto pc = io.Count(io.Reading() ? 0 : AsTuple(pv).size());
        // Read both counts before their arrays. Access the parameter field again
        // after adding animations because appending a record field may reallocate.
        auto& av = state.Field("animations");
        auto ac = io.Count(io.Reading() ? 0 : AsTuple(av).size());
        auto& fields = std::get< Tuple >(sv.mData);
        std::vector< u32 > kinds;
        auto param = [&](u32 kind, Value& v) {
          if (kind == 2)
            io.Real(v);
          else if (kind == 0 && io.Reading())
            v = MakeValue(std::bit_cast< s32 >(io.Word(4)));
          else if (kind == 0) {
            auto n = AsInteger(v);
            Require(n >= INT32_MIN && n <= INT32_MAX, "signed parameter out of range");
            io.Word(4, static_cast< u32 >(n));
          } else
            io.Number(v, kind == 3 ? 1 : 4);
        };
        io.Array(
            std::get< Tuple >(fields[1].mData)[1],
            [&](Value& x) {
              CRecord p(io, x, "PASParameter");
              auto kind = p.Number("type");
              Require(kind <= 4, "unknown PAS parameter type");
              kinds.push_back(kind);
              p.Number("weightFunction");
              p.Real("weight");
              param(kind, p.Field("min"));
              param(kind, p.Field("max"));
              p.End();
            },
            pc);
        io.Array(
            std::get< Tuple >(fields[2].mData)[1],
            [&](Value& x) {
              std::string schema = "PASAnimation";
              for (auto k : kinds)
                schema += char(48 + k);
              CRecord a(io, x, schema);
              a.Number("id");
              size_t i = 0;
              io.Array(a.Field("values"), [&](Value& f) { param(kinds[i++], f); }, pc);
              a.End();
            },
            ac);
        state.End();
      },
      count);
  r.End();
  io.Complete("PASDatabase", start, value);
}
void Character(CFields& io, Value& value) {
  CRecord r(io, value, "Character");
  r.Number("id");
  auto version = r.Number("version", 2);
  Require(version >= 1 && version <= 6, "unsupported Prime character revision");
  r.String("name");
  r.Ref("model", "CMDL");
  r.Ref("skin", "CSKR");
  r.Ref("skeleton", "CINF");
  r.Array("animationNames", [&](Value& v) {
    CRecord a(io, v, "AnimationName");
    a.Number("id");
    a.String("qualifier");
    a.String("name");
    a.End();
  });
  Pas(io, r.Field("pas"));
  auto refs = [&](const std::string& field, const std::string& type) {
    r.Array(field, [&](Value& v) { io.Ref(v, type); });
  };
  refs("particles", "PART");
  refs("swooshes", "SWHC");
  if (version >= 6)
    r.Number("particleFlags");
  refs("electric", "ELSC");
  r.Number("unknown1");
  if (version >= 2) {
    r.Array("bounds", [&](Value& v) {
      CRecord b(io, v, "AnimationBounds");
      b.String("name");
      io.Array(b.Field("aabb"), [&](Value& f) { io.Real(f); }, 6);
      b.End();
    });
    r.Array("effects", [&](Value& v) {
      CRecord e(io, v, "Effect");
      e.String("name");
      e.Array("components", [&](Value& x) {
        CRecord c(io, x, "EffectComponent");
        c.String("name");
        auto& t = c.Field("type");
        io.String(t, 4);
        std::string type = AsString(t);
        c.Ref("particle", type);
        c.String("bone");
        c.Real("scale");
        c.Number("parentMode");
        c.Number("flags");
        c.End();
      });
      e.End();
    });
  }
  if (version >= 4) {
    r.Ref("frozenModel", "CMDL");
    r.Ref("frozenSkin", "CSKR");
  }
  if (version >= 5)
    r.Array("animationIds", [&](Value& n) { io.Number(n); });
  r.End();
}
void Set(CFields& io, Value& value) {
  CRecord r(io, value, "AnimationSet");
  auto count = r.Number("tableCount", 2);
  Require(count >= 1 && count <= 4, "unsupported Prime animation set table count");
  r.Array("animations", [&](Value& v) {
    CRecord a(io, v, "NamedAnimation");
    a.String("name");
    Anim(io, a.Field("meta"));
    a.End();
  });
  r.Array("transitions", [&](Value& v) {
    CRecord t(io, v, "Transition");
    t.Number("unknown");
    t.Number("from");
    t.Number("to");
    Transition(io, t.Field("transition"));
    t.End();
  });
  Transition(io, r.Field("defaultTransition"));
  if (count >= 2) {
    r.Array("additive", [&](Value& v) {
      CRecord a(io, v, "AdditiveAnimation");
      a.Number("id");
      a.Real("fadeIn");
      a.Real("fadeOut");
      a.End();
    });
    r.Real("defaultFadeIn");
    r.Real("defaultFadeOut");
  }
  if (count >= 3)
    r.Array("halfTransitions", [&](Value& v) {
      CRecord h(io, v, "HalfTransition");
      h.Number("id");
      Transition(io, h.Field("transition"));
      h.End();
    });
  if (count >= 4)
    r.Array("resources", [&](Value& v) {
      CRecord p(io, v, "AnimationEventPair");
      p.Ref("animation", "ANIM");
      p.Ref("event", "EVNT");
      p.End();
    });
  r.End();
}

void Bone(CFields& io, Value& v) {
  CRecord b(io, v);
  b.Number("id");
  b.Number("parent");
  io.Array(b.Field("position"), [&](Value& f) { io.Real(f); }, 3);
  b.Array("linkedBones", [&](Value& n) { io.Number(n); });
  b.End();
}
void VertexGroup(CFields& io, Value& v, bool named) {
  CRecord g(io, v);
  g.Array("weights", [&](Value& x) {
    CRecord w(io, x);
    if (named)
      w.String("bone");
    else
      w.Number("bone");
    w.Real("weight");
    w.End();
  });
  g.Number("vertexCount");
  g.End();
}
void SkinFooter(CFields& io, Value& v) {
  CRecord r(io, v);
  for (const auto* field : {"first", "second"}) {
    CRecord part(io, r.Field(field));
    auto n = part.Number("count");
    if (n == UINT32_MAX)
      part.Number("value");
    else
      io.Array(
          part.Field("entries"), [&](Value& x) { io.Array(x, [&](Value& f) { io.Number(f); }, 3); },
          n);
    part.End();
  }
  r.End();
}

void Events(CFields& io, Value& v) {
  CRecord events(io, v);
  auto version = events.Number("version");
  Require(version == 1 || version == 2, "unsupported Prime event revision");
  auto base = [&](CRecord& r) {
    r.Number("revision", 2);
    r.String("name");
    r.Number("type", 2);
    r.Real("time");
    r.Number("timeMode");
    r.Number("index");
    r.Number("unique", 1);
    r.Real("weight");
    r.Number("characterIndex");
    r.Number("flags");
  };
  events.Array("boolEvents", [&](Value& v) {
    CRecord r(io, v);
    base(r);
    r.Number("value", 1);
    r.End();
  });
  events.Array("intEvents", [&](Value& v) {
    CRecord r(io, v);
    base(r);
    r.Number("value");
    r.String("locator");
    r.End();
  });
  events.Array("particleEvents", [&](Value& v) {
    CRecord r(io, v);
    base(r);
    r.Number("duration");
    auto& t = r.Field("typeTag");
    io.String(t, 4);
    std::string type = AsString(t);
    r.Ref("particle", type);
    r.String("bone");
    r.Real("scale");
    r.Number("transform");
    r.End();
  });
  if (version == 2)
    events.Array("soundEvents", [&](Value& v) {
      CRecord r(io, v);
      base(r);
      r.Number("soundId");
      r.Real("falloff");
      r.Real("maxDistance");
      r.End();
    });
  events.End();
}
void Transfer(CFields& io, Document& doc, Asset kind, bool namedSkin = false) {
  auto [_, code, type, name] = FormatOf(kind);
  bool ancs = kind == Asset::Ancs;
  bool extraSection = kind != Asset::Events && kind != Asset::Group;
  std::string extra = ancs                      ? "animation_set"
                      : kind == Asset::Skeleton ? "bone_directory"
                                                : "footer";
  if (io.Reading()) {
    doc.mTypeName = type;
    auto& sec = doc.mSections.emplace_back();
    sec.mName = name;
    if (extraSection)
      doc.mSections.emplace_back().mName = extra;
  }
  Require(doc.mTypeName == type && doc.mIncludes.empty() && doc.mUserData.empty() &&
              doc.mSections.size() == (extraSection ? 2 : 1),
          "invalid standalone Prime document");
  auto& sec = doc.mSections[0];
  Value armature;
  if (namedSkin && !io.Reading()) {
    auto prop = std::ranges::find(sec.mProperties, "armature", &Document::PropertyStatement::mName);
    Require(prop != sec.mProperties.end(), "missing CSKR armature");
    armature = prop->mValue;
    sec.mProperties.erase(prop);
  }
  std::erase_if(sec.mProperties, [](const auto& p) { return p.mName == "nativeAlignment"; });
  Require(sec.mName == name && sec.mProperties.size() <= 1, "invalid Prime section");
  if (!sec.mProperties.empty())
    Require(sec.mProperties.front().mName == "resourceIdentity" ||
                sec.mProperties.front().mName == "assetID",
            "invalid identity field");
  io.Identity(sec, !sec.mProperties.empty());
  if (namedSkin) {
    Require(io.Reading() || std::holds_alternative< std::nullptr_t >(armature.mData) ||
                std::holds_alternative< std::string >(armature.mData),
            "invalid CSKR armature reference");
    const auto linked = io.Word(1, std::holds_alternative< std::string >(armature.mData));
    Require(linked <= 1, "invalid CSKR armature discriminator");
    if (linked)
      io.String(armature);
    sec.mProperties.push_back({"armature", armature, {}});
  }
  if (ancs)
    Require(io.Word(2, 1) == 1, "unsupported ANCS version");
  auto charStart = io.InputTail();
  if (ancs)
    Require(io.Word(2, 1) == 1, "unsupported character set version");
  auto count = kind == Asset::Events ? 1 : io.Count(sec.mRows.size());
  if (!io.Reading())
    Require(count == sec.mRows.size(), "incorrect Prime record count");
  if (io.Reading())
    Require(count <= io.Remaining(), "impossible row count");
  for (u32 i = 0; i < count; ++i) {
    if (io.Reading())
      AddRow(sec, {Value{}});
    auto& row = sec.mRows[i].mFields;
    Require(row.size() == 1, "invalid Prime row");
    if (kind == Asset::Events)
      Events(io, row[0]);
    else if (ancs)
      Character(io, row[0]);
    else if (kind == Asset::Skeleton)
      Bone(io, row[0]);
    else if (kind == Asset::Skin)
      VertexGroup(io, row[0], namedSkin);
    else {
      Value typeField;
      if (!io.Reading())
        typeField = MakeValue(ReadReference(row[0]).type.toString());
      io.String(typeField, 4);
      io.Ref(row[0], AsString(typeField), true);
      Require(!std::holds_alternative< std::nullptr_t >(row[0].mData), "null DGRP member");
    }
  }
  if (ancs && io.part) {
    Tuple rows;
    for (auto& row : sec.mRows)
      rows.push_back(std::move(row.mFields[0]));
    Value characters(std::move(rows));
    io.Complete("CharacterSet", charStart, characters);
    sec.mRows.clear();
    AddRow(sec, {std::move(characters)});
  }
  if (extraSection) {
    auto& set = doc.mSections[1];
    if (io.Reading())
      AddRow(set, {Value{}});
    Require(set.mName == extra && set.mProperties.empty() && set.mRows.size() == 1 &&
                set.mRows[0].mFields.size() == 1,
            "invalid animation set");
    auto& fields = set.mRows[0].mFields[0];
    if (ancs)
      Set(io, fields);
    else if (kind == Asset::Skin)
      SkinFooter(io, fields);
    else {
      CRecord dir(io, fields);
      dir.Array("buildOrder", [&](Value& id) { io.Number(id); });
      dir.Array("names", [&](Value& v) {
        CRecord b(io, v);
        b.String("name");
        b.Number("bone");
        b.End();
      });
      dir.End();
    }
  }
  for (auto& s : doc.mSections)
    Require(s.mCounts.empty() ||
                (s.mCounts.size() == 1 && s.mCounts[0].mValue == s64(s.mRows.size())),
            "invalid row count");
  io.FinishPayload();
  if (io.Reading())
    Require(io.Remaining() == 0, "unexpected trailing data");
}

// RPRT stores editable named fields and their scalar types in the selected CHIRB endian.
void PartValue(CFields& io, Value& v, unsigned depth = 0) {
  Require(depth < 256, "ANCS component nesting limit");
  u32 tag = 0;
  if (!io.Reading()) {
    if (std::holds_alternative< bool >(v.mData))
      tag = 1;
    else if (std::holds_alternative< s64 >(v.mData))
      tag = 2;
    else if (std::holds_alternative< double >(v.mData))
      tag = 3;
    else if (std::holds_alternative< std::string >(v.mData))
      tag = 4;
    else if (std::holds_alternative< Tuple >(v.mData))
      tag = 5;
    else
      Require(std::holds_alternative< std::nullptr_t >(v.mData), "unsupported component field");
  }
  tag = io.Word(1, tag);
  switch (tag) {
  case 0:
    v = Value();
    break;
  case 1: {
    auto b = io.Word(1, !io.Reading() && AsBool(v));
    Require(b < 2, "invalid boolean");
    v = MakeValue(bool(b));
    break;
  }
  case 2:
  case 3: {
    u64 bits = 0;
    if (!io.Reading())
      bits = tag == 2 ? std::bit_cast< u64 >(AsInteger(v))
                      : std::bit_cast< u64 >(std::get< double >(v.mData));
    u32 hi = io.Word(4, bits >> 32), lo = io.Word(4, u32(bits));
    bits = (u64(hi) << 32) | lo;
    v = tag == 2 ? MakeValue(std::bit_cast< s64 >(bits)) : MakeValue(std::bit_cast< double >(bits));
    break;
  }
  case 4:
    io.String(v);
    return;
  case 5:
    io.Array(v, [&](Value& child) { PartValue(io, child, depth + 1); });
    return;
  default:
    throw std::runtime_error("unknown component field type");
  }
}

void PartTransfer(CFields& io, Document& doc) {
  if (io.Reading()) {
    doc.mTypeName = "retro_ancs_part";
    doc.mSections.emplace_back().mName = "component";
    AddRow(doc.mSections[0], {Value(), Value()});
  }
  Require(doc.mTypeName == "retro_ancs_part" && doc.mIncludes.empty() && doc.mUserData.empty() &&
              doc.mSections.size() == 1,
          "invalid ANCS component");
  auto& sec = doc.mSections.front();
  Require(sec.mName == "component" && sec.mProperties.empty() && sec.mRows.size() == 1 &&
              sec.mRows.front().mFields.size() == 2,
          "invalid component row");
  auto& f = sec.mRows.front().mFields;
  io.String(f[0]);
  if (!io.Reading())
    NormalizePartLinks(f[1]);
  PartValue(io, f[1]);
  if (io.Reading())
    NormalizePartLinks(f[1]);
}
bool HasSetRefs(const Document& doc) {
  return doc.mSections.size() == 2 && doc.mSections[0].mRows.size() == 1 &&
         doc.mSections[0].mRows[0].mFields.size() == 1 &&
         IsPartReference(doc.mSections[0].mRows[0].mFields[0], "CharacterSet");
}
void SetRefsTransfer(CFields& io, Document& doc) {
  if (io.Reading())
    doc.mTypeName = "retro_ancs";
  else
    Require(doc.mIncludes.empty() && doc.mUserData.empty() && doc.mSections.size() == 2,
            "invalid ANCS root");
  for (unsigned i = 0; i < 2; ++i) {
    const std::string name = i ? "animation_set" : "character_set",
                      kind = i ? "AnimationSet" : "CharacterSet";
    auto& s = io.Reading() ? doc.mSections.emplace_back() : doc.mSections[i];
    if (io.Reading()) {
      s.mName = name;
      AddRow(s, {Value()});
    }
    Require(s.mName == name && s.mRows.size() == 1 && s.mRows[0].mFields.size() == 1,
            "invalid ANCS set");
    if (!i) {
      std::erase_if(s.mProperties, [](const auto& p) { return p.mName == "nativeAlignment"; });
      Require(s.mProperties.empty() || (s.mProperties.size() == 1 &&
                                        (s.mProperties.front().mName == "resourceIdentity" ||
                                         s.mProperties.front().mName == "assetID")),
              "invalid ANCS properties");
      io.Identity(s, !s.mProperties.empty());
      io.FinishPayload();
    } else
      Require(s.mProperties.empty(), "invalid animation set properties");
    auto& v = s.mRows[0].mFields[0];
    Value path;
    if (!io.Reading()) {
      Require(IsPartReference(v, kind), "invalid ANCS set reference");
      path = v;
    }
    io.String(path);
    if (io.Reading())
      v = path;
  }
}

template < Asset Kind >
class CPrimeSection final : public binary::ChirpBinarySection {
public:
  using ChirpBinarySection::ChirpBinarySection;
  Document document;
  s64 SeekToChunk(binary::SectionReader&, u8, u32) override { return -1; }
  bool Import(binary::SectionReader& in) override {
    constexpr unsigned latest =
        Kind == Asset::Ancs
            ? 3
            : (Kind == Asset::Group || Kind == Asset::Events || Kind == Asset::Skin ? 2 : 1);
    if (m_versionMajor || !m_versionMinor || m_versionMinor > latest || m_size < 16 ||
        m_elementCount != 1)
      return false;
    std::vector< u8 > bytes(m_size - 16);
    if (in.readUBytesToBuf(bytes.data(), bytes.size()) != bytes.size())
      return false;
    CFields io(std::span< const u8 >(bytes), in.endian() == athena::Endian::Little, true);
    if constexpr (Kind == Asset::Part)
      PartTransfer(io, document);
    else if (Kind == Asset::Ancs && m_versionMinor == 2)
      SetRefsTransfer(io, document);
    else
      Transfer(io, document, Kind, Kind == Asset::Skin && m_versionMinor == 2);
    Require(!io.Remaining(), "unexpected trailing section data");
    return true;
  }
  bool Export(binary::SectionWriter& out) override {
    std::vector< u8 > bytes;
    CFields io(bytes, out.endian() == athena::Endian::Little, true);
    bool namedSkin = Kind == Asset::Skin &&
                     std::ranges::any_of(document.mSections.at(0).mProperties,
                                         [](const auto& p) { return p.mName == "armature"; });
    bool refs = Kind == Asset::Ancs && HasSetRefs(document);
    if constexpr (Kind == Asset::Part)
      PartTransfer(io, document);
    else if (refs)
      SetRefsTransfer(io, document);
    else
      Transfer(io, document, Kind, namedSkin);
    Require(bytes.size() <= UINT32_MAX - 16, "Prime section too large");
    out.writeFourCC(FormatOf(Kind).code);
    out.writeUint16(0);
    out.writeUint16(Kind == Asset::Ancs
                        ? (refs ? 2 : 3)
                        : (Kind == Asset::Group || Kind == Asset::Events || namedSkin ? 2 : 1));
    out.writeUint32(bytes.size() + 16);
    out.writeUint32(1);
    out.writeUBytes(bytes.data(), bytes.size());
    return true;
  }
};

template < Asset Kind >
void Register() {
  using T = CPrimeSection< Kind >;
  Require(
      binary::ChirpBinarySectionManager::Instance().RegisterSection(
          FormatOf(Kind).code,
          [](u32 s, u32 n, u16 a, u16 b) { return std::make_unique< T >(s, n, a, b); },
          [](u64 o, u32 s, u32 n, u16 a, u16 b) { return std::make_unique< T >(o, s, n, a, b); }),
      "Prime section registration failed");
}
Document DecodeNative(std::span< const u8 > bytes, const RefResolver& resolve, Asset kind,
                      const PartCallback& part) {
  CFields io(bytes, false, false, resolve);
  io.part = part;
  Document doc;
  Transfer(io, doc, kind);
  return doc;
}
std::vector< u8 > EncodeNative(Document doc, Asset kind,
                               const std::function< void(const Value&) >& visit) {
  std::vector< u8 > bytes;
  CFields io(bytes, false, false, visit);
  Transfer(io, doc, kind);
  return bytes;
}
} // namespace
bool EmptyAncsComponent(std::string_view kind, const Value& v) {
  const auto& fields = AsTuple(v);
  if (fields.empty())
    return true;
  if (kind == "PASDatabase")
    return AsTuple(AsTuple(fields[0])[1]).empty() && AsInteger(AsTuple(fields[1])[1]) == UINT32_MAX;
  if (kind != "AnimationSet")
    return false;
  for (const auto& field : fields) {
    const auto& pair = AsTuple(field);
    const auto& name = AsString(pair[0]);
    auto& value = pair[1];
    if (name == "tableCount")
      continue;
    if (name == "defaultTransition") {
      if (AsInteger(AsTuple(AsTuple(value)[0])[1]) != 3)
        return false;
    } else if (name == "defaultFadeIn" || name == "defaultFadeOut") {
      if (AsFloat(value) != 0)
        return false;
    } else if (!AsTuple(value).empty())
      return false;
  }
  return true;
}

void TrimPrimeStoragePadding(const SObjectTag& tag, std::vector< u8 >& bytes) {
  if (bytes.empty() || bytes.size() % 32 ||
      (tag.type != "CINF" && tag.type != "CSKR" && tag.type != "EVNT" && tag.type != "DGRP" &&
       tag.type != "ANCS"))
    return;
  auto type = "retro_" + tag.type.toString();
  std::ranges::transform(type, type.begin(), [](unsigned char c) { return char(std::tolower(c)); });
  CFields in(bytes, false, false,
             [](const SObjectTag& t) { return DescribePrimeReference(t, nullptr); });
  Document doc;
  Transfer(in, doc, GetKind(type));
  bytes.resize(in.nativeSize);
}
bool EmptyPrimeResource(const SObjectTag& tag, std::span< const u8 > bytes) {
  if (bytes.empty())
    return true;
  // Minimum empty records contain counts, a revision and possibly alignment.
  // Limit the structural check to payloads that can describe an empty resource.
  if (bytes.size() > 96)
    return false;
  if (tag.type != "EVNT" && tag.type != "DGRP" && tag.type != "CINF" && tag.type != "CSKR" &&
      tag.type != "ANCS")
    return false;
  auto type = "retro_" + tag.type.toString();
  std::ranges::transform(type, type.begin(), [](unsigned char c) { return char(std::tolower(c)); });
  auto doc = ReadPrimeAsset(
      type, bytes, [](const SObjectTag& child) { return DescribePrimeReference(child, nullptr); });
  auto& rows = doc.mSections.front().mRows;
  if (tag.type == "EVNT") {
    for (auto& field : AsTuple(rows.front().mFields.front())) {
      auto& pair = AsTuple(field);
      if (AsString(pair[0]) != "version" && !AsTuple(pair[1]).empty())
        return false;
    }
    return true;
  }
  if (!rows.empty())
    return false;
  if (tag.type == "DGRP")
    return true;
  auto& footer = doc.mSections[1].mRows.front().mFields.front();
  if (tag.type == "ANCS")
    return EmptyAncsComponent("AnimationSet", footer);
  for (auto& field : AsTuple(footer)) {
    auto& v = AsTuple(field)[1];
    if (tag.type == "CINF") {
      if (!AsTuple(v).empty())
        return false;
    } else {
      auto& descriptor = AsTuple(v);
      auto count = AsInteger(AsTuple(descriptor[0])[1]);
      if (count != 0 && !(count == UINT32_MAX && AsInteger(AsTuple(descriptor[1])[1]) == 0))
        return false;
    }
  }
  return true;
}
bool IsPrimeDocument(std::string_view type) {
  return type == "retro_cmdl" ||
         std::ranges::any_of(formats, [&](const auto& f) { return f.type == type; });
}
Document ReadPrimeAsset(std::string_view type, std::span< const u8 > bytes,
                        const RefResolver& resolve, const PartCallback& part) {
  if (type == "retro_cmdl")
    return ReadPrimeCmdl(bytes, resolve);
  return DecodeNative(bytes, resolve, GetKind(type), part);
}
std::vector< u8 > CookPrimeAsset(const Document& doc,
                                 const std::function< void(const Value&) >& visit) {
  if (doc.mTypeName == "retro_cmdl")
    return CookPrimeCmdl(doc, visit);
  if (doc.mTypeName == "retro_dgrp") {
    auto typed = doc;
    ConvertMixedLinks(typed, false);
    return EncodeNative(typed, Asset::Group, visit);
  }
  return EncodeNative(doc, GetKind(doc.mTypeName), visit);
}
void RegisterPrimeSections() {
  static const bool registered = []() {
    RegisterPrimeCmdlSection();
    Register< Asset::Ancs >();
    Register< Asset::Group >();
    Register< Asset::Skeleton >();
    Register< Asset::Skin >();
    Register< Asset::Events >();
    Register< Asset::Part >();
    return true;
  }();
  (void)registered;
}
binary::ChirpBinary EncodePrime(const Document& doc) {
  if (doc.mTypeName == "retro_cmdl")
    return EncodePrimeCmdl(doc);
  binary::ChirpBinary file;
  file.SetVersion(0, 1);
  auto add = [&]< Asset Kind >() {
    auto& stored = file.CreateSection< CPrimeSection< Kind > >(FormatOf(Kind).code)->document;
    stored = doc;
    if constexpr (Kind == Asset::Group)
      ConvertMixedLinks(stored, false);
  };
  switch (GetKind(doc.mTypeName)) {
  case Asset::Ancs:
    add.operator()< Asset::Ancs >();
    break;
  case Asset::Group:
    add.operator()< Asset::Group >();
    break;
  case Asset::Skeleton:
    add.operator()< Asset::Skeleton >();
    break;
  case Asset::Skin:
    add.operator()< Asset::Skin >();
    break;
  case Asset::Part:
    add.operator()< Asset::Part >();
    break;
  case Asset::Events:
    add.operator()< Asset::Events >();
    break;
  }
  return file;
}
Document DecodePrime(binary::ChirpBinary& file, const fs::path& root, std::string_view type) {
  if (type == "retro_cmdl")
    return DecodePrimeCmdl(file, root, type);
  auto read = [&]< Asset Kind >() {
    auto* section = file.FindSection< CPrimeSection< Kind > >(FormatOf(Kind).code);
    Require(section != nullptr, "missing Prime section");
    auto text = section->document;
    if constexpr (Kind == Asset::Group)
      ConvertMixedLinks(text, true);
    return text;
  };
  switch (GetKind(type)) {
  case Asset::Ancs:
    return read.operator()< Asset::Ancs >();
  case Asset::Group:
    return read.operator()< Asset::Group >();
  case Asset::Skeleton:
    return PrimeArmature(read.operator()< Asset::Skeleton >());
  case Asset::Skin: {
    auto doc = read.operator()< Asset::Skin >();
    if (std::ranges::none_of(doc.mSections[0].mProperties,
                             [](const auto& p) { return p.mName == "armature"; }))
      NameSkinBones(doc, nullptr, {});
    return doc;
  }
  case Asset::Part:
    return read.operator()< Asset::Part >();
  case Asset::Events:
    return read.operator()< Asset::Events >();
  }
  throw std::logic_error("unregistered Prime format");
}
} // namespace retro
