#include "Sections.hpp"

#include <limits>
#include <map>

namespace retro {
namespace {

Value WriteStageColors(gx::material::ColorComponent& colors, u32 stageIndex) {
  Tuple registers;
  Tuple konstColors;
  Tuple swapTables;
  for (u32 i = 0; i < 4; ++i) {
    registers.push_back(
        WriteColor(*colors.GetTevRegColor(stageIndex, static_cast< gx::TevRegId >(i))));
    konstColors.push_back(
        WriteColor(*colors.GetTevKonstColor(stageIndex, static_cast< gx::TevKColorId >(i))));
    const auto& table = *colors.GetTevSwapTable(stageIndex, static_cast< gx::TevSwapSel >(i));
    swapTables.push_back(MakeTuple(table[0], table[1], table[2], table[3]));
  }

  return MakeTuple(*colors.GetTevKonstColorSel(stageIndex), *colors.GetTevKonstAlphaSel(stageIndex),
                   *colors.GetTevKonstSwapSel(stageIndex), *colors.GetTevTexSwapSel(stageIndex),
                   registers, konstColors, swapTables);
}

Tuple WriteTevStages(gx::material::Material& material) {
  Tuple stages;
  for (u32 i = 0; i < material.GetTevStageCount(); ++i) {
    const auto& stage = *material.GetCombinerComponent().GetTevStage(i);
    const auto& color = stage.m_colorCombiner;
    const auto& alpha = stage.m_alphaCombiner;
    const auto& order = stage.m_tevOrder;
    const Value colorCombiner = MakeTuple(
        color.m_colorArgA, color.m_colorArgB, color.m_colorArgC, color.m_colorArgD, color.m_colorOp,
        color.m_colorBias, color.m_colorScale, color.m_colorClamp, color.m_colorOutReg);
    const Value alphaCombiner = MakeTuple(
        alpha.m_alphaArgA, alpha.m_alphaArgB, alpha.m_alphaArgC, alpha.m_alphaArgD, alpha.m_alphaOp,
        alpha.m_alphaBias, alpha.m_alphaScale, alpha.m_alphaClamp, alpha.m_alphaOutReg);
    const Value textureOrder = MakeTuple(order.m_texCoordId, order.m_texMapId, order.m_channelId);
    stages.push_back(MakeTuple(colorCombiner, alphaCombiner, textureOrder,
                               WriteStageColors(material.GetColorComponent(), i)));
  }
  return stages;
}

Tuple WriteLightChannels(gx::material::LightingComponent& lighting) {
  Tuple channels;
  for (unsigned i = 0; i <= std::numeric_limits< u8 >::max(); ++i) {
    const auto id = static_cast< gx::ChannelId >(i);
    const auto* channel = lighting.GetLightChannel(id);
    if (!channel) {
      continue;
    }

    const Value ambient =
        MakeTuple(WriteColor(channel->m_ambientColors[0]), WriteColor(channel->m_ambientColors[1]));
    const Value material = MakeTuple(WriteColor(channel->m_materialColors[0]),
                                     WriteColor(channel->m_materialColors[1]));
    channels.push_back(MakeTuple(id, channel->m_ambientColorSrc, channel->m_materialColorSrc,
                                 channel->m_lightMask, channel->m_diffuseFunc,
                                 channel->m_attenuationFunc, ambient, material));
  }
  return channels;
}

Tuple WriteIndirectStages(gx::material::IndirectTexComponent& indirect) {
  Tuple stages;
  for (u32 tevIndex = 0; tevIndex < static_cast< u32 >(gx::TevStageId::TevStage_Max); ++tevIndex) {
    for (u32 indirectIndex = 0;
         indirectIndex < static_cast< u32 >(gx::IndTexStageId::IndTexStage_Max); ++indirectIndex) {
      auto* stage = indirect.GetIndirectTexStage(tevIndex, indirectIndex);
      if (!stage) {
        continue;
      }

      stages.push_back(
          MakeTuple(tevIndex, indirectIndex, stage->GetIndTexFormat(), stage->GetIndTexBiasSel(),
                    stage->GetIndTexMtxSel(), stage->GetIndTexWrapS(), stage->GetIndTexWrapT(),
                    stage->GetIndTexAddPrev(), stage->GetIndTexLodEnabled(),
                    stage->GetIndTexAlphaSel(), stage->GetIndTexCoordId(), stage->GetIndTexMapId(),
                    stage->GetIndTexCoordScaleS(), stage->GetIndTexCoordScaleT(),
                    stage->GetIndTexMtxScaleExponent(), WriteMatrix(stage->GetIndTexMtx())));
    }
  }
  return stages;
}

Value WritePixelEngine(gx::material::PixelEngineComponent& pixelEngine) {
  const auto& alpha = pixelEngine.GetAlphaCompare();
  const Value alphaCompare =
      MakeTuple(alpha.m_compareA, alpha.m_refA, alpha.m_operation, alpha.m_compareB, alpha.m_refB);

  const auto& blend = pixelEngine.GetBlendMode();
  const Value blendMode =
      MakeTuple(blend.m_blendType, blend.m_srcFactor, blend.m_dstFactor, blend.m_operation);

  const auto& fog = pixelEngine.GetFog();
  Tuple rangeAdjustment;
  for (auto value : fog.m_rangeAdjustValues) {
    rangeAdjustment.push_back(MakeValue(value));
  }
  const Value fogState = MakeTuple(fog.m_type, fog.m_startZ, fog.m_endZ, fog.m_nearZ, fog.m_farZ,
                                   WriteColor(fog.m_color), fog.m_rangeAdjustEnabled,
                                   fog.m_rangeAdjustCenter, rangeAdjustment);

  const auto& depth = pixelEngine.GetZMode();
  const Value zMode =
      MakeTuple(depth.m_enabled, depth.m_compareFunc, depth.m_allowUpdates, depth.m_zCompLoc);
  return MakeTuple(pixelEngine.GetColorWritesEnabled(), pixelEngine.GetAlphaWritesEnabled(),
                   pixelEngine.GetDitheringEnabled(), pixelEngine.GetCullMode(), alphaCompare,
                   blendMode, fogState, zMode);
}

} // namespace

void ProduceMaterials(binary::ChirpBinaryMaterials& section, Section& output) {
  std::map< std::string, gx::material::Material* > materials;
  for (const auto& [name, material] : section.GetMaterials()) {
    materials.emplace(name, material.get());
  }

  for (const auto& [name, material] : materials) {
    auto& textures = material->GetTextureComponent();
    Tuple textureNames;
    for (u32 i = 0; i < textures.GetTextureCount(); ++i) {
      textureNames.push_back(MakeValue(textures.GetTexture(i)));
    }

    Tuple generators;
    for (u32 i = 0; i < textures.GetTexCoordGenCount(); ++i) {
      const auto& [type, source, matrix] = *textures.GetTexCoordGen(i);
      generators.push_back(MakeTuple(type, source, matrix));
    }

    Tuple matrices;
    for (u32 i = 0; i < textures.GetTexCoordMatrixCount(); ++i) {
      const auto& [type, matrix] = *textures.GetTexCoordMatrix(i);
      matrices.push_back(MakeTuple(type, WriteMatrix(matrix)));
    }

    AddRow(output, MakeFields(name, WriteTevStages(*material), textureNames, generators, matrices,
                              WriteLightChannels(material->GetLightingComponent()),
                              WriteIndirectStages(material->GetIndirectTexComponent()),
                              WritePixelEngine(material->GetPixelEngineComponent())));
  }
}

} // namespace retro
