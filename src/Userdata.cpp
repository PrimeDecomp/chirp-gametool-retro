#include "Sections.hpp"

#include <map>

namespace retro {
namespace {

chirp::ChirpKeyValue ReadUserdataEntry(const std::string& name, const Value& value) {
  Require(name.size() < 65535, "userdata key exceeds CHIRB size");
  chirp::ChirpKeyValue result(name);
  std::visit(
      [&](const auto& data) {
        using T = std::decay_t< decltype(data) >;
        if constexpr (std::is_same_v< T, Tuple >) {
          Require(data.size() <= 65535, "userdata tuple exceeds CHIRB count");
          auto members = std::make_shared< chirp::ChirpKeyValueTuple >();
          for (auto& item : data) {
            auto& fields = AsTuple(item);
            auto key = AsString(fields.at(0));
            Require(members->emplace(key, ReadUserdataEntry(key, fields.at(1))).second,
                    "duplicate userdata member");
          }
          result.Set(members);
        } else {
          if constexpr (std::is_same_v< T, std::string >) {
            Require(data.size() < 65535, "userdata string exceeds CHIRB size");
          }
          result.Set(data);
        }
      },
      value.mData);
  return result;
}

Tuple WriteUserdataEntries(chirp::ChirpKeyValueTuple& members) {
  std::map< std::string, chirp::ChirpKeyValue* > sortedMembers;
  for (auto& [name, value] : members) {
    sortedMembers.emplace(name, &value);
  }
  Tuple result;
  for (auto& [key, entry] : sortedMembers) {
    Value value = std::visit(
        [](const auto& data) -> Value {
          using T = std::decay_t< decltype(data) >;
          if constexpr (std::is_same_v< T, chirp::SharedChirpKeyValueTuple >) {
            return MakeValue(WriteUserdataEntries(*data));
          } else {
            return Value(data);
          }
        },
        entry->GetVariant());
    result.push_back(MakeTuple(key, value));
  }
  return result;
}

} // namespace

void ConsumeUserdata(binary::ChirpBinaryUserdata& section, const Section& input) {
  auto root = section.GetUserDataRoot().Get< chirp::SharedChirpKeyValueTuple >().value();
  for (auto& row : input.mRows) {
    auto& key = AsString(row.mFields.at(0));
    Require(root->emplace(key, ReadUserdataEntry(key, row.mFields.at(1))).second,
            "duplicate userdata key");
  }
}

void ProduceUserdata(binary::ChirpBinaryUserdata& section, Section& output) {
  auto root = section.GetUserDataRoot().Get< chirp::SharedChirpKeyValueTuple >().value();
  for (auto& entry : WriteUserdataEntries(*root)) {
    AddRow(output, AsTuple(entry));
  }
}

} // namespace retro
