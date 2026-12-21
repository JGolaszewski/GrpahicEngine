#pragma once

#include "rendering/include/renderer/PrismNdfMath.h"
#include "runtime/include/PrismNdfData.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <ranges>
#include <span>
#include <string>
#include <utility>
#include <vector>

namespace Engine::Runtime::Detail {
namespace {

inline auto SampleCenteredGrid(std::span<const float> grid, double x, double y) -> float {
  const double pixelX = (x + 1.0) * 0.5 * static_cast<double>(PrismNdfGridSize - 1);
  const double pixelY = (y + 1.0) * 0.5 * static_cast<double>(PrismNdfGridSize - 1);
  const int x0 = static_cast<int>(std::floor(pixelX));
  const int y0 = static_cast<int>(std::floor(pixelY));
  const double fx = pixelX - x0;
  const double fy = pixelY - y0;
  const auto at = [grid](int column, int row) {
    if (column < 0 || row < 0 || column >= static_cast<int>(PrismNdfGridSize) ||
        row >= static_cast<int>(PrismNdfGridSize)) {
      return 0.0;
    }
    return static_cast<double>(grid[static_cast<size_t>(row) * PrismNdfGridSize + static_cast<size_t>(column)]);
  };
  const double top = std::lerp(at(x0, y0), at(x0 + 1, y0), fx);
  const double bottom = std::lerp(at(x0, y0 + 1), at(x0 + 1, y0 + 1), fx);
  return static_cast<float>(std::lerp(top, bottom, fy));
}

} // namespace

/// Builds the v1.1 component payload directly and verifies it against the decoder's compatibility grid.
inline auto BuildPrismNdfPayloadFromComponents(std::span<const float> coefficients, std::span<const float> residual,
                                               std::span<const float> compatibilityGrid, bool recenterDirectional,
                                               PrismNdfData& output, std::vector<float>& reconstructedOutput,
                                               std::string& error) -> bool {
  error.clear();
  if (coefficients.size() != PrismNdfCoefficientCount || residual.size() != PrismNdfSampleCount ||
      compatibilityGrid.size() != PrismNdfSampleCount) {
    error = "PRISM v1.1 component output has an unexpected sample count";
    return false;
  }
  const auto isFinite = [](std::span<const float> values) {
    return std::ranges::all_of(values, [](float value) { return std::isfinite(value); });
  };
  if (!isFinite(coefficients) || !isFinite(residual) || !isFinite(compatibilityGrid)) {
    error = "PRISM v1.1 component output contains a non-finite value";
    return false;
  }

  PrismNdfData result;
  result.baseNonnegative = true;
  std::ranges::copy(coefficients, result.zernikeCoefficients.begin());
  result.residuals.assign(residual.begin(), residual.end());
  std::vector<float> reconstructed(PrismNdfSampleCount, 0.0F);
  std::vector<float> base(PrismNdfSampleCount, 0.0F);
  double mass = 0.0;
  double centroidX = 0.0;
  double centroidY = 0.0;
  for (uint32_t row = 0; row < PrismNdfGridSize; ++row) {
    const double y = 2.0 * static_cast<double>(row) / static_cast<double>(PrismNdfGridSize - 1) - 1.0;
    for (uint32_t column = 0; column < PrismNdfGridSize; ++column) {
      const double x = 2.0 * static_cast<double>(column) / static_cast<double>(PrismNdfGridSize - 1) - 1.0;
      const size_t index = static_cast<size_t>(row) * PrismNdfGridSize + column;
      if (x * x + y * y > 1.0) {
        result.residuals[index] = 0.0F;
        continue;
      }
      double polynomial = 0.0;
      for (uint32_t coefficient = 0; coefficient < PrismNdfCoefficientCount; ++coefficient) {
        polynomial += static_cast<double>(coefficients[coefficient]) *
                      Renderer::EvaluatePrismZernikeBasis(coefficient, x, y);
      }
      base[index] = static_cast<float>((std::max)(0.0, polynomial));
      reconstructed[index] = (std::max)(0.0F, base[index] + residual[index]);
      mass += reconstructed[index];
      centroidX += reconstructed[index] * x;
      centroidY += reconstructed[index] * y;
    }
  }
  constexpr float reconstructionTolerance = 1.0e-5F;
  for (size_t index = 0; index < reconstructed.size(); ++index) {
    if (std::abs(reconstructed[index] - compatibilityGrid[index]) >
        reconstructionTolerance * (1.0F + std::abs(compatibilityGrid[index]))) {
      error = "PRISM decoder component outputs do not reconstruct ndf_grid_flat within tolerance";
      return false;
    }
  }

  if (recenterDirectional) {
    // The recentered residual is encoded at the same disk coordinates as the
    // coefficient basis. Equal-angle residual remapping would sample it at a
    // different radius in the renderer and undo that reconstruction.
    result.equalAngleResiduals = false;
    if (!std::isfinite(mass) || mass <= 1.0e-12) {
      error = "PRISM directional NDF has no positive in-disk energy to recenter";
      return false;
    }
    centroidX /= mass;
    centroidY /= mass;
    std::vector<float> recentered(PrismNdfSampleCount, 0.0F);
    for (uint32_t row = 0; row < PrismNdfGridSize; ++row) {
      const double y = 2.0 * static_cast<double>(row) / static_cast<double>(PrismNdfGridSize - 1) - 1.0;
      for (uint32_t column = 0; column < PrismNdfGridSize; ++column) {
        const double x = 2.0 * static_cast<double>(column) / static_cast<double>(PrismNdfGridSize - 1) - 1.0;
        const size_t index = static_cast<size_t>(row) * PrismNdfGridSize + column;
        if (x * x + y * y <= 1.0) {
          recentered[index] = (std::max)(0.0F, SampleCenteredGrid(reconstructed, x + centroidX, y + centroidY));
          result.residuals[index] = recentered[index] - base[index];
        } else {
          result.residuals[index] = 0.0F;
        }
      }
    }
    reconstructed = std::move(recentered);
  }
  output = std::move(result);
  reconstructedOutput = std::move(reconstructed);
  return true;
}

} // namespace Engine::Runtime::Detail
