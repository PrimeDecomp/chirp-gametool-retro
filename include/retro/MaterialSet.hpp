#pragma once

#include "libchirp-text/ChirpTextDocument.hpp"
#include "retro/AssetPools.hpp"

namespace retro {
struct STevSetup {
  chirp::text::ChirpTextDocument::Row material;
};

enum class EUVAnimationMode : u32 {
  ViewRelativeProjectionNoTranslation,
  ViewRelativeProjection,
  UVScroll,
  UVRotation,
  HorizontalFilmstrip,
  VerticalFilmstrip,
  ModelRelativeProjection,
  CylinderEnvironment
};

struct SUVAnimation {
  std::string name;
  EUVAnimationMode mode;
  std::vector< float > parameters;
};

struct SUVSlot {
  chirp::gx::TexGenType type;
  chirp::gx::TexGenSrc source;
  std::optional< u8 > animationIndex;
};

struct SVertexFormat {
  chirp::gx::VtxComponentSize size;
  chirp::gx::VtxComponentType type;
  u8 fractionalBits;
};

struct SVatAttribute {
  chirp::gx::VtxAttribute attribute;
  chirp::gx::VtxAttributeType descriptor;
  std::optional< SVertexFormat > format;
};

struct SMaterialBinding {
  std::shared_ptr< const STevSetup > setup;
  std::vector< std::shared_ptr< const std::string > > textures;
  std::vector< SVatAttribute > vat;
  std::vector< SUVAnimation > animations;
  std::vector< SUVSlot > uvSlots;
};

using MaterialSet = std::vector< std::shared_ptr< const SMaterialBinding > >;
MaterialSet LoadMaterialSet(const std::filesystem::path& path,
                            const std::filesystem::path& projectRoot, SAssetPools& pools,
                            std::vector< std::string >* labels = nullptr);
} // namespace retro
