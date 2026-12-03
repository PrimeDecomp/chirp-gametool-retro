#include "Sections.hpp"
#include "libchirp/util/VertexUtils.hpp"

#include <map>

namespace retro {
namespace {

math::ChirpVector3 ReadVector3(const Value& value) {
  const auto& components = AsTuple(value);
  return {AsFloat(components.at(0)), AsFloat(components.at(1)), AsFloat(components.at(2))};
}

Value WriteVector3(const math::ChirpVector3& value) {
  return MakeTuple(value.X(), value.Y(), value.Z());
}

std::map< gx::VtxAttribute, gx::VtxAttributeType > GetOrderedAttributes(binary::ChirpMesh& mesh) {
  auto& attributes = mesh.GetEnabledAttributes();
  return {attributes.begin(), attributes.end()};
}

} // namespace

void ConsumeVertices(binary::ChirpBinaryVat& section, const Section& input) {
  for (const auto& row : input.mRows) {
    const auto& fields = row.mFields;
    auto attributeId = AsEnum< gx::VtxAttribute >(fields[0], "VtxAttribute");
    auto componentSize = AsEnum< gx::VtxComponentSize >(fields[1], "VtxComponentSize");
    auto* attribute = section.CreateVertexAttribute(
        attributeId, componentSize, AsEnum< gx::VtxComponentType >(fields[2], "VtxComponentType"),
        AsInteger(fields[3]));
    Require(attribute, "duplicate or invalid vertex attribute");
    auto componentCount = binary::util::GetComponentCount(attributeId, componentSize);
    Require(componentCount > 0 && componentCount <= 4, "unsupported vertex layout");
    for (const auto& vertex : AsTuple(fields[4])) {
      const auto& components = AsTuple(vertex);
      Require(components.size() == componentCount, "incorrect vertex width");
      math::ChirpVector4 vector{};
      for (size_t i = 0; i < componentCount; i++) {
        vector[i] = AsFloat(components[i]);
      }
      attribute->GetData().push_back(vector);
    }
  }
}

void ProduceVertices(binary::ChirpBinaryVat& section, Section& output) {
  std::map< gx::VtxAttribute, binary::ChirpVertexAttribute* > attributes;
  for (auto& [attributeId, attribute] : section.GetAttributes()) {
    attributes.emplace(attributeId, attribute.get());
  }
  for (auto& [attributeId, attribute] : attributes) {
    auto componentCount =
        binary::util::GetComponentCount(attributeId, attribute->GetComponentSize());
    Require(componentCount > 0 && componentCount <= 4, "unsupported vertex layout");
    Tuple rows;
    for (auto& vertex : attribute->GetData()) {
      Tuple values;
      for (size_t i = 0; i < componentCount; i++) {
        values.push_back(MakeValue(vertex[i]));
      }
      rows.push_back(MakeValue(std::move(values)));
    }
    AddRow(output, MakeFields(attributeId, attribute->GetComponentSize(),
                              attribute->GetComponentType(), attribute->GetExponent(), rows));
  }
}

void ConsumeMeshes(binary::ChirpBinaryGeo& section, const Section& input) {
  for (const auto& row : input.mRows) {
    const auto& fields = row.mFields;
    auto* mesh = section.CreateMesh(AsString(fields[0]), AsString(fields[1]),
                                    ReadVector3(fields[2]), ReadVector3(fields[3]));
    Require(mesh, "duplicate mesh");
    for (const auto& entry : AsTuple(fields[4])) {
      const auto& descriptor = AsTuple(entry);
      auto attributeId = AsEnum< gx::VtxAttribute >(descriptor[0], "VtxAttribute");
      Require(attributeId < gx::VtxAttribute::VtxAttributeMax &&
                  mesh->EnableVertexAttribute(attributeId, AsEnum< gx::VtxAttributeType >(
                                                               descriptor[1], "VtxAttributeType")),
              "invalid mesh attribute");
    }
    auto attributes = GetOrderedAttributes(*mesh);
    for (const auto& primitiveRow : AsTuple(fields[5])) {
      const auto& vertices = AsTuple(primitiveRow);
      Require(vertices.size() % 3 == 0 && vertices.size() <= 65535, "expected complete triangles");
      auto& primitive = mesh->CreatePrimitive();
      for (size_t vertexIndex = 0; vertexIndex < vertices.size(); vertexIndex++) {
        if (vertexIndex % 3 == 0) {
          primitive.emplace_back();
        }
        const auto& indices = AsTuple(vertices[vertexIndex]);
        Require(indices.size() == attributes.size(), "wrong index count");
        size_t i = 0;
        for (const auto& [attributeId, type] : attributes) {
          primitive.back()[vertexIndex % 3][attributeId] = AsInteger(indices[i]);
          ++i;
        }
      }
    }
  }
}

void ProduceMeshes(binary::ChirpBinaryGeo& section, Section& output) {
  for (auto& mesh : section.GetMeshes()) {
    Tuple descriptors;
    Tuple primitives;
    auto attributes = GetOrderedAttributes(*mesh);
    for (auto [attributeId, type] : attributes) {
      descriptors.push_back(MakeTuple(attributeId, type));
    }
    for (auto& primitive : mesh->GetPrimitives()) {
      Tuple vertices;
      for (auto& triangle : primitive) {
        for (auto& vertex : triangle) {
          Tuple indices;
          for (auto [attributeId, type] : attributes) {
            indices.push_back(MakeValue(vertex.at(attributeId)));
          }
          vertices.push_back(MakeValue(std::move(indices)));
        }
      }
      primitives.push_back(MakeValue(std::move(vertices)));
    }
    auto& bounds = mesh->GetAabb();
    AddRow(output,
           MakeFields(mesh->GetName(), mesh->GetMaterialName(), WriteVector3(bounds.GetMinimum()),
                      WriteVector3(bounds.GetMaximum()), descriptors, primitives));
  }
}

void ConsumeJoints(binary::ChirpBinaryJoints& section, const Section& input) {
  for (const auto& row : input.mRows) {
    const auto& fields = row.mFields;
    auto* joint = section.CreateJoint(AsString(fields[0]), AsInteger(fields[1]));
    Require(joint, "duplicate joint");
    for (const auto& child : AsTuple(fields[2])) {
      joint->AddChildIndex(AsInteger(child));
    }
    joint->SetFlags(AsInteger(fields[3]));
    const auto& rotation = AsTuple(fields[5]);
    joint->GetTransform() = {
        ReadVector3(fields[4]),
        {AsFloat(rotation[0]), AsFloat(rotation[1]), AsFloat(rotation[2]), AsFloat(rotation[3])},
        ReadVector3(fields[6])};
  }
}

void ProduceJoints(binary::ChirpBinaryJoints& section, Section& output) {
  for (auto& joint : section.GetJoints()) {
    Tuple children;
    for (auto index : joint->GetChildIndices()) {
      children.push_back(MakeValue(index));
    }
    auto& transform = joint->GetTransform();
    auto& rotation = transform.Rotation();
    AddRow(output, MakeFields(joint->GetName(), joint->GetParentIndex(), children,
                              joint->GetFlags(), WriteVector3(transform.Position()),
                              MakeTuple(rotation.X(), rotation.Y(), rotation.Z(), rotation.W()),
                              WriteVector3(transform.Scale())));
  }
}

void ConsumeSkin(binary::ChirpBinarySkin& section, const Section& input) {
  const auto& fields = input.mRows.at(0).mFields;
  for (const auto& vertexBinding : AsTuple(fields[0])) {
    auto& influences = AsTuple(AsTuple(vertexBinding).at(0));
    Require(influences.size() <= binary::kMaxSkinBindCount, "too many skin influences");
    auto* binding = section.CreateSkinBinding();
    for (auto& entry : influences) {
      auto& influence = AsTuple(entry);
      binding->AddBinding(AsInteger(influence[0]), AsFloat(influence[1]));
    }
  }
  for (const auto& entry : AsTuple(fields[1])) {
    auto& matrix = section.AddInverseBindMatrix();
    auto& values = AsTuple(entry);
    for (size_t i = 0; i < 12; i++) {
      matrix[i / 4][i % 4] = AsFloat(values[i]);
    }
  }
}

void ProduceSkin(binary::ChirpBinarySkin& section, Section& output) {
  Tuple bindings;
  Tuple matrices;
  for (auto& binding : section.GetBindings()) {
    Tuple pairs;
    for (size_t i = 0; i < binding->GetBindingCount(); i++) {
      pairs.push_back(MakeTuple(binding->GetIndices()[i], binding->GetWeights()[i]));
    }
    bindings.push_back(MakeTuple(pairs));
  }
  for (auto& matrix : section.GetInverseBindMatrices()) {
    matrices.push_back(WriteMatrix(matrix));
  }
  AddRow(output, MakeFields(bindings, matrices));
}

} // namespace retro
