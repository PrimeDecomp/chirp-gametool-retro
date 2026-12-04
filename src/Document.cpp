#include "DocumentFields.hpp"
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

void CollectFields(const Value& value, std::set< std::string_view >& fields) {
  auto tuple = std::get_if< Tuple >(&value.mData);
  if (!tuple)
    return;
  if (tuple->size() == 2) {
    if (auto name = std::get_if< std::string >(&tuple->front().mData);
        name && kFieldGuide.contains(*name))
      fields.insert(*name);
  }
  for (const auto& item : *tuple)
    CollectFields(item, fields);
}

std::string FieldComment(std::string_view name) {
  auto it = kFieldGuide.find(name);
  return it == kFieldGuide.end() ? "" : std::format("{}: {}", name, it->second);
}

void WriteNamespace(std::ostream& out, const Document::UserData& userData, unsigned depth) {
  auto indent = std::string(depth * 4, ' ');
  out << indent << '@' << userData.mNamespaceName << "\n" << indent << "{\n";
  for (auto& field : userData.mFields) {
    if (auto guide = FieldComment(field.mName); !guide.empty())
      out << indent << "    # " << guide << '\n';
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
  for (const auto& comment : document.mComments)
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
    std::vector< std::string > comments;
    if (auto guide = kRowGuide.find(section.mName); guide != kRowGuide.end())
      comments.emplace_back(guide->second);
    if (document.mTypeName.starts_with("retro_") || section.mName == "userdata") {
      std::set< std::string_view > fields;
      for (const auto& row : section.mRows)
        for (const auto& value : row.mFields)
          CollectFields(value, fields);
      for (auto name : fields)
        comments.push_back(FieldComment(name));
    }
    for (const auto& p : section.mProperties)
      if (auto text = FieldComment(p.mName); !text.empty())
        comments.push_back(text);
    comments.push_back(FieldComment("count"));
    std::set< std::string > emitted;
    for (const auto& comment : comments) {
      out << "# " << comment << "\n";
      std::istringstream lines("# " + comment);
      for (std::string line; std::getline(lines, line);)
        emitted.insert(line.substr(1));
    }
    for (const auto& comment : section.mComments)
      if (!emitted.contains(comment.mText))
        out << "#" << comment.mText << "\n";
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
