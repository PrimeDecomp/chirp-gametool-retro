#include "DocumentFields.hpp"
#include "PrimeModelFlags.hpp"
#include "Sections.hpp"
#include <set>
#include <sstream>

#include <cmath>
#include <format>

namespace retro {
namespace {

std::string QuoteString(std::string_view text) {
  std::string result = "\"";
  for (char c : text) {
    switch (c) {
    case '"':
    case '\\':
      result += '\\';
      result += c;
      break;
    case '\n':
      result += "\\n";
      break;
    case '\r':
      result += "\\r";
      break;
    case '\t':
      result += "\\t";
      break;
    default:
      result += c;
    }
  }
  return result + '"';
}

std::string FormatValue(const Value& value, unsigned depth, bool named = false);

std::string FormatLayout(const Value& value, unsigned depth, std::string_view layout);

std::string_view Guide(std::string_view key) {
  auto it = kFieldGuide.find(key);
  return it == kFieldGuide.end() ? std::string_view{} : it->second;
}

std::string_view PairKey(const Value& value) {
  auto tuple = std::get_if< Tuple >(&value.mData);
  if (tuple && tuple->size() == 2)
    if (auto key = std::get_if< std::string >(&tuple->front().mData); key && !Guide(*key).empty())
      return *key;
  return {};
}

// Keep the comma before a scalar comment. On a collection, explain the field on its opening line.
std::string Annotate(std::string value, std::string_view note, bool comma = false) {
  if (comma)
    value += ',';
  if (!note.empty()) {
    auto pos = value.find('\n');
    value.insert(pos == value.npos ? value.size() : pos, std::format("  # {}", note));
  }
  return value;
}

std::string FormatTuple(const Tuple& tuple, unsigned depth, bool named) {
  std::vector< std::string > elements;
  size_t width = depth * 2;
  bool multiline = false;
  for (const auto& value : tuple) {
    auto& element = elements.emplace_back(FormatValue(value, depth + 1, named));
    width += element.size() + 2;
    multiline |= element.contains('\n') || (named && !PairKey(value).empty());
  }
  multiline |= width > 96 && tuple.size() > 1;
  const std::string indent(depth * 2, ' ');
  std::string result = "(";
  for (size_t i = 0; i < elements.size(); ++i) {
    if (multiline)
      result += "\n" + indent + "  ";
    else if (i)
      result += ' ';
    result += Annotate(std::move(elements[i]), named ? Guide(PairKey(tuple[i])) : "",
                       i + 1 < elements.size());
  }
  if (multiline)
    result += "\n" + indent;
  return result + ")";
}

std::string FormatValue(const Value& value, unsigned depth, bool named) {
  if (named) {
    if (auto key = PairKey(value); !key.empty()) {
      const auto& field = AsTuple(value);
      const auto contents =
          key == "stageOptions"      ? FormatLayout(field[1], depth, "primeStageOptions[]")
          : key == "textureAssetIDs" ? FormatLayout(field[1], depth, "primeTextureOverride[]")
          : key == "tevStages"       ? FormatLayout(field[1], depth, "nativeTEV[]")
          : key == "uvAnimations"    ? FormatLayout(field[1], depth, "nativeUV[]")
                                     : FormatValue(field[1], depth, named);
      return "(" + QuoteString(key) + ", " + contents + ")";
    }
  }
  return std::visit(
      [depth, named](const auto& data) -> std::string {
        using T = std::decay_t< decltype(data) >;
        if constexpr (std::is_same_v< T, Tuple >) {
          return FormatTuple(data, depth, named);
        } else if constexpr (std::is_same_v< T, std::string >) {
          return QuoteString(data);
        } else if constexpr (std::is_same_v< T, double >) {
          Require(std::isfinite(data), "cannot emit a nonfinite CHIRM number");
          std::string number = std::format("{}", data);
          if (number.find_first_of(".eE") == std::string::npos) {
            number += ".0";
          }
          return number;
        } else if constexpr (std::is_same_v< T, std::nullptr_t >) {
          return "null";
        } else {
          return std::format("{}", data);
        }
      },
      value.mData);
}

// A trailing [] describes a list of records. The descriptions below follow the
// GX and extension schemas' positional field order.
struct FieldLayout {
  std::string_view purpose;
  std::string_view children{};
};

const std::map< std::string_view, std::vector< FieldLayout > > kLayouts = {
    {"primeStageOptions",
     {{"Upper RGB input bits."},
      {"Upper alpha input bits."},
      {"Upper RGB operation bits."},
      {"Upper alpha operation bits."},
      {"Reserved stage byte."},
      {"Reserved texture-order field."}}},
    {"primeTextureOverride", {{"Texture slot."}, {"Original TXTR ID."}}},
    {"nativeTEV",
     {{"Packed GX color inputs."},
      {"Packed GX alpha inputs."},
      {"Packed GX color combine operation."},
      {"Packed GX alpha combine operation."},
      {"Reserved stage byte."},
      {"Konst alpha selector."},
      {"Konst color selector."},
      {"Rasterized color channel."},
      {"Reserved texture-order field."},
      {"Texture map slot."},
      {"Texture coordinate index."}}},
    {"nativeUV", {{"Native UV animation mode."}, {"Parameters in native mode order."}}},
    {"nativeDraw",
     {{"GX primitive opcode and vertex format."}, {"Corners in native vertex descriptor order."}}},
    {"stage",
     {{"RGB combiner.", "combiner"},
      {"Alpha combiner.", "combiner"},
      {"TEV input routing.", "order"},
      {"Register and constant colors.", "stageColors"}}},
    {"combiner",
     {{"Input A."},
      {"Input B."},
      {"Interpolation input C."},
      {"Addend D."},
      {"Combine operation."},
      {"Result bias."},
      {"Result scale."},
      {"Clamp the result."},
      {"Destination register."}}},
    {"order", {{"Texture coordinate ID."}, {"Texture map ID."}, {"Rasterized color channel."}}},
    {"stageColors",
     {{"Constant RGB selector."},
      {"Constant alpha selector."},
      {"Raster swap selector."},
      {"Texture swap selector."},
      {"Initial TEV register colors in RGBA order."},
      {"Constant colors in RGBA order."},
      {"Channel mappings for the four swap tables."}}},
    {"generator",
     {{"Coordinate generation type."}, {"Input coordinate source."}, {"Texture matrix ID."}}},
    {"matrix", {{"Matrix type."}, {"Texture matrix in row order."}}},
    {"channel",
     {{"GX channel ID."},
      {"Ambient color source."},
      {"Material color source."},
      {"Enabled lights, one bit per light."},
      {"Diffuse function."},
      {"Attenuation function."},
      {"Ambient colors in RGBA order."},
      {"Material colors in RGBA order."}}},
    {"indirect",
     {{"TEV stage index."},
      {"Indirect stage index."},
      {"Texture format."},
      {"Coordinate bias."},
      {"Matrix selector."},
      {"Wrap along S."},
      {"Wrap along T."},
      {"Add previous coordinates."},
      {"Use original LOD."},
      {"Alpha selection."},
      {"Coordinate ID."},
      {"Texture map ID."},
      {"S coordinate scale."},
      {"T coordinate scale."},
      {"Matrix scale exponent."},
      {"Indirect texture matrix."}}},
    {"pixel",
     {{"Enable color writes."},
      {"Enable alpha writes."},
      {"Enable dithering."},
      {"Face culling mode."},
      {"Alpha comparison.", "alpha"},
      {"Framebuffer blend.", "blend"},
      {"Fog and range adjustment.", "fog"},
      {"Depth comparison and writes.", "depth"}}},
    {"alpha",
     {{"First comparison function."},
      {"First reference alpha."},
      {"Combine the two comparison results."},
      {"Second comparison function."},
      {"Second reference alpha."}}},
    {"blend",
     {{"Blend mode."},
      {"Source blend factor."},
      {"Destination blend factor."},
      {"Logic operation."}}},
    {"fog",
     {{"Fog function."},
      {"Fog start distance."},
      {"Fog end distance."},
      {"Near clipping plane."},
      {"Far clipping plane."},
      {"Fog color in RGBA order."},
      {"Enable range adjustment."},
      {"Range adjustment center."},
      {"Range adjustment table."}}},
    {"depth",
     {{"Enable depth test."},
      {"Depth comparison function."},
      {"Enable depth writes."},
      {"Perform depth comparison before texturing."}}},
    {"VATentry",
     {{"Vertex attribute."},
      {"Index or direct input mode."},
      {"Component layout."},
      {"Component storage type."},
      {"Fractional bits."}}},
    {"UVanimation",
     {{"Animation name used by UV slots."},
      {"UV animation mode."},
      {"Parameters in native mode order."}}},
    {"UVslot",
     {{"Coordinate generation type."},
      {"Input coordinate source."},
      {"UV animation name, or null for identity."}}},
    {"descriptor", {{"Vertex attribute."}, {"Index or direct input mode."}}}};

std::string FormatLayout(const Value& value, unsigned depth, std::string_view layout) {
  const auto* tuple = std::get_if< Tuple >(&value.mData);
  if (!tuple || tuple->empty() || layout.empty())
    return FormatValue(value, depth);
  const bool list = layout.ends_with("[]");
  if (list)
    layout.remove_suffix(2);
  auto fields = kLayouts.find(layout);
  if (fields == kLayouts.end())
    return FormatValue(value, depth);
  std::string text = "(";
  std::string indent(depth * 2, ' ');
  for (size_t i = 0; i < tuple->size(); ++i) {
    const FieldLayout entry = list                        ? FieldLayout{"", layout}
                              : i < fields->second.size() ? fields->second[i]
                                                          : FieldLayout{};
    text += "\n" + indent + "  " +
            Annotate(FormatLayout((*tuple)[i], depth + 1, entry.children), entry.purpose,
                     i + 1 < tuple->size());
  }
  return text + "\n" + indent + ")";
}

bool OldLegend(std::string_view text) {
  if (text.starts_with(" "))
    text.remove_prefix(1);
  for (const auto& [key, fields] : kLayouts)
    for (const auto& field : fields)
      if (text == field.purpose)
        return true;
  for (const auto& [key, fields] : kRowFields)
    if (std::ranges::find(fields, text) != fields.end())
      return true;
  for (auto& [key, guide] : kFieldGuide)
    if (text == guide || text == std::format("{}: {}", key, guide))
      return true;
  for (auto& entry : kRowGuide) {
    auto guide = entry.second;
    while (!guide.empty()) {
      auto end = guide.find("\n# ");
      if (text == guide.substr(0, end))
        return true;
      if (end == guide.npos)
        break;
      guide.remove_prefix(end + 3);
    }
  }
  return false;
}

void WriteNamespace(std::ostream& out, const Document::UserData& userData, unsigned depth) {
  auto indent = std::string(depth * 2, ' ');
  out << indent << '@' << userData.mNamespaceName << "\n" << indent << "{\n";
  for (auto& field : userData.mFields) {
    auto note = field.mName == "name" && userData.mNamespaceName == "retro"
                    ? std::string_view("Material display name from the Prime material catalog.")
                    : Guide(field.mName);
    std::string_view layout;
    if (field.mName == "TCG")
      layout = "UVanimation[]";
    if (field.mName == "VAT")
      layout = "VATentry[]";
    if (field.mName == "uvSlots")
      layout = "UVslot[]";
    const bool modelFlags = userData.mNamespaceName == "retro" && field.mName == "modelFlags";
    auto value = modelFlags ? FormatPrimeModelFlags(field.mValue, false)
                 : userData.mNamespaceName == "retro" && field.mName == "primeOptions"
                     ? FormatValue(field.mValue, depth + 1, true)
                     : FormatLayout(field.mValue, depth + 1, layout);
    out << indent << "  " << Annotate(field.mName + " = " + value, note) << '\n';
  }
  for (auto& child : userData.mChildren) {
    WriteNamespace(out, child, depth + 1);
  }
  out << indent << "}\n";
}

} // namespace

void WriteDocument(std::ostream& out, const Document& document) {
  out << document.mTypeName << "\n";
  for (const auto& comment : document.mComments)
    if (!OldLegend(comment.mText) &&
        comment.mText != " Material display name from the Prime material catalog.")
      out << "#" << comment.mText << "\n";
  for (auto& include : document.mIncludes) {
    out << "@include(" << QuoteString(include.mPath) << ")\n";
  }
  for (const auto& userData : document.mUserData) {
    out << "\n";
    WriteNamespace(out, userData, 0);
  }
  for (const auto& section : document.mSections) {
    out << "\n%" << section.mName << "%\n";
    for (const auto& comment : section.mComments)
      if (!OldLegend(comment.mText))
        out << "#" << comment.mText << "\n";
    for (const auto& property : section.mProperties)
      out << Annotate(property.mName + " = " + FormatValue(property.mValue, 0),
                      Guide(property.mName))
          << "\n";
    out << Annotate(std::format("count {}", section.mRows.size()), Guide("count")) << "\n";
    auto fields = kRowFields.find(section.mName);
    const bool named = document.mTypeName.starts_with("retro_") || section.mName == "userdata";
    for (const auto& row : section.mRows) {
      out << "\n%{\n";
      for (size_t i = 0; i < row.mFields.size(); ++i) {
        std::string_view note;
        if (fields != kRowFields.end() && i < fields->second.size())
          note = fields->second[i];
        static constexpr std::string_view materialLayouts[] = {
            "", "stage[]", "", "generator[]", "matrix[]", "channel[]", "indirect[]", "pixel"};
        std::string_view layout;
        if (section.mName == "materials" && i < std::size(materialLayouts))
          layout = materialLayouts[i];
        if (section.mName == "surfaces" && i == 7)
          layout = "nativeDraw[]";
        if (section.mName == "meshes" && i == 4)
          layout = "descriptor[]";
        auto value = layout.empty() ? FormatValue(row.mFields[i], 1, named)
                                    : FormatLayout(row.mFields[i], 1, layout);
        if (document.mTypeName == "retro_cmdl" && section.mName == "model_header" && i == 0)
          value = FormatPrimeModelFlags(row.mFields[i], true);
        out << "  " << Annotate(std::move(value), note, i + 1 < row.mFields.size()) << "\n";
      }
      out << "}%\n";
    }
  }
  if (!out) {
    throw std::runtime_error("cannot write CHIRM document");
  }
}

} // namespace retro
