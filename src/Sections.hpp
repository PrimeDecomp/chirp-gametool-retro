#pragma once
#include "libchirp-text/ChirpTextSchema.hpp"
#include "libchirp/section/ChirpBinaryGeo.hpp"
#include "libchirp/section/ChirpBinaryJoints.hpp"
#include "libchirp/section/ChirpBinaryMat.hpp"
#include "libchirp/section/ChirpBinarySkin.hpp"
#include "libchirp/section/ChirpBinaryTextures.hpp"
#include "libchirp/section/ChirpBinaryUserdata.hpp"
#include "libchirp/section/ChirpBinaryVat.hpp"
#include "retro/Adapters.hpp"
#include <cmath>
#include <format>
#include <map>

namespace retro {
namespace binary = chirp::binary;
namespace gx = chirp::gx;
namespace math = chirp::math;
using Document = chirp::text::ChirpTextDocument;
using Value = chirp::text::ChirpTextValue;
using Tuple = Value::ChirpTextTuple;
using Section = Document::Section;
namespace fs = std::filesystem;

inline void Require(bool test, std::string_view message) {
  if (!test)
    throw std::runtime_error(std::string(message));
}
inline const Tuple& Items(const Value& v) { return std::get< Tuple >(v.mData); }
inline const std::string& String(const Value& v) { return std::get< std::string >(v.mData); }
inline s64 Int(const Value& v) { return std::get< s64 >(v.mData); }
inline bool Bool(const Value& v) { return std::get< bool >(v.mData); }
inline float Float(const Value& v) {
  return static_cast< float >(
      std::holds_alternative< double >(v.mData) ? std::get< double >(v.mData) : Int(v));
}
template < class T >
T Enum(const Value& v, std::string_view type) {
  if (auto s = std::get_if< std::string >(&v.mData)) {
    auto n = chirp::text::FindBinaryEnumValue("chirp_model", type, *s);
    Require(n.has_value(), "unknown GX enum value");
    return static_cast< T >(*n);
  }
  return static_cast< T >(Int(v));
}

inline Value V(Value value) { return value; }
inline Value V(const std::string& s) { return Value(s); }
inline Value V(Tuple t) { return Value(std::move(t)); }
inline Value V(bool b) { return Value(b); }
template < typename T >
  requires(std::is_enum_v< T > || std::integral< T >)
Value V(T v) {
  return Value(static_cast< s64 >(v));
}
template < std::floating_point T >
Value V(T v) {
  return Value(static_cast< double >(v));
}
template < class... Ts >
Tuple Fields(const Ts&... values) {
  return {V(values)...};
}
template < class... Ts >
Value Group(const Ts&... values) {
  return V(Fields(values...));
}
template < class T >
Value Color(const T& c) {
  return Group(c.R(), c.G(), c.B(), c.A());
}
inline Value Matrix(const math::ChirpMatrix3x4& m) {
  Tuple result;
  for (size_t r = 0; r < 3; r++)
    for (float v : m[r])
      result.push_back(V(v));
  return V(std::move(result));
}
inline void AddRow(Section& s, Tuple fields) { s.mRows.push_back({std::move(fields), {}}); }

void ConsumeVertices(binary::ChirpBinaryVat&, const Section&);
void ConsumeMeshes(binary::ChirpBinaryGeo&, const Section&);
void ConsumeJoints(binary::ChirpBinaryJoints&, const Section&);
void ConsumeSkin(binary::ChirpBinarySkin&, const Section&);
void ConsumeUserdata(binary::ChirpBinaryUserdata&, const Section&);
void ConsumeTextures(binary::ChirpBinaryTextures&, const Section&, const fs::path&);
void ProduceVertices(binary::ChirpBinaryVat&, Section&);
void ProduceMeshes(binary::ChirpBinaryGeo&, Section&);
void ProduceJoints(binary::ChirpBinaryJoints&, Section&);
void ProduceSkin(binary::ChirpBinarySkin&, Section&);
void ProduceUserdata(binary::ChirpBinaryUserdata&, Section&);
void ProduceMaterials(binary::ChirpBinaryMaterials&, Section&);
using ImageOutput = std::pair< gx::ChirpTexture*, fs::path >;
void ProduceTextures(binary::ChirpBinaryTextures&, Section&, const fs::path&,
                     std::vector< ImageOutput >&);
} // namespace retro
