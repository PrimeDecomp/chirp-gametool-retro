#pragma once

#include "libchirp-text/ChirpTextDocument.hpp"
#include "retro/AssetPools.hpp"

namespace retro {
struct STevSetup {
  chirp::text::ChirpTextDocument::Row material;
};

struct STexCoordGen {
  chirp::gx::TexGenType type;
  chirp::gx::TexGenSrc source;
  chirp::gx::TexMtx matrix;
  bool normalize;
  u8 postMatrix;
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
  std::vector< STexCoordGen > tcg;
};

using MaterialSet = std::vector< std::shared_ptr< const SMaterialBinding > >;
MaterialSet LoadMaterialSet(const std::filesystem::path& path,
                            const std::filesystem::path& projectRoot, SAssetPools& pools);
} // namespace retro
