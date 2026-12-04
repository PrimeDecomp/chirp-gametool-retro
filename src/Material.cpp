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

math::ChirpMatrix3x4 ReadMatrix(const Value& value) {
  const auto& elements = AsTuple(value);
  math::ChirpMatrix3x4 matrix;
  for (unsigned row = 0; row < 3; ++row) {
    for (unsigned col = 0; col < 4; ++col) {
      matrix[row][col] = AsFloat(elements.at(row * 4 + col));
    }
  }
  return matrix;
}

template < typename Component, typename Color >
Color ReadColor(const Value& value) {
  const auto& rgba = AsTuple(value);
  return {static_cast< Component >(AsInteger(rgba.at(0))),
          static_cast< Component >(AsInteger(rgba.at(1))),
          static_cast< Component >(AsInteger(rgba.at(2))),
          static_cast< Component >(AsInteger(rgba.at(3)))};
}

void ReadStage(gx::material::Material& material, const Tuple& row) {
  auto index = material.GetTevStageCount();
  auto* stage = material.GetCombinerComponent().AddTevStage();
  Require(stage, "material exceeds the GX TEV stage limit");
  const auto& color = AsTuple(row.at(0));
  const auto& alpha = AsTuple(row.at(1));
  const auto& order = AsTuple(row.at(2));
  stage->m_colorCombiner = {AsEnum< gx::TevColorArg >(color.at(0), "TevColorArg"),
                            AsEnum< gx::TevColorArg >(color.at(1), "TevColorArg"),
                            AsEnum< gx::TevColorArg >(color.at(2), "TevColorArg"),
                            AsEnum< gx::TevColorArg >(color.at(3), "TevColorArg"),
                            AsEnum< gx::TevOp >(color.at(4), "TevOp"),
                            AsEnum< gx::TevBias >(color.at(5), "TevBias"),
                            AsEnum< gx::TevScale >(color.at(6), "TevScale"),
                            AsBool(color.at(7)),
                            AsEnum< gx::TevRegId >(color.at(8), "TevRegId")};
  stage->m_alphaCombiner = {AsEnum< gx::TevAlphaArg >(alpha.at(0), "TevAlphaArg"),
                            AsEnum< gx::TevAlphaArg >(alpha.at(1), "TevAlphaArg"),
                            AsEnum< gx::TevAlphaArg >(alpha.at(2), "TevAlphaArg"),
                            AsEnum< gx::TevAlphaArg >(alpha.at(3), "TevAlphaArg"),
                            AsEnum< gx::TevOp >(alpha.at(4), "TevOp"),
                            AsEnum< gx::TevBias >(alpha.at(5), "TevBias"),
                            AsEnum< gx::TevScale >(alpha.at(6), "TevScale"),
                            AsBool(alpha.at(7)),
                            AsEnum< gx::TevRegId >(alpha.at(8), "TevRegId")};
  stage->m_tevOrder = {AsEnum< gx::TexCoordId >(order.at(0), "TexCoordId"),
                       AsEnum< gx::TexMapId >(order.at(1), "TexMapId"),
                       AsEnum< gx::ChannelId >(order.at(2), "ChannelId")};
  const auto& selectors = AsTuple(row.at(3));
  auto& colors = material.GetColorComponent();
  *colors.GetTevKonstColorSel(index) = AsEnum< gx::TevKColorSel >(selectors.at(0), "TevKColorSel");
  *colors.GetTevKonstAlphaSel(index) = AsEnum< gx::TevKAlphaSel >(selectors.at(1), "TevKAlphaSel");
  *colors.GetTevKonstSwapSel(index) = AsEnum< gx::TevSwapSel >(selectors.at(2), "TevSwapSel");
  *colors.GetTevTexSwapSel(index) = AsEnum< gx::TevSwapSel >(selectors.at(3), "TevSwapSel");
  const auto& registers = AsTuple(selectors.at(4));
  const auto& konst = AsTuple(selectors.at(5));
  const auto& swaps = AsTuple(selectors.at(6));
  for (u32 i = 0; i < 4; ++i) {
    *colors.GetTevRegColor(index, static_cast< gx::TevRegId >(i)) =
        ReadColor< s16, math::ChirpColorS10 >(registers.at(i));
    *colors.GetTevKonstColor(index, static_cast< gx::TevKColorId >(i)) =
        ReadColor< u8, math::ChirpColor >(konst.at(i));
    auto& table = *colors.GetTevSwapTable(index, static_cast< gx::TevSwapSel >(i));
    const auto& swizzle = AsTuple(swaps.at(i));
    for (u32 channel = 0; channel < table.size(); ++channel) {
      table[channel] = AsEnum< gx::TevColorChan >(swizzle.at(channel), "TevColorChan");
    }
  }
}

void ReadTextures(gx::material::TextureComponent& textures, const Tuple& row) {
  for (const auto& name : AsTuple(row.at(2))) {
    textures.AppendTexture(AsString(name));
  }
  for (const auto& value : AsTuple(row.at(3))) {
    const auto& generator = AsTuple(value);
    auto* destination = textures.AddTexCoordGen();
    Require(destination, "material exceeds the GX texture generator limit");
    *destination = {AsEnum< gx::TexGenType >(generator.at(0), "TexGenType"),
                    AsEnum< gx::TexGenSrc >(generator.at(1), "TexGenSrc"),
                    AsEnum< gx::TexMtx >(generator.at(2), "TexMtx")};
  }
  for (const auto& value : AsTuple(row.at(4))) {
    const auto& matrix = AsTuple(value);
    auto* destination = textures.AddTexCoordMatrix();
    Require(destination, "material exceeds the GX texture matrix limit");
    *destination = {AsEnum< gx::TexMtxType >(matrix.at(0), "TexMtxType"), ReadMatrix(matrix.at(1))};
  }
}

void ReadLight(gx::material::LightingComponent& lighting, const Tuple& row) {
  auto* channel = lighting.AddChannel(AsEnum< gx::ChannelId >(row.at(0), "ChannelId"));
  Require(channel, "duplicate CMAT light channel");
  channel->m_ambientColorSrc = AsEnum< gx::ColorSrc >(row.at(1), "ColorSrc");
  channel->m_materialColorSrc = AsEnum< gx::ColorSrc >(row.at(2), "ColorSrc");
  channel->m_lightMask = static_cast< u8 >(AsInteger(row.at(3)));
  channel->m_diffuseFunc = AsEnum< gx::DiffuseFn >(row.at(4), "DiffuseFn");
  channel->m_attenuationFunc = AsEnum< gx::AttenuationFn >(row.at(5), "AttenuationFn");
  for (u32 i = 0; i < channel->m_ambientColors.size(); ++i) {
    channel->m_ambientColors[i] = ReadColor< u8, math::ChirpColor >(AsTuple(row.at(6)).at(i));
    channel->m_materialColors[i] = ReadColor< u8, math::ChirpColor >(AsTuple(row.at(7)).at(i));
  }
}

void ReadIndirect(gx::material::IndirectTexComponent& indirect, const Tuple& row) {
  auto* stage = indirect.AddIndirectTexStage(static_cast< u32 >(AsInteger(row.at(0))),
                                             static_cast< u32 >(AsInteger(row.at(1))));
  Require(stage, "duplicate or invalid indirect texture stage index");
  stage->GetIndTexFormat() = AsEnum< gx::IndTexFormat >(row.at(2), "IndTexFormat");
  stage->GetIndTexBiasSel() = AsEnum< gx::IndTexBiasSel >(row.at(3), "IndTexBiasSel");
  stage->GetIndTexMtxSel() = AsEnum< gx::IndTexMtxId >(row.at(4), "IndTexMtxId");
  stage->GetIndTexWrapS() = AsEnum< gx::IndTexWrap >(row.at(5), "IndTexWrap");
  stage->GetIndTexWrapT() = AsEnum< gx::IndTexWrap >(row.at(6), "IndTexWrap");
  stage->GetIndTexAddPrev() = AsBool(row.at(7));
  stage->GetIndTexLodEnabled() = AsBool(row.at(8));
  stage->GetIndTexAlphaSel() = AsEnum< gx::IndTexAlphaSel >(row.at(9), "IndTexAlphaSel");
  stage->GetIndTexCoordId() = AsEnum< gx::TexCoordId >(row.at(10), "TexCoordId");
  stage->GetIndTexMapId() = AsEnum< gx::TexMapId >(row.at(11), "TexMapId");
  stage->GetIndTexCoordScaleS() = AsEnum< gx::IndTexScale >(row.at(12), "IndTexScale");
  stage->GetIndTexCoordScaleT() = AsEnum< gx::IndTexScale >(row.at(13), "IndTexScale");
  stage->GetIndTexMtxScaleExponent() = static_cast< s8 >(AsInteger(row.at(14)));
  stage->GetIndTexMtx() = ReadMatrix(row.at(15));
}

void ReadPixelEngine(gx::material::PixelEngineComponent& pixel, const Tuple& row) {
  pixel.GetColorWritesEnabled() = AsBool(row.at(0));
  pixel.GetAlphaWritesEnabled() = AsBool(row.at(1));
  pixel.GetDitheringEnabled() = AsBool(row.at(2));
  pixel.GetCullMode() = AsEnum< gx::CullMode >(row.at(3), "CullMode");
  const auto& alpha = AsTuple(row.at(4));
  pixel.GetAlphaCompare() = {
      AsEnum< gx::Compare >(alpha.at(0), "Compare"), static_cast< u8 >(AsInteger(alpha.at(1))),
      AsEnum< gx::LogicOp >(alpha.at(2), "LogicOp"), AsEnum< gx::Compare >(alpha.at(3), "Compare"),
      static_cast< u8 >(AsInteger(alpha.at(4)))};
  const auto& blend = AsTuple(row.at(5));
  pixel.GetBlendMode() = {AsEnum< gx::BlendMode >(blend.at(0), "GXBlendMode"),
                          AsEnum< gx::BlendFactor >(blend.at(1), "BlendFactor"),
                          AsEnum< gx::BlendFactor >(blend.at(2), "BlendFactor"),
                          AsEnum< gx::LogicOp >(blend.at(3), "LogicOp")};
  const auto& fog = AsTuple(row.at(6));
  auto& target = pixel.GetFog();
  target.m_type = AsEnum< gx::FogType >(fog.at(0), "FogType");
  target.m_startZ = AsFloat(fog.at(1));
  target.m_endZ = AsFloat(fog.at(2));
  target.m_nearZ = AsFloat(fog.at(3));
  target.m_farZ = AsFloat(fog.at(4));
  target.m_color = ReadColor< u8, math::ChirpColor >(fog.at(5));
  target.m_rangeAdjustEnabled = AsBool(fog.at(6));
  target.m_rangeAdjustCenter = static_cast< u16 >(AsInteger(fog.at(7)));
  const auto& adjustments = AsTuple(fog.at(8));
  for (size_t i = 0; i < std::size(target.m_rangeAdjustValues); ++i) {
    target.m_rangeAdjustValues[i] = static_cast< u16 >(AsInteger(adjustments.at(i)));
  }
  const auto& depth = AsTuple(row.at(7));
  pixel.GetZMode() = {AsBool(depth.at(0)), AsEnum< gx::Compare >(depth.at(1), "Compare"),
                      AsBool(depth.at(2)), AsBool(depth.at(3))};
}

} // namespace

void ConsumeMaterials(binary::ChirpBinaryMaterials& section, const Section& input) {
  for (const auto& entry : input.mRows) {
    const auto& row = entry.mFields;
    auto* material = section.CreateMaterial(AsString(row.at(0)));
    Require(material, "duplicate CMAT material name");
    const auto& stages = AsTuple(row.at(1));
    Require(!stages.empty(), "CMAT requires at least one TEV stage per material");
    for (const auto& stage : stages) {
      ReadStage(*material, AsTuple(stage));
    }
    ReadTextures(material->GetTextureComponent(), row);
    for (const auto& light : AsTuple(row.at(5))) {
      ReadLight(material->GetLightingComponent(), AsTuple(light));
    }
    for (const auto& indirect : AsTuple(row.at(6))) {
      ReadIndirect(material->GetIndirectTexComponent(), AsTuple(indirect));
    }
    ReadPixelEngine(material->GetPixelEngineComponent(), AsTuple(row.at(7)));
  }
}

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
