#include "Sections.hpp"

namespace retro {
namespace {
chirp::ChirpKeyValue Entry(const std::string& name, const Value& v) {
  Require(name.size() < 65535, "userdata key exceeds CHIRB size");
  chirp::ChirpKeyValue result(name);
  std::visit(
      [&](const auto& data) {
        using T = std::decay_t< decltype(data) >;
        if constexpr (std::is_same_v< T, Tuple >) {
          Require(data.size() <= 65535, "userdata tuple exceeds CHIRB count");
          auto group = std::make_shared< chirp::ChirpKeyValueTuple >();
          for (auto& item : data) {
            auto& pair = Items(item);
            auto key = String(pair.at(0));
            Require(group->emplace(key, Entry(key, pair.at(1))).second,
                    "duplicate userdata member");
          }
          result.Set(group);
        } else {
          if constexpr (std::is_same_v< T, std::string >)
            Require(data.size() < 65535, "userdata string exceeds CHIRB size");
          result.Set(data);
        }
      },
      v.mData);
  return result;
}
Tuple Entries(chirp::ChirpKeyValueTuple& group) {
  std::map< std::string, chirp::ChirpKeyValue* > ordered;
  for (auto& [name, v] : group)
    ordered.emplace(name, &v);
  Tuple result;
  for (auto& [key, entry] : ordered) {
    Value value = std::visit(
        [](const auto& data) -> Value {
          using T = std::decay_t< decltype(data) >;
          if constexpr (std::is_same_v< T, chirp::SharedChirpKeyValueTuple >)
            return V(Entries(*data));
          else
            return Value(data);
        },
        entry->GetVariant());
    result.push_back(Group(key, value));
  }
  return result;
}
} // namespace
void ConsumeUserdata(binary::ChirpBinaryUserdata& section, const Section& input) {
  auto root = section.GetUserDataRoot().Get< chirp::SharedChirpKeyValueTuple >().value();
  for (auto& row : input.mRows) {
    auto& key = String(row.mFields.at(0));
    Require(root->emplace(key, Entry(key, row.mFields.at(1))).second, "duplicate userdata key");
  }
}
void ProduceUserdata(binary::ChirpBinaryUserdata& section, Section& out) {
  auto root = section.GetUserDataRoot().Get< chirp::SharedChirpKeyValueTuple >().value();
  for (auto& entry : Entries(*root))
    AddRow(out, Items(entry));
}
} // namespace retro
