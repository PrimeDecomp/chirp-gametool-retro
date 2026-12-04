#include "PrimeCmdl.hpp"
#include "libchirp/ChirpBinarySectionManager.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>

namespace retro {
namespace {
using Bytes = std::vector< u8 >;
using View = std::span< const u8 >;
using Visitor = std::function< void(const Value&) >;
using Sizes = std::array< size_t, 5 >;
constexpr std::array< std::string_view, 5 > arrayNames{"positions", "normals", "colors", "uvs",
                                                       "short_uvs"};

class Fields {
  View input;
  Bytes* output = nullptr;

public:
  size_t pos = 0;
  bool little, links;
  Fields(View in, bool le, bool refs) : input(in), little(le), links(refs) {}
  Fields(Bytes& out, bool le, bool refs) : output(&out), little(le), links(refs) {}
  bool read() const { return !output; }
  size_t left() const { return input.size() - pos; }
  View take(size_t n) {
    Require(n <= left(), "truncated CMDL field");
    auto v = input.subspan(pos, n);
    pos += n;
    return v;
  }
  void append(View b) {
    output->insert(output->end(), b.begin(), b.end());
    pos += b.size();
  }
  void pad(size_t n) {
    if (read()) {
      auto bytes = take(n);
      Require(std::ranges::all_of(bytes, [](u8 b) { return b == 0; }),
              "unexpected nonzero CMDL alignment");
    } else {
      output->insert(output->end(), n, 0);
      pos += n;
    }
  }
  void align() { pad((32 - pos % 32) % 32); }
  u32 word(unsigned width, u32 n = 0) {
    if (read()) {
      n = 0;
      auto b = take(width);
      for (unsigned i = 0; i < width; ++i)
        n |= u32(b[i]) << (8 * (little ? i : width - 1 - i));
    } else {
      for (unsigned i = 0; i < width; ++i)
        output->push_back(u8(n >> (8 * (little ? i : width - 1 - i))));
      pos += width;
    }
    return n;
  }
  u32 count(size_t n = 0, unsigned width = 4) {
    Require(n < (u64(1) << (width * 8)), "CMDL count exceeds native field");
    auto result = word(width, u32(n));
    if (read())
      Require(result <= left() + 1, "CMDL count exceeds input size");
    return result;
  }
  u32 number(Value& v, unsigned width = 4) {
    if (read()) {
      auto n = word(width);
      v = MakeValue(n);
      return n;
    }
    auto n = AsInteger(v);
    Require(n >= 0 && u64(n) < (u64(1) << (width * 8)), "CMDL unsigned field out of range");
    return word(width, u32(n));
  }
  void scalar(Value& v, char type) {
    if (type == 'f') {
      if (read()) {
        auto f = std::bit_cast< float >(word(4));
        Require(std::isfinite(f), "nonfinite CMDL float");
        v = MakeValue(f);
      } else {
        float f = AsFloat(v);
        Require(std::isfinite(f), "nonfinite CMDL float");
        word(4, std::bit_cast< u32 >(f));
      }
    } else if (type == 'u') {
      if (read())
        v = MakeValue(word(2));
      else {
        auto n = AsInteger(v);
        Require(n >= INT16_MIN && n <= UINT16_MAX, "CMDL packed UV out of range");
        // Early CHIRMs displayed signed integers for the same unsigned GX words.
        word(2, static_cast< u16 >(n));
      }
    } else if (type == 's') {
      if (read())
        v = MakeValue(std::bit_cast< s16 >(u16(word(2))));
      else {
        auto n = AsInteger(v);
        Require(n >= INT16_MIN && n <= INT16_MAX, "CMDL fixed-point field out of range");
        word(2, u16(n));
      }
    } else
      number(v, type == 'b' ? 1 : 4);
  }
  Tuple& tuple(Value& v, size_t n) {
    if (read())
      v = MakeValue(Tuple(n));
    auto& a = std::get< Tuple >(v.mData);
    Require(a.size() == n, "wrong number of CMDL record fields");
    return a;
  }
  template < class F >
  void list(Value& v, F f, unsigned width = 4) {
    auto n = count(read() ? 0 : AsTuple(v).size(), width);
    for (auto& x : tuple(v, n))
      f(x);
  }
  void vector(Value& v, unsigned n, char type) {
    for (auto& x : tuple(v, n))
      scalar(x, type);
  }
  void string(Value& v) {
    if (read()) {
      auto n = count();
      auto s = take(n);
      v = MakeValue(std::string(s.begin(), s.end()));
    } else {
      auto& s = AsString(v);
      count(s.size());
      append(View(reinterpret_cast< const u8* >(s.data()), s.size()));
    }
  }
};

struct Record {
  Fields& io;
  Tuple& fields;
  size_t index = 0;
  Record(Fields& i, Value& v)
  : io(i), fields([&]() -> Tuple& {
    if (i.read())
      v = MakeValue(Tuple{});
    return std::get< Tuple >(v.mData);
  }()) {}
  Value& field(const char* name) {
    if (io.read())
      fields.push_back(MakeTuple(std::string(name), Value{}));
    auto& pair = std::get< Tuple >(fields.at(index++).mData);
    Require(pair.size() == 2 && AsString(pair[0]) == name, "unexpected CMDL material field");
    return pair[1];
  }
  u32 number(const char* name, unsigned n = 4) { return io.number(field(name), n); }
  void finish() const { Require(index == fields.size(), "extra CMDL material fields"); }
};

void Material(Fields& io, Value& v) {
  Record r(io, v);
  auto flags = r.number("materialFlags");
  auto words = [&](const char* name) { io.list(r.field(name), [&](Value& x) { io.number(x); }); };
  words("textureIndices");
  r.number("vertexAttributeFlags");
  r.number("sortGroup");
  if (flags & 8)
    io.list(r.field("konstColors"), [&](Value& x) {
      if (io.read()) {
        auto rgba = io.word(4);
        x = MakeTuple(rgba >> 24, rgba >> 16 & 255, rgba >> 8 & 255, rgba & 255);
      } else {
        u32 rgba = 0;
        for (auto& c : io.tuple(x, 4)) {
          auto n = AsInteger(c);
          Require(n >= 0 && n < 256, "invalid konst color");
          rgba = rgba * 256 + u32(n);
        }
        io.word(4, rgba);
      }
    });
  r.number("blendDestination", 2);
  r.number("blendSource", 2);
  if (flags & 1024)
    r.number("indirectTextureSlot");
  words("channelFlags");
  auto& tev = r.field("tevStages");
  io.list(tev, [&](Value& stage) {
    auto& fields = io.tuple(stage, 11);
    for (size_t n = 0; n < 8; ++n)
      io.number(fields[n], n < 4 ? 4 : 1);
  });
  for (auto& stage : std::get< Tuple >(tev.mData)) {
    auto& fields = std::get< Tuple >(stage.mData);
    io.number(fields[8], 2);
    io.number(fields[9], 1);
    io.number(fields[10], 1);
  }
  words("texGenFlags");
  auto& animations = r.field("uvAnimations");
  Bytes out;
  u32 storedSize = 0;
  if (io.read())
    storedSize = io.word(4);
  Fields writer(out, io.little, io.links);
  auto& uv = io.read() ? io : writer;
  size_t start = uv.pos;
  uv.list(animations, [&](Value& entry) {
    auto& f = uv.tuple(entry, 2);
    auto mode = uv.number(f[0]);
    constexpr unsigned params[] = {0, 0, 4, 2, 4, 4, 0, 2, 9};
    Require(mode < std::size(params), "unknown CMDL UV animation mode");
    uv.vector(f[1], params[mode], 'f');
  });
  if (io.read())
    Require(uv.pos - start == storedSize, "invalid CMDL UV animation block size");
  else {
    io.word(4, out.size());
    io.append(out);
  }
  r.finish();
}

void Texture(Fields& io, Value& v, const RefResolver& resolve, const Visitor& visit) {
  if (io.links) {
    if (io.read()) {
      auto tag = io.word(1);
      if (tag == 1)
        io.string(v);
      else if (tag == 2)
        io.number(v);
      else {
        Require(tag == 0, "unknown RCMD texture reference");
        v = Value{};
      }
    } else if (std::holds_alternative< std::string >(v.mData)) {
      io.word(1, 1);
      io.string(v);
    } else if (std::holds_alternative< s64 >(v.mData)) {
      io.word(1, 2);
      io.number(v);
    } else {
      Require(std::holds_alternative< std::nullptr_t >(v.mData), "invalid RCMD texture reference");
      io.word(1, 0);
    }
  } else if (io.read()) {
    auto id = io.word(4);
    if (id == UINT32_MAX)
      v = Value{};
    else if (id == 0)
      v = MakeValue(0);
    else
      v = ChildPath(resolve({"TXTR", id}));
  } else if (std::holds_alternative< std::nullptr_t >(v.mData))
    io.word(4, UINT32_MAX);
  else if (std::holds_alternative< s64 >(v.mData) && AsInteger(v) == 0)
    io.word(4, 0);
  else {
    auto ref = ParseChildPath(v, "TXTR");
    io.word(4, PrimeAssetId(ref.identity));
    if (visit)
      visit(MakeTuple(std::string("TXTR"), v));
  }
}
void Materials(Fields& io, Tuple& row, const RefResolver& resolve, const Visitor& visit) {
  if (io.read())
    row.resize(2);
  Require(row.size() == 2, "invalid CMDL material set row");
  io.list(row[0], [&](Value& v) { Texture(io, v, resolve, visit); });
  auto count = io.count(io.read() ? 0 : AsTuple(row[1]).size());
  auto& materials = io.tuple(row[1], count);
  if (io.read()) {
    Require(count <= io.left() / 4, "truncated CMDL material offset table");
    std::vector< u32 > ends;
    for (u32 i = 0; i < count; ++i)
      ends.push_back(io.word(4));
    u32 previous = 0;
    for (u32 i = 0; i < count; ++i) {
      Require(previous <= ends[i], "invalid CMDL material offset");
      Fields mat(io.take(ends[i] - previous), io.little, io.links);
      Material(mat, materials[i]);
      Require(!mat.left(), "trailing CMDL material data");
      previous = ends[i];
    }
  } else {
    Bytes records;
    Fields out(records, io.little, io.links);
    for (auto& m : materials) {
      Material(out, m);
      io.word(4, records.size());
    }
    io.append(records);
  }
  io.align();
}
u32 MaterialWord(const Tuple& set, u32 material, const char* key) {
  auto& fields = AsTuple(AsTuple(set.at(1)).at(material));
  for (auto& f : fields) {
    auto& p = AsTuple(f);
    if (AsString(p.at(0)) == key)
      return AsInteger(p.at(1));
  }
  throw std::invalid_argument("missing CMDL material word");
}
struct Attribute {
  unsigned width, array;
};
std::vector< Attribute > Attributes(const Tuple& set, u32 material) {
  auto vat = MaterialWord(set, material, "vertexAttributeFlags");
  auto flags = MaterialWord(set, material, "materialFlags");
  std::vector< Attribute > attrs;
  // Optional direct matrix selectors precede the indexed geometry attributes.
  for (unsigned bit = 24; bit < 32; ++bit)
    if (vat & (1u << bit))
      attrs.push_back({1, 5});
  for (unsigned i = 0; i < 12; ++i) {
    auto mode = vat >> (2 * i) & 3;
    if (mode)
      attrs.push_back({mode == 3 ? 2U : 1U, i < 2                        ? i
                                            : i < 4                      ? 2U
                                            : i == 4 && (flags & 0x2000) ? 4U
                                                                         : 3U});
  }
  Require(!attrs.empty(), "missing CMDL vertex attributes");
  return attrs;
}
void Surface(Fields& io, Tuple& f, const Tuple& materials, Sizes& required) {
  if (io.read())
    f.resize(8);
  Require(f.size() == 8, "invalid CMDL surface row");
  io.vector(f[0], 3, 'f');
  auto material = io.number(f[1]);
  io.number(f[2], 2);
  const auto attrs = Attributes(materials, material);
  Bytes draws;
  Fields output(draws, io.little, io.links);
  // The GX display list begins after the aligned surface descriptor.
  auto primitive = [&](Fields& dl, Value& p, u32 opcode) {
    auto& fields = dl.tuple(p, 2);
    if (dl.read())
      fields[0] = MakeValue(opcode);
    else
      opcode = dl.number(fields[0], 1);
    Require((opcode & 0xf8) >= 0x80 && (opcode & 0xf8) <= 0xb8,
            "unsupported CMDL primitive opcode");
    dl.list(
        fields[1],
        [&](Value& point) {
          auto& vertex = dl.tuple(point, attrs.size());
          for (size_t i = 0; i < attrs.size(); ++i) {
            auto [width, array] = attrs[i];
            auto index = dl.number(vertex[i], width);
            if (array < required.size())
              required[array] = std::max(required[array], size_t(index) + 1);
          }
        },
        2);
  };
  if (!io.read()) {
    for (auto& p : std::get< Tuple >(f[7].mData))
      primitive(output, p, 0);
    output.align();
  }
  // The surface section gives the full extent. Prime's 16-bit display size
  // wraps on large surfaces, including Ridley's snow-bound mesh.
  auto displaySize = io.word(2, static_cast< u16 >(draws.size()));
  io.number(f[3]);
  io.number(f[4]);
  auto extraSize = io.word(4, io.read() ? 0 : AsTuple(f[6]).size() * 4);
  Require(extraSize == 0 || extraSize == 24, "unsupported CMDL surface bounds size");
  io.vector(f[5], 3, 'f');
  io.vector(f[6], extraSize / 4, 'f');
  io.align();
  if (io.read()) {
    Require(static_cast< u16 >(io.left()) == displaySize, "CMDL surface display size mismatch");
    Tuple primitives;
    while (io.left()) {
      auto opcode = io.word(1);
      if (!opcode) {
        Require(io.left() < 31, "excess CMDL display list padding");
        io.pad(io.left());
        break;
      }
      primitive(io, primitives.emplace_back(), opcode);
    }
    f[7] = MakeValue(std::move(primitives));
  } else
    io.append(draws);
}
void VertexArray(Fields& io, Value& v, unsigned index, u32 flags, size_t needed) {
  unsigned components = index < 2 ? 3 : index == 2 ? 4 : 2;
  char type = index == 4 ? 'u' : (index == 1 && (flags & 2)) ? 's' : index == 2 ? 'b' : 'f';
  unsigned width = type == 'f' ? 4 : type == 'b' ? 1 : 2;
  if (io.read()) {
    auto b = io.take(io.left());
    auto stride = components * width;
    size_t n = b.size() / stride;
    Require(n >= needed, "CMDL vertex attribute index exceeds its array");
    // Native arrays store a padded byte count. Keep unreferenced records carrying
    // values and omit at most one alignment gap after the final used record.
    while (n > needed && b.size() - (n - 1) * stride < 32 &&
           std::ranges::all_of(b.subspan((n - 1) * stride, stride), [](u8 c) { return c == 0; }))
      --n;
    Fields rows(b, io.little, io.links);
    for (auto& row : rows.tuple(v, n))
      rows.vector(row, components, type);
    rows.pad(rows.left());
  } else {
    auto& entries = std::get< Tuple >(v.mData);
    Require(entries.size() >= needed, "CMDL vertex array too short");
    for (auto& row : entries)
      io.vector(row, components, type);
    io.align();
  }
}
Section& SectionAt(Document& doc, size_t i, std::string_view name, bool read) {
  if (read)
    doc.mSections.at(i).mName = name;
  auto& sec = doc.mSections.at(i);
  Require(sec.mName == name, "missing or misordered CMDL section");
  return sec;
}
Tuple& SingleRow(Section& sec, bool read, size_t n) {
  if (read)
    AddRow(sec, Tuple(n));
  Require(sec.mRows.size() == 1 && sec.mRows[0].mFields.size() == n, "invalid CMDL section row");
  return sec.mRows[0].mFields;
}
void Identity(Fields& io, Section& header) {
  auto& props = header.mProperties;
  if (io.read()) {
    if (!io.links)
      return;
    auto tag = io.word(1);
    if (tag == 0)
      return;
    Require(tag == 1 || tag == 2, "invalid RCMD document identity");
    Value v;
    if (tag == 1)
      io.number(v);
    else {
      io.string(v);
      PrimeAssetId(AsString(v));
    }
    props.push_back({tag == 1 ? "assetID" : "resourceIdentity", std::move(v), {}});
  } else {
    Require(props.size() <= 1, "unexpected CMDL header properties");
    if (props.empty()) {
      if (io.links)
        io.word(1, 0);
      return;
    }
    auto& prop = props.front();
    if (prop.mName == "assetID") {
      auto n = AsInteger(prop.mValue);
      Require(n >= 0 && n <= UINT32_MAX, "invalid CMDL designated ID");
      if (io.links) {
        io.word(1, 1);
        io.number(prop.mValue);
      }
    } else {
      Require(prop.mName == "resourceIdentity", "unknown CMDL header property");
      PrimeAssetId(AsString(prop.mValue));
      if (io.links) {
        io.word(1, 2);
        io.string(prop.mValue);
      }
    }
  }
}
void Model(Fields& io, Document& doc, const RefResolver& resolve = {}, const Visitor& visit = {}) {
  if (io.read()) {
    doc.mTypeName = "retro_cmdl";
    doc.mSections.resize(2);
  }
  Require(doc.mTypeName == "retro_cmdl" && doc.mSections.size() >= 2, "invalid CMDL document");
  auto& header = SectionAt(doc, 0, "model_header", io.read());
  Identity(io, header);
  if (!io.links)
    Require(io.word(4, 0xdeadbabe) == 0xdeadbabe && io.word(4, 2) == 2,
            "expected Prime 1 CMDL revision 2");
  auto& h = SingleRow(header, io.read(), 3);
  auto flags = io.number(h[0]);
  io.vector(h[1], 3, 'f');
  io.vector(h[2], 3, 'f');
  unsigned arrays = flags & 4 ? 5 : 4;
  size_t sections = arrays + 3;
  if (io.read())
    doc.mSections.resize(sections);
  else
    Require(doc.mSections.size() == sections, "wrong number of CMDL sections");
  auto& mats = SectionAt(doc, 1, "material_sets", io.read());
  auto& surfaces = SectionAt(doc, sections - 1, "surfaces", io.read());
  size_t numSets = mats.mRows.size(), numSurfaces = surfaces.mRows.size();
  auto num = io.count(numSets + arrays + 1 + numSurfaces);
  numSets = io.count(numSets);
  Require(numSets && num >= numSets + arrays + 1, "invalid CMDL section count");
  numSurfaces = num - numSets - arrays - 1;
  if (io.read()) {
    Require(num <= io.left() / 4, "truncated CMDL section size table");
    mats.mRows.resize(numSets);
    surfaces.mRows.resize(numSurfaces);
  }
  std::vector< View > chunks;
  std::vector< Bytes > built(num);
  Sizes storedCounts{};
  if (io.links) {
    for (unsigned i = 0; i < arrays; ++i) {
      auto& sec = SectionAt(doc, 2 + i, arrayNames[i], io.read());
      storedCounts[i] = io.word(4, io.read() ? 0 : AsTuple(SingleRow(sec, false, 1)[0]).size());
    }
  }
  if (io.read()) {
    std::vector< u32 > lengths;
    for (unsigned i = 0; i < num; ++i)
      lengths.push_back(io.word(4));
    io.align();
    for (auto len : lengths) {
      Require(len % 32 == 0, "unaligned CMDL section");
      chunks.push_back(io.take(len));
    }
    Require(!io.left(), "trailing CMDL bytes");
  }
  auto chunk = [&](size_t i, auto fn) {
    if (io.read()) {
      Fields part(chunks.at(i), io.little, io.links);
      fn(part);
      Require(!part.left(), "unexpected CMDL section data");
    } else {
      Fields part(built.at(i), io.little, io.links);
      fn(part);
    }
  };
  for (size_t i = 0; i < numSets; ++i)
    chunk(i, [&](Fields& set) { Materials(set, mats.mRows[i].mFields, resolve, visit); });
  const auto tableIndex = numSets + arrays;
  Sizes needed{};
  for (size_t i = 0; i < numSurfaces; ++i)
    chunk(tableIndex + 1 + i, [&](Fields& surface) {
      Surface(surface, surfaces.mRows[i].mFields, mats.mRows.front().mFields, needed);
    });
  size_t total = 0;
  chunk(tableIndex, [&](Fields& table) {
    Require(table.word(4, numSurfaces) == numSurfaces, "wrong CMDL surface count");
    for (size_t i = 0; i < numSurfaces; ++i) {
      size_t idx = tableIndex + 1 + i;
      total += io.read() ? chunks[idx].size() : built[idx].size();
      Require(total <= UINT32_MAX && table.word(4, total) == total,
              "invalid CMDL surface end offset");
    }
    table.align();
  });
  for (unsigned i = 0; i < arrays; ++i) {
    auto& sec = SectionAt(doc, 2 + i, arrayNames[i], io.read());
    auto& values = SingleRow(sec, io.read(), 1).front();
    chunk(numSets + i, [&](Fields& arr) {
      if (io.links)
        Require(storedCounts[i] >= needed[i], "RCMD array count does not cover its vertices");
      VertexArray(arr, values, i, flags, io.links ? storedCounts[i] : needed[i]);
      if (io.links)
        Require(AsTuple(values).size() == storedCounts[i], "invalid RCMD array count");
    });
  }
  if (arrays == 4)
    Require(needed[4] == 0, "CMDL requires a missing packed UV array");
  if (!io.read()) {
    for (auto& part : built) {
      Require(part.size() <= UINT32_MAX, "CMDL section too large");
      io.word(4, part.size());
    }
    io.align();
    for (auto& part : built)
      io.append(part);
  }
}
class ModelSection final : public binary::ChirpBinarySection {
public:
  using ChirpBinarySection::ChirpBinarySection;
  Document doc;
  s64 SeekToChunk(binary::SectionReader&, u8, u32) override { return -1; }
  bool Import(binary::SectionReader& in) override {
    if (m_versionMajor || m_versionMinor != 1 || m_size < 16 || m_elementCount != 1)
      return false;
    Bytes bytes(m_size - 16);
    if (in.readUBytesToBuf(bytes.data(), bytes.size()) != bytes.size())
      return false;
    Fields io(View(bytes), in.endian() == athena::Endian::Little, true);
    Model(io, doc);
    return true;
  }
  bool Export(binary::SectionWriter& out) override {
    Bytes bytes;
    Fields io(bytes, out.endian() == athena::Endian::Little, true);
    Model(io, doc);
    Require(bytes.size() <= UINT32_MAX - 16, "RCMD section too large");
    out.writeFourCC(chirp::FourCC("RCMD"));
    out.writeUint16(0);
    out.writeUint16(1);
    out.writeUint32(bytes.size() + 16);
    out.writeUint32(1);
    out.writeUBytes(bytes.data(), bytes.size());
    return true;
  }
};
} // namespace

Document ReadPrimeCmdl(std::span< const u8 > bytes, const RefResolver& resolve) {
  Fields io(bytes, false, false);
  Document doc;
  Model(io, doc, resolve);
  return doc;
}
std::vector< u8 > CookPrimeCmdl(const Document& doc, const Visitor& visit) {
  Bytes bytes;
  Fields io(bytes, false, false);
  auto copy = doc;
  Model(io, copy, {}, visit);
  return bytes;
}
void RegisterPrimeCmdlSection() {
  Require(
      binary::ChirpBinarySectionManager::Instance().RegisterSection(
          chirp::FourCC("RCMD"),
          [](u32 s, u32 n, u16 a, u16 b) { return std::make_unique< ModelSection >(s, n, a, b); },
          [](u64 o, u32 s, u32 n, u16 a, u16 b) {
            return std::make_unique< ModelSection >(o, s, n, a, b);
          }),
      "RCMD registration failed");
}
binary::ChirpBinary EncodePrimeCmdl(const Document& doc) {
  binary::ChirpBinary file;
  file.SetVersion(0, 1);
  file.CreateSection< ModelSection >(chirp::FourCC("RCMD"))->doc = doc;
  return file;
}
Document DecodePrimeCmdl(binary::ChirpBinary& file, const fs::path&, std::string_view type) {
  auto* section = file.FindSection< ModelSection >(chirp::FourCC("RCMD"));
  Require(type == "retro_cmdl" && section, "missing RCMD section");
  return section->doc;
}
} // namespace retro
