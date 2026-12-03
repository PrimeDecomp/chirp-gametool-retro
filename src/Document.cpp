#include "Sections.hpp"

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

std::string FormatValue(const Value& value, unsigned depth);

std::string FormatTuple(const Tuple& tuple, unsigned depth) {
  std::vector< std::string > elements;
  size_t width = depth * 4;
  bool multiline = false;
  for (const Value& value : tuple) {
    auto& element = elements.emplace_back(FormatValue(value, depth + 1));
    width += element.size() + 2;
    multiline |= element.contains('\n');
  }
  multiline |= width > 88;

  std::string result = "(";
  const std::string indent((depth + 1) * 4, ' ');
  for (size_t i = 0; i < elements.size(); ++i) {
    if (i != 0) {
      result += multiline ? "," : ", ";
    }
    if (multiline) {
      result += "\n" + indent;
    }
    result += elements[i];
  }
  if (multiline && !elements.empty()) {
    result += "\n" + std::string(depth * 4, ' ');
  }
  return result + ")";
}

std::string FormatValue(const Value& value, unsigned depth) {
  return std::visit(
      [depth](const auto& data) -> std::string {
        using T = std::decay_t< decltype(data) >;
        if constexpr (std::is_same_v< T, Tuple >) {
          return FormatTuple(data, depth);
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

void WriteNamespace(std::ostream& out, const Document::UserData& userData, unsigned depth) {
  auto indent = std::string(depth * 4, ' ');
  out << indent << '@' << userData.mNamespaceName << "\n" << indent << "{\n";
  for (auto& field : userData.mFields) {
    out << indent << "    " << field.mName << " = " << FormatValue(field.mValue, depth + 1) << '\n';
  }
  for (auto& child : userData.mChildren) {
    WriteNamespace(out, child, depth + 1);
  }
  out << indent << "}\n";
}

} // namespace

void WriteDocument(std::ostream& out, const Document& document) {
  out << document.mTypeName << "\n";
  for (auto& include : document.mIncludes) {
    out << "@include(" << QuoteString(include.mPath) << ")\n";
  }
  for (const auto& userData : document.mUserData) {
    out << "\n";
    WriteNamespace(out, userData, 0);
  }
  for (const auto& section : document.mSections) {
    out << "\n%" << section.mName << "%\n";
    for (auto& property : section.mProperties) {
      out << property.mName << " = " << FormatValue(property.mValue, 0) << "\n";
    }
    out << "count " << section.mRows.size() << "\n";
    for (auto& row : section.mRows) {
      out << "\n%{\n";
      for (size_t i = 0; i < row.mFields.size(); i++) {
        out << "    " << FormatValue(row.mFields[i], 1)
            << (i + 1 == row.mFields.size() ? "\n" : ",\n");
      }
      out << "}%\n";
    }
  }
  if (!out) {
    throw std::runtime_error("cannot write CHIRM document");
  }
}

} // namespace retro
