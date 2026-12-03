#include "Sections.hpp"
#include "libchirp/util/VertexUtils.hpp"

namespace retro {
namespace {
math::ChirpVector3 Vec3(const Value& v) {
  const auto& t = Items(v);
  return {Float(t.at(0)), Float(t.at(1)), Float(t.at(2))};
}
Value Vec(const math::ChirpVector3& v) { return Group(v.X(), v.Y(), v.Z()); }
std::map< gx::VtxAttribute, gx::VtxAttributeType > Ordered(binary::ChirpMesh& mesh) {
  auto& attrs = mesh.GetEnabledAttributes();
  return {attrs.begin(), attrs.end()};
}
} // namespace

void ConsumeVertices(binary::ChirpBinaryVat& section, const Section& input) {
  for (const auto& row : input.mRows) {
    const auto& f = row.mFields;
    auto attr = Enum< gx::VtxAttribute >(f[0], "VtxAttribute");
    auto size = Enum< gx::VtxComponentSize >(f[1], "VtxComponentSize");
    auto* dest = section.CreateVertexAttribute(
        attr, size, Enum< gx::VtxComponentType >(f[2], "VtxComponentType"), Int(f[3]));
    Require(dest, "duplicate or invalid vertex attribute");
    auto width = binary::util::GetComponentCount(attr, size);
    Require(width > 0 && width <= 4, "unsupported vertex layout");
    for (const auto& v : Items(f[4])) {
      const auto& items = Items(v);
      Require(items.size() == width, "incorrect vertex width");
      math::ChirpVector4 vec{};
      for (size_t i = 0; i < width; i++)
        vec[i] = Float(items[i]);
      dest->GetData().push_back(vec);
    }
  }
}
void ProduceVertices(binary::ChirpBinaryVat& section, Section& output) {
  std::map< gx::VtxAttribute, binary::ChirpVertexAttribute* > attrs;
  for (auto& [id, attr] : section.GetAttributes())
    attrs.emplace(id, attr.get());
  for (auto& [id, a] : attrs) {
    auto width = binary::util::GetComponentCount(id, a->GetComponentSize());
    Require(width > 0 && width <= 4, "unsupported vertex layout");
    Tuple rows;
    for (auto& v : a->GetData()) {
      Tuple values;
      for (size_t i = 0; i < width; i++)
        values.push_back(V(v[i]));
      rows.push_back(V(std::move(values)));
    }
    AddRow(output,
           Fields(id, a->GetComponentSize(), a->GetComponentType(), a->GetExponent(), rows));
  }
}

void ConsumeMeshes(binary::ChirpBinaryGeo& section, const Section& input) {
  for (const auto& row : input.mRows) {
    const auto& f = row.mFields;
    auto* mesh = section.CreateMesh(String(f[0]), String(f[1]), Vec3(f[2]), Vec3(f[3]));
    Require(mesh, "duplicate mesh");
    for (const auto& v : Items(f[4])) {
      const auto& t = Items(v);
      auto id = Enum< gx::VtxAttribute >(t[0], "VtxAttribute");
      Require(id < gx::VtxAttribute::VtxAttributeMax &&
                  mesh->EnableVertexAttribute(
                      id, Enum< gx::VtxAttributeType >(t[1], "VtxAttributeType")),
              "invalid mesh attribute");
    }
    auto attributes = Ordered(*mesh);
    for (const auto& p : Items(f[5])) {
      const auto& vertices = Items(p);
      Require(vertices.size() % 3 == 0 && vertices.size() <= 65535, "expected complete triangles");
      auto& primitive = mesh->CreatePrimitive();
      for (size_t v = 0; v < vertices.size(); v++) {
        if (v % 3 == 0)
          primitive.emplace_back();
        const auto& indices = Items(vertices[v]);
        Require(indices.size() == attributes.size(), "wrong index count");
        size_t i = 0;
        for (auto [id, type] : attributes)
          primitive.back()[v % 3][id] = Int(indices[i++]);
      }
    }
  }
}
void ProduceMeshes(binary::ChirpBinaryGeo& section, Section& output) {
  for (auto& mesh : section.GetMeshes()) {
    Tuple descriptors, primitives;
    auto attributes = Ordered(*mesh);
    for (auto [id, type] : attributes)
      descriptors.push_back(Group(id, type));
    for (auto& primitive : mesh->GetPrimitives()) {
      Tuple vertices;
      for (auto& tri : primitive)
        for (auto& v : tri) {
          Tuple indices;
          for (auto [id, type] : attributes)
            indices.push_back(V(v.at(id)));
          vertices.push_back(V(std::move(indices)));
        }
      primitives.push_back(V(std::move(vertices)));
    }
    auto& box = mesh->GetAabb();
    AddRow(output, Fields(mesh->GetName(), mesh->GetMaterialName(), Vec(box.GetMinimum()),
                          Vec(box.GetMaximum()), descriptors, primitives));
  }
}
void ConsumeJoints(binary::ChirpBinaryJoints& section, const Section& input) {
  for (const auto& row : input.mRows) {
    const auto& f = row.mFields;
    auto* j = section.CreateJoint(String(f[0]), Int(f[1]));
    Require(j, "duplicate joint");
    for (const auto& v : Items(f[2]))
      j->AddChildIndex(Int(v));
    j->SetFlags(Int(f[3]));
    const auto& q = Items(f[5]);
    j->GetTransform() = {
        Vec3(f[4]), {Float(q[0]), Float(q[1]), Float(q[2]), Float(q[3])}, Vec3(f[6])};
  }
}
void ProduceJoints(binary::ChirpBinaryJoints& section, Section& output) {
  for (auto& j : section.GetJoints()) {
    Tuple children;
    for (auto index : j->GetChildIndices())
      children.push_back(V(index));
    auto& t = j->GetTransform();
    auto& q = t.Rotation();
    AddRow(output, Fields(j->GetName(), j->GetParentIndex(), children, j->GetFlags(),
                          Vec(t.Position()), Group(q.X(), q.Y(), q.Z(), q.W()), Vec(t.Scale())));
  }
}
void ConsumeSkin(binary::ChirpBinarySkin& section, const Section& input) {
  const auto& f = input.mRows.at(0).mFields;
  for (const auto& b : Items(f[0])) {
    auto& influences = Items(Items(b).at(0));
    Require(influences.size() <= binary::kMaxSkinBindCount, "too many skin influences");
    auto* binding = section.CreateSkinBinding();
    for (auto& v : influences) {
      auto& pair = Items(v);
      binding->AddBinding(Int(pair[0]), Float(pair[1]));
    }
  }
  for (const auto& v : Items(f[1])) {
    auto& matrix = section.AddInverseBindMatrix();
    auto& values = Items(v);
    for (size_t i = 0; i < 12; i++)
      matrix[i / 4][i % 4] = Float(values[i]);
  }
}
void ProduceSkin(binary::ChirpBinarySkin& section, Section& output) {
  Tuple bindings, matrices;
  for (auto& binding : section.GetBindings()) {
    Tuple pairs;
    for (size_t i = 0; i < binding->GetBindingCount(); i++)
      pairs.push_back(Group(binding->GetIndices()[i], binding->GetWeights()[i]));
    bindings.push_back(Group(pairs));
  }
  for (auto& matrix : section.GetInverseBindMatrices())
    matrices.push_back(Matrix(matrix));
  AddRow(output, Fields(bindings, matrices));
}
} // namespace retro
