#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <limits>
#include <vector>

namespace Engine {

/// Version 7 PRISM NDF payload shared by serialized materials and the renderer.
/// Residual samples use a 128x128 row-major grid; scene loading migrates version 1 64x64 payloads.
inline constexpr uint32_t PrismNdfGridSize = 128;
inline constexpr uint32_t PrismNdfDegree = 8;
inline constexpr uint32_t PrismNdfCoefficientCount = 45;
inline constexpr uint32_t PrismNdfSampleCount = PrismNdfGridSize * PrismNdfGridSize;
inline constexpr uint32_t PrismNdfDataVersion = 7;
inline constexpr std::array<uint32_t, 3> PrismIblSampleCounts{128, 512, 2048};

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
  bool horizonFade = true;             ///< Attenuates the signed residual as NoV approaches zero.
  bool mipmappedResiduals = true;      ///< Uses screen-space gradients to select signed-residual mip levels.
  bool equalAngleResiduals = true;     ///< Remaps only the residual lookup radius to equal angular steps.
  bool filterDecodedNdf = false;       ///< Applies disk-aware smoothing to the selected reconstructed distribution.
  std::array<float, 2> centerOffset{}; ///< Source disk translation for non-destructive directional centering.
  bool forceIsotropic = false;         ///< Azimuthally averages the selected reconstruction before rendering.
  float ringFilterStrength = 0.0F;     ///< Blend with a disk filter only across a detected concentric ring, in [0,1].
  float singleLobeStrength = 0.0F;     ///< Blend with a smooth fit to the central reflection lobe, in [0,1].
  bool preserveSingleLobeProfile = false; ///< Limit outward rebounds instead of fitting a Gaussian when isotropic.
  bool filterPixelFootprint = false;   ///< Integrates the complete NDF over the direct-light pixel footprint.
  uint32_t iblSampleCount = PrismIblSampleCounts.front(); ///< Projected-disk samples for PRISM specular IBL.
  [[nodiscard]] auto UsesCookedDistribution() const noexcept -> bool {
    return filterDecodedNdf || ringFilterStrength > 0.0F || singleLobeStrength > 0.0F || filterPixelFootprint ||
           forceIsotropic || centerOffset[0] != 0.0F || centerOffset[1] != 0.0F;
  }
  auto operator==(const PrismNdfData& other) const noexcept -> bool = default;
};

/// Checks the common serialized and programmatic storage contract before CPU or GPU evaluation.
inline auto HasValidPrismNdfStorage(const PrismNdfData& data) noexcept -> bool {
  if (data.residuals.size() != PrismNdfSampleCount || !std::isfinite(data.normalization) ||
      data.normalization <= 0.0F) {
    return false;
  }
  if (std::ranges::find(PrismIblSampleCounts, data.iblSampleCount) == PrismIblSampleCounts.end()) {
    return false;
  }
  if (!std::isfinite(data.ringFilterStrength) || data.ringFilterStrength < 0.0F || data.ringFilterStrength > 1.0F) {
    return false;
  }
  if (!std::isfinite(data.singleLobeStrength) || data.singleLobeStrength < 0.0F || data.singleLobeStrength > 1.0F) {
    return false;
  }
  if (!std::isfinite(data.centerOffset[0]) || !std::isfinite(data.centerOffset[1]) ||
      std::abs(data.centerOffset[0]) > 1.0F || std::abs(data.centerOffset[1]) > 1.0F) {
    return false;
  }
  double basisBound = 0.0;
  for (const float coefficient : data.zernikeCoefficients) {
    if (!std::isfinite(coefficient)) {
      return false;
    }
    basisBound += std::abs(static_cast<double>(coefficient));
  }
  double residualBound = 0.0;
  for (const float residual : data.residuals) {
    if (!std::isfinite(residual)) {
      return false;
    }
    residualBound = (std::max)(residualBound, std::abs(static_cast<double>(residual)));
  }
  // Leave headroom for intermediate arithmetic when constructing mip levels and evaluating the basis.
  constexpr double maxWorkingValue = static_cast<double>((std::numeric_limits<float>::max)()) / 8.0;
  return (basisBound + residualBound) * (std::max)(1.0, static_cast<double>(data.normalization)) < maxWorkingValue;
}

} // namespace Engine
