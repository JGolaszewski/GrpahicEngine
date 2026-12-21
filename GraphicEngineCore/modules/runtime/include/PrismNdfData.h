#pragma once

#include <array>
#include <cstdint>
#include <vector>

namespace Engine {

/// Version 3 PRISM NDF payload shared by serialized materials and the renderer.
/// Residual samples use a 128x128 row-major grid; scene loading migrates version 1 64x64 payloads.
inline constexpr uint32_t PrismNdfGridSize = 128;
inline constexpr uint32_t PrismNdfDegree = 8;
inline constexpr uint32_t PrismNdfCoefficientCount = 45;
inline constexpr uint32_t PrismNdfSampleCount = PrismNdfGridSize * PrismNdfGridSize;
inline constexpr uint32_t PrismNdfDataVersion = 3;

enum class PrismNdfResidualFilter : uint8_t { Bilinear = 0, QuinticUv = 1 };

/// CPU render payload. Residuals are heap-backed signed row-major samples over the unit disk.
/// A valid payload contains exactly PrismNdfSampleCount residuals; the default payload is empty.
struct PrismNdfData {
  std::array<float, PrismNdfCoefficientCount> zernikeCoefficients{};
  std::vector<float> residuals;
  float normalization = 1.0F;
  bool baseNonnegative = false; ///< Clamp the coefficient polynomial before adding residuals (PRISM v1.1 semantics).
  bool residualsEnabled = true; ///< Whether rendering adds the signed residual grid to the coefficient basis.
  PrismNdfResidualFilter residualFilter = PrismNdfResidualFilter::Bilinear;
  bool horizonFade = true;         ///< Attenuates the signed residual as NoV approaches zero.
  bool mipmappedResiduals = true;  ///< Uses screen-space gradients to select signed-residual mip levels.
  bool equalAngleResiduals = true; ///< Remaps only the residual lookup radius to equal angular steps.
  bool filterDecodedNdf = false;  ///< Applies disk-aware smoothing to the selected reconstructed distribution.
  auto operator==(const PrismNdfData& other) const noexcept -> bool = default;
};

} // namespace Engine
