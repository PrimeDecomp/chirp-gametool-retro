#include "Sections.hpp"

namespace retro {
namespace {
Value StageColors(gx::material::ColorComponent& comp, u32 stage) {
  Tuple regs, konst, swaps;
  for (u32 i = 0; i < 4; i++) {
    regs.push_back(Color(*comp.GetTevRegColor(stage, static_cast< gx::TevRegId >(i))));
    konst.push_back(Color(*comp.GetTevKonstColor(stage, static_cast< gx::TevKColorId >(i))));
    auto& t = *comp.GetTevSwapTable(stage, static_cast< gx::TevSwapSel >(i));
    swaps.push_back(Group(t[0], t[1], t[2], t[3]));
  }
  return Group(*comp.GetTevKonstColorSel(stage), *comp.GetTevKonstAlphaSel(stage),
               *comp.GetTevKonstSwapSel(stage), *comp.GetTevTexSwapSel(stage), regs, konst, swaps);
}
Value Pixel(gx::material::PixelEngineComponent& pe) {
  auto& a = pe.GetAlphaCompare();
  auto& b = pe.GetBlendMode();
  auto& f = pe.GetFog();
  auto& z = pe.GetZMode();
  Tuple adjustment;
  for (auto value : f.m_rangeAdjustValues)
    adjustment.push_back(V(value));
  return Group(pe.GetColorWritesEnabled(), pe.GetAlphaWritesEnabled(), pe.GetDitheringEnabled(),
               pe.GetCullMode(),
               Group(a.m_compareA, a.m_refA, a.m_operation, a.m_compareB, a.m_refB),
               Group(b.m_blendType, b.m_srcFactor, b.m_dstFactor, b.m_operation),
               Group(f.m_type, f.m_startZ, f.m_endZ, f.m_nearZ, f.m_farZ, Color(f.m_color),
                     f.m_rangeAdjustEnabled, f.m_rangeAdjustCenter, adjustment),
               Group(z.m_enabled, z.m_compareFunc, z.m_allowUpdates, z.m_zCompLoc));
}
} // namespace
void ProduceMaterials(binary::ChirpBinaryMaterials& section, Section& output) {
  std::map< std::string, gx::material::Material* > materials;
  for (auto& [key, mat] : section.GetMaterials())
    materials.emplace(key, mat.get());
  for (auto& [key, mat] : materials) {
    Tuple stages, names, gens, matrices, lights, indirect;
    for (u32 i = 0; i < mat->GetTevStageCount(); i++) {
      const auto& stage = *mat->GetCombinerComponent().GetTevStage(i);
      const auto& c = stage.m_colorCombiner;
      const auto& a = stage.m_alphaCombiner;
      const auto& o = stage.m_tevOrder;
      stages.push_back(
          Group(Group(c.m_colorArgA, c.m_colorArgB, c.m_colorArgC, c.m_colorArgD, c.m_colorOp,
                      c.m_colorBias, c.m_colorScale, c.m_colorClamp, c.m_colorOutReg),
                Group(a.m_alphaArgA, a.m_alphaArgB, a.m_alphaArgC, a.m_alphaArgD, a.m_alphaOp,
                      a.m_alphaBias, a.m_alphaScale, a.m_alphaClamp, a.m_alphaOutReg),
                Group(o.m_texCoordId, o.m_texMapId, o.m_channelId),
                StageColors(mat->GetColorComponent(), i)));
    }
    auto& tex = mat->GetTextureComponent();
    for (u32 i = 0; i < tex.GetTextureCount(); i++)
      names.push_back(V(tex.GetTexture(i)));
    for (u32 i = 0; i < tex.GetTexCoordGenCount(); i++) {
      auto& [type, src, mtx] = *tex.GetTexCoordGen(i);
      gens.push_back(Group(type, src, mtx));
    }
    for (u32 i = 0; i < tex.GetTexCoordMatrixCount(); i++) {
      auto& [type, mtx] = *tex.GetTexCoordMatrix(i);
      matrices.push_back(Group(type, Matrix(mtx)));
    }
    for (unsigned i = 0; i <= 255; i++) {
      auto id = static_cast< gx::ChannelId >(i);
      auto* l = mat->GetLightingComponent().GetLightChannel(id);
      if (l)
        lights.push_back(Group(
            id, l->m_ambientColorSrc, l->m_materialColorSrc, l->m_lightMask, l->m_diffuseFunc,
            l->m_attenuationFunc, Group(Color(l->m_ambientColors[0]), Color(l->m_ambientColors[1])),
            Group(Color(l->m_materialColors[0]), Color(l->m_materialColors[1]))));
    }
    for (u32 i = 0; i < static_cast< u32 >(gx::TevStageId::TevStage_Max); i++)
      for (u32 j = 0; j < static_cast< u32 >(gx::IndTexStageId::IndTexStage_Max); j++) {
        auto* t = mat->GetIndirectTexComponent().GetIndirectTexStage(i, j);
        if (!t)
          continue;
        indirect.push_back(Group(i, j, t->GetIndTexFormat(), t->GetIndTexBiasSel(),
                                 t->GetIndTexMtxSel(), t->GetIndTexWrapS(), t->GetIndTexWrapT(),
                                 t->GetIndTexAddPrev(), t->GetIndTexLodEnabled(),
                                 t->GetIndTexAlphaSel(), t->GetIndTexCoordId(), t->GetIndTexMapId(),
                                 t->GetIndTexCoordScaleS(), t->GetIndTexCoordScaleT(),
                                 t->GetIndTexMtxScaleExponent(), Matrix(t->GetIndTexMtx())));
      }
    AddRow(output, Fields(key, stages, names, gens, matrices, lights, indirect,
                          Pixel(mat->GetPixelEngineComponent())));
  }
}
} // namespace retro
