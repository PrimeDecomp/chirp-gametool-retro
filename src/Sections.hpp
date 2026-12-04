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

#include <concepts>
#include <stdexcept>

namespace retro {
namespace binary = chirp::binary;
namespace gx = chirp::gx;
namespace math = chirp::math;
using Document = chirp::text::ChirpTextDocument;
using Value = chirp::text::ChirpTextValue;
using Tuple = Value::ChirpTextTuple;
using Section = Document::Section;
namespace fs = std::filesystem;

void FormatChirm(const fs::path& path, std::ostream& output);
fs::path ResolveProjectPath(const fs::path& root, const std::string& reference);

struct SImageOutput {
  const gx::ChirpTexture* texture;
  fs::path path;
  std::optional< unsigned > level;
};

inline void Require(bool condition, std::string_view message) {
  if (!condition) {
    throw std::runtime_error(std::string(message));
  }
}

inline const Tuple& AsTuple(const Value& value) { return std::get< Tuple >(value.mData); }

inline const std::string& AsString(const Value& value) {
  return std::get< std::string >(value.mData);
}

inline s64 AsInteger(const Value& value) { return std::get< s64 >(value.mData); }

inline bool AsBool(const Value& value) { return std::get< bool >(value.mData); }

inline float AsFloat(const Value& value) {
  return static_cast< float >(std::holds_alternative< double >(value.mData)
                                  ? std::get< double >(value.mData)
                                  : AsInteger(value));
}

template < typename T >
T AsEnum(const Value& value, std::string_view type) {
  if (const auto* text = std::get_if< std::string >(&value.mData)) {
    auto enumValue = chirp::text::FindBinaryEnumValue("chirp_model", type, *text);
    Require(enumValue.has_value(), "unknown GX enum value");
    return static_cast< T >(*enumValue);
  }
  return static_cast< T >(AsInteger(value));
}

inline Value MakeValue(Value value) { return value; }

inline Value MakeValue(const std::string& text) { return Value(text); }

inline Value MakeValue(Tuple tuple) { return Value(std::move(tuple)); }

inline Value MakeValue(bool value) { return Value(value); }

template < typename T >
  requires(std::is_enum_v< T > || std::integral< T >)
Value MakeValue(T value) {
  return Value(static_cast< s64 >(value));
}

template < std::floating_point T >
Value MakeValue(T value) {
  return Value(static_cast< double >(value));
}

template < typename... Ts >
Tuple MakeFields(const Ts&... values) {
  return {MakeValue(values)...};
}

template < typename... Ts >
Value MakeTuple(const Ts&... values) {
  return MakeValue(MakeFields(values...));
}

template < typename T >
Value WriteColor(const T& color) {
  return MakeTuple(color.R(), color.G(), color.B(), color.A());
}

inline Value WriteMatrix(const math::ChirpMatrix3x4& matrix) {
  Tuple result;
  for (size_t row = 0; row < 3; row++) {
    for (float component : matrix[row]) {
      result.push_back(MakeValue(component));
    }
  }
  return MakeValue(std::move(result));
}

inline void AddRow(Section& section, Tuple fields) {
  section.mRows.push_back({std::move(fields), {}});
}

void ConsumeVertices(binary::ChirpBinaryVat& destination, const Section& input);
void ConsumeMeshes(binary::ChirpBinaryGeo& destination, const Section& input);
void ConsumeJoints(binary::ChirpBinaryJoints& destination, const Section& input);
void ConsumeSkin(binary::ChirpBinarySkin& destination, const Section& input);
void ConsumeUserdata(binary::ChirpBinaryUserdata& destination, const Section& input);
void ConsumeTextures(binary::ChirpBinaryTextures& destination, const Section& input,
                     const fs::path& projectRoot);
void ProduceVertices(binary::ChirpBinaryVat& source, Section& output);
void ProduceMeshes(binary::ChirpBinaryGeo& source, Section& output);
void ProduceJoints(binary::ChirpBinaryJoints& source, Section& output);
void ProduceSkin(binary::ChirpBinarySkin& source, Section& output);
void ProduceUserdata(binary::ChirpBinaryUserdata& source, Section& output);
void ConsumeMaterials(binary::ChirpBinaryMaterials& destination, const Section& input);
void ProduceMaterials(binary::ChirpBinaryMaterials& source, Section& output);

void ProduceTextures(binary::ChirpBinaryTextures& source, Section& output,
                     const fs::path& projectRoot, std::vector< SImageOutput >& images);
} // namespace retro
