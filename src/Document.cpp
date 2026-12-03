#include "Sections.hpp"
#include <sstream>

namespace retro {
namespace {
std::string Quote(std::string_view s) {
  std::string result = "\"";
  for (char c : s)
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
  return result + '"';
}
std::string Literal(const Value& v, unsigned depth) {
  return std::visit(
      [depth](const auto& x) -> std::string {
        using T = std::decay_t< decltype(x) >;
        if constexpr (std::is_same_v< T, Tuple >) {
          std::vector< std::string > parts;
          size_t width = 0;
          for (auto& value : x) {
            parts.push_back(Literal(value, depth + 1));
            width += parts.back().size() + 2;
          }
          const bool multiline = width + depth * 4 > 88 || std::ranges::any_of(parts, [](auto& p) {
                                   return p.contains('\n');
                                 });
          std::string out = "(";
          std::string indent((depth + 1) * 4, ' ');
          for (size_t i = 0; i < parts.size(); i++) {
            if (i)
              out += multiline ? "," : ", ";
            if (multiline)
              out += "\n" + indent;
            out += parts[i];
          }
          if (multiline && !parts.empty())
            out += "\n" + std::string(depth * 4, ' ');
          return out + ")";
        } else if constexpr (std::is_same_v< T, std::string >)
          return Quote(x);
        else if constexpr (std::is_same_v< T, double >) {
          Require(std::isfinite(x), "cannot emit a nonfinite CHIRM number");
          auto s = std::format("{}", x);
          if (s.find_first_of(".eE") == s.npos)
            s += ".0";
          return s;
        } else if constexpr (std::is_same_v< T, std::nullptr_t >)
          return "null";
        else
          return std::format("{}", x);
      },
      v.mData);
}
void Namespace(std::ostream& out, const Document::UserData& ns, unsigned depth) {
  auto indent = std::string(depth * 4, ' ');
  out << indent << '@' << ns.mNamespaceName << "\n" << indent << "{\n";
  for (auto& f : ns.mFields)
    out << indent << "    " << f.mName << " = " << Literal(f.mValue, depth + 1) << '\n';
  for (auto& child : ns.mChildren)
    Namespace(out, child, depth + 1);
  out << indent << "}\n";
}
} // namespace
void WriteDocument(std::ostream& out, const Document& doc) {
  out << doc.mTypeName << "\n";
  for (auto& include : doc.mIncludes)
    out << "@include(" << Quote(include.mPath) << ")\n";
  for (const auto& ns : doc.mUserData) {
    out << "\n";
    Namespace(out, ns, 0);
  }
  for (const auto& s : doc.mSections) {
    out << "\n%" << s.mName << "%\n";
    for (auto& prop : s.mProperties)
      out << prop.mName << " = " << Literal(prop.mValue, 0) << "\n";
    out << "count " << s.mRows.size() << "\n";
    for (auto& row : s.mRows) {
      out << "\n%{\n";
      for (size_t i = 0; i < row.mFields.size(); i++)
        out << "    " << Literal(row.mFields[i], 1) << (i + 1 == row.mFields.size() ? "\n" : ",\n");
      out << "}%\n";
    }
  }
  if (!out)
    throw std::runtime_error("cannot write CHIRM document");
}
} // namespace retro
