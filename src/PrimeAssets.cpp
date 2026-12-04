#include "PrimeProject.hpp"
#include "libchirp/ChirpBinarySectionManager.hpp"

#include <bit>
#include <cmath>

namespace retro {
namespace {
enum class Asset { Ancs, Group, Skeleton, Skin, Events };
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
                              {Asset::Events, "REVT", "retro_evnt", "events"}};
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
  void Ref(Value& v, const std::string& type) {
    if (!m_interchange && Reading()) {
      auto id = Word(4);
      if (id == 0xffffffffu) {
        v = Value();
        return;
      }
      if (id == 0) {
        v = MakeValue(0);
        return;
      }
      SObjectTag tag{chirp::FourCC(type.c_str()), id};
      v = WriteReference(tag, m_resolve(tag));
      return;
    }
    bool zero = !Reading() && std::holds_alternative< s64 >(v.mData) && AsInteger(v) == 0;
    if (zero) {
      if (m_interchange)
        Word(1, 3);
      else
        Word(4, 0);
      return;
    }
    if (!m_interchange) {
      if (std::holds_alternative< std::nullptr_t >(v.mData)) {
        Word(4, 0xffffffffu);
        return;
      }
      auto tag = ReadReference(v);
      Require(tag.type.toString() == type, "unexpected resource type");
      if (m_visit)
        m_visit(v);
      Word(4, tag.id);
      return;
    }
    if (Reading()) {
      auto kind = Word(1);
      if (!kind) {
        v = Value();
        return;
      }
      if (kind == 3) {
        v = MakeValue(0);
        return;
      }
      Require(kind == 1 || kind == 2, "invalid child identity kind");
      Value identity, path;
      if (kind == 1)
        Number(identity);
      else
        String(identity);
      String(path);
      v = MakeTuple(type, identity, path);
      ReadReference(v);
    } else {
      if (std::holds_alternative< std::nullptr_t >(v.mData)) {
        Word(1, 0);
        return;
      }
      auto tag = ReadReference(v);
      Require(tag.type.toString() == type, "unexpected resource type");
      auto& a = std::get< Tuple >(v.mData);
      bool known = std::holds_alternative< std::string >(a[1].mData);
      Word(1, known ? 2 : 1);
      if (known)
        String(a[1]);
      else
        Number(a[1]);
      String(a[2]);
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
        section.mProperties.push_back({"resourceIdentity", std::move(value), {}});
      }
    } else if (present) {
      auto& v = section.mProperties[1].mValue;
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
  void Padding(Value& v) {
    if (m_interchange) {
      Number(v, 1);
      Require(AsInteger(v) == 1 || AsInteger(v) == 32, "invalid alignment");
      return;
    }
    if (Reading()) {
      auto n = Remaining();
      Require(!n || (n < 32 && m_input.size() % 32 == 0), "unexpected trailing native data");
      for (size_t i = 0; i < n; ++i)
        Require(Word(1) == 255, "invalid native padding");
      v = MakeValue(n ? 32 : 1);
    } else {
      auto align = AsInteger(v);
      Require(align == 1 || align == 32, "invalid native alignment");
      if (align == 32)
        while (m_output->size() % 32)
          Word(1, 255);
    }
  }
};

class CRecord {
  CFields& m_io;
  Tuple& m_members;
  size_t m_next = 0;

public:
  CRecord(CFields& io, Value& v)
  : m_io(io), m_members([&]() -> Tuple& {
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
    m_io.Array(Field(name), item);
  }
  void End() { Require(m_next == m_members.size(), "unexpected fields in Prime record"); }
};

void Anim(CFields& io, Value& value, unsigned depth = 0) {
  Require(depth < 96, "meta-animation nesting limit");
  CRecord r(io, value);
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
      CRecord c(io, v);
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
  CRecord r(io, value);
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
        CRecord state(io, sv);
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
              CRecord p(io, x);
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
              CRecord a(io, x);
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
}
void Character(CFields& io, Value& value) {
  CRecord r(io, value);
  r.Number("id");
  auto version = r.Number("version", 2);
  Require(version >= 1 && version <= 6, "unsupported Prime character revision");
  r.String("name");
  r.Ref("model", "CMDL");
  r.Ref("skin", "CSKR");
  r.Ref("skeleton", "CINF");
  r.Array("animationNames", [&](Value& v) {
    CRecord a(io, v);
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
      CRecord b(io, v);
      b.String("name");
      io.Array(b.Field("aabb"), [&](Value& f) { io.Real(f); }, 6);
      b.End();
    });
    r.Array("effects", [&](Value& v) {
      CRecord e(io, v);
      e.String("name");
      e.Array("components", [&](Value& x) {
        CRecord c(io, x);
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
  CRecord r(io, value);
  auto count = r.Number("tableCount", 2);
  Require(count >= 1 && count <= 4, "unsupported Prime animation set table count");
  r.Array("animations", [&](Value& v) {
    CRecord a(io, v);
    a.String("name");
    Anim(io, a.Field("meta"));
    a.End();
  });
  r.Array("transitions", [&](Value& v) {
    CRecord t(io, v);
    t.Number("unknown");
    t.Number("from");
    t.Number("to");
    Transition(io, t.Field("transition"));
    t.End();
  });
  Transition(io, r.Field("defaultTransition"));
  if (count >= 2) {
    r.Array("additive", [&](Value& v) {
      CRecord a(io, v);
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
      CRecord h(io, v);
      h.Number("id");
      Transition(io, h.Field("transition"));
      h.End();
    });
  if (count >= 4)
    r.Array("resources", [&](Value& v) {
      CRecord p(io, v);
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
void VertexGroup(CFields& io, Value& v) {
  CRecord g(io, v);
  g.Array("weights", [&](Value& x) {
    CRecord w(io, x);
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
void Transfer(CFields& io, Document& doc, Asset kind) {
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
    sec.mProperties.push_back({"nativeAlignment", Value{}, {}});
    if (extraSection)
      doc.mSections.emplace_back().mName = extra;
  }
  Require(doc.mTypeName == type && doc.mIncludes.empty() && doc.mUserData.empty() &&
              doc.mSections.size() == (extraSection ? 2 : 1),
          "invalid standalone Prime document");
  auto& sec = doc.mSections[0];
  Require(sec.mName == name && !sec.mProperties.empty() && sec.mProperties.size() <= 2 &&
              sec.mProperties[0].mName == "nativeAlignment",
          "invalid Prime section");
  bool hasIdentity = sec.mProperties.size() == 2;
  if (hasIdentity)
    Require(sec.mProperties.back().mName == "resourceIdentity", "invalid identity field");
  io.Identity(sec, hasIdentity);
  if (ancs)
    Require(io.Word(2, 1) == 1 && io.Word(2, 1) == 1, "unsupported ANCS version");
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
      VertexGroup(io, row[0]);
    else {
      Value typeField;
      if (!io.Reading())
        typeField = MakeValue(ReadReference(row[0]).type.toString());
      io.String(typeField, 4);
      io.Ref(row[0], AsString(typeField));
      Require(!std::holds_alternative< std::nullptr_t >(row[0].mData), "null DGRP member");
    }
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
  io.Padding(sec.mProperties[0].mValue);
  if (io.Reading())
    Require(io.Remaining() == 0, "unexpected trailing data");
}

template < Asset Kind >
class CPrimeSection final : public binary::ChirpBinarySection {
public:
  using ChirpBinarySection::ChirpBinarySection;
  Document document;
  s64 SeekToChunk(binary::SectionReader&, u8, u32) override { return -1; }
  bool Import(binary::SectionReader& in) override {
    if (m_versionMajor || m_versionMinor != 1 || m_elementCount != 1)
      return false;
    std::vector< u8 > bytes(m_size - 16);
    if (in.readUBytesToBuf(bytes.data(), bytes.size()) != bytes.size())
      return false;
    CFields io(std::span< const u8 >(bytes), in.endian() == athena::Endian::Little, true);
    Transfer(io, document, Kind);
    return true;
  }
  bool Export(binary::SectionWriter& out) override {
    std::vector< u8 > bytes;
    CFields io(bytes, out.endian() == athena::Endian::Little, true);
    Transfer(io, document, Kind);
    Require(bytes.size() <= UINT32_MAX - 16, "Prime section too large");
    out.writeFourCC(FormatOf(Kind).code);
    out.writeUint16(0);
    out.writeUint16(1);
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
Document DecodeNative(std::span< const u8 > bytes, const RefResolver& resolve, Asset kind) {
  CFields io(bytes, false, false, resolve);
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
bool IsPrimeDocument(std::string_view type) {
  return std::ranges::any_of(formats, [&](const auto& f) { return f.type == type; });
}
Document ReadPrimeAsset(std::string_view type, std::span< const u8 > bytes,
                        const RefResolver& resolve) {
  return DecodeNative(bytes, resolve, GetKind(type));
}
std::vector< u8 > CookPrimeAsset(const Document& doc,
                                 const std::function< void(const Value&) >& visit) {
  return EncodeNative(doc, GetKind(doc.mTypeName), visit);
}
void RegisterPrimeSections() {
  static const bool registered = []() {
    Register< Asset::Ancs >();
    Register< Asset::Group >();
    Register< Asset::Skeleton >();
    Register< Asset::Skin >();
    Register< Asset::Events >();
    return true;
  }();
  (void)registered;
}
binary::ChirpBinary EncodePrime(const Document& doc) {
  binary::ChirpBinary file;
  file.SetVersion(0, 1);
  auto add = [&]< Asset Kind >() {
    file.CreateSection< CPrimeSection< Kind > >(FormatOf(Kind).code)->document = doc;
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
  case Asset::Events:
    add.operator()< Asset::Events >();
    break;
  }
  return file;
}
Document DecodePrime(binary::ChirpBinary& file, const fs::path&, std::string_view type) {
  auto read = [&]< Asset Kind >() {
    auto* section = file.FindSection< CPrimeSection< Kind > >(FormatOf(Kind).code);
    Require(section != nullptr, "missing Prime section");
    return section->document;
  };
  switch (GetKind(type)) {
  case Asset::Ancs:
    return read.operator()< Asset::Ancs >();
  case Asset::Group:
    return read.operator()< Asset::Group >();
  case Asset::Skeleton:
    return read.operator()< Asset::Skeleton >();
  case Asset::Skin:
    return read.operator()< Asset::Skin >();
  case Asset::Events:
    return read.operator()< Asset::Events >();
  }
  throw std::logic_error("unregistered Prime format");
}
} // namespace retro
