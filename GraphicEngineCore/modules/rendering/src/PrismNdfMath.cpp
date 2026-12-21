#include "rendering/include/renderer/PrismNdfMath.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <numbers>
#include <optional>
#include <utility>

namespace Engine::Renderer {
namespace {
constexpr uint32_t RadialQuadratureResolution = 1024;
constexpr uint32_t AngularQuadratureResolution = 2048;
using BasisVector = std::array<double, PrismNdfCoefficientCount>;
using TriangularMatrix = std::array<BasisVector, PrismNdfCoefficientCount>;

auto Jacobi(uint32_t order, double alpha, double beta, double x) noexcept -> double {
  if (order == 0) {
    return 1.0;
  }
  double previousPrevious = 1.0;
  double previous = 0.5 * (alpha - beta + (alpha + beta + 2.0) * x);
  for (uint32_t index = 2; index <= order; ++index) {
    const double k = static_cast<double>(index);
    const double twoKAlphaBeta = 2.0 * k + alpha + beta;
    const double denominator = 2.0 * k * (k + alpha + beta) * (twoKAlphaBeta - 2.0);
    const double first =
        (twoKAlphaBeta - 1.0) * (twoKAlphaBeta * (twoKAlphaBeta - 2.0) * x + alpha * alpha - beta * beta) * previous;
    const double second = 2.0 * (k + alpha - 1.0) * (k + beta - 1.0) * twoKAlphaBeta * previousPrevious;
    const double current = (first - second) / denominator;
    previousPrevious = previous;
    previous = current;
  }
  return previous;
}

auto EvaluateBasis(uint32_t n, int32_t m, double x, double y) noexcept -> double {
  const uint32_t absoluteM = static_cast<uint32_t>(std::abs(m));
  const double radiusSquared = x * x + y * y;
  if (radiusSquared > 1.0 || absoluteM > n || ((n - absoluteM) & 1U) != 0U) {
    return 0.0;
  }
  const double radial = Jacobi((n - absoluteM) / 2U, 0.0, static_cast<double>(absoluteM), 2.0 * radiusSquared - 1.0);
  double real = 1.0;
  double imaginary = 0.0;
  for (uint32_t power = 0; power < absoluteM; ++power) {
    const double nextReal = real * x - imaginary * y;
    imaginary = real * y + imaginary * x;
    real = nextReal;
  }
  return radial * (m < 0 ? imaginary : real);
}

auto BasisAt(double x, double y) noexcept -> BasisVector {
  BasisVector basis{};
  size_t index = 0;
  for (uint32_t n = 0; n <= PrismNdfDegree; ++n) {
    for (int32_t m = -static_cast<int32_t>(n); m <= static_cast<int32_t>(n); m += 2) {
      basis[index++] = EvaluateBasis(n, m, x, y);
    }
  }
  return basis;
}

auto IsFiniteGrid(std::span<const float> grid, std::string& error) -> bool {
  if (grid.size() != PrismNdfSampleCount) {
    error = "PRISM NDF grid must contain exactly " + std::to_string(PrismNdfSampleCount) + " samples";
    return false;
  }
  if (!std::ranges::all_of(grid, [](float value) { return std::isfinite(value) && value >= 0.0F; })) {
    error = "PRISM NDF grid must contain only finite non-negative values";
    return false;
  }
  return true;
}

auto AccumulateQrRow(TriangularMatrix& upper, BasisVector& transformedTarget, BasisVector row, double target) noexcept
    -> void {
  for (size_t column = 0; column < PrismNdfCoefficientCount; ++column) {
    const double diagonal = upper[column][column];
    const double incoming = row[column];
    if (incoming == 0.0) {
      continue;
    }
    const double radius = std::hypot(diagonal, incoming);
    const double cosine = diagonal / radius;
    const double sine = incoming / radius;
    for (size_t entry = column; entry < PrismNdfCoefficientCount; ++entry) {
      const double existing = upper[column][entry];
      upper[column][entry] = cosine * existing + sine * row[entry];
      row[entry] = -sine * existing + cosine * row[entry];
    }
    const double existingTarget = transformedTarget[column];
    transformedTarget[column] = cosine * existingTarget + sine * target;
    target = -sine * existingTarget + cosine * target;
  }
}

auto SolveQr(const TriangularMatrix& upper, const BasisVector& transformedTarget, BasisVector& solution) noexcept
    -> bool {
  double largestDiagonal = 0.0;
  for (size_t index = 0; index < PrismNdfCoefficientCount; ++index) {
    largestDiagonal = (std::max)(largestDiagonal, std::abs(upper[index][index]));
  }
  if (!std::isfinite(largestDiagonal) || largestDiagonal == 0.0) {
    return false;
  }
  const double rankTolerance = largestDiagonal * std::numeric_limits<double>::epsilon() * PrismNdfCoefficientCount;
  for (size_t reverse = PrismNdfCoefficientCount; reverse-- > 0;) {
    double value = transformedTarget[reverse];
    for (size_t column = reverse + 1; column < PrismNdfCoefficientCount; ++column) {
      value -= upper[reverse][column] * solution[column];
    }
    const double diagonal = upper[reverse][reverse];
    if (!std::isfinite(diagonal) || std::abs(diagonal) <= rankTolerance) {
      return false;
    }
    solution[reverse] = value / diagonal;
    if (!std::isfinite(solution[reverse])) {
      return false;
    }
  }
  return true;
}

auto SampleGrid(std::span<const float> grid, double x, double y) -> double {
  if (x * x + y * y > 1.0) {
    return 0.0;
  }
  const double px = (x + 1.0) * 0.5 * static_cast<double>(PrismNdfGridSize - 1);
  const double py = (y + 1.0) * 0.5 * static_cast<double>(PrismNdfGridSize - 1);
  const uint32_t x0 = static_cast<uint32_t>(std::floor(px));
  const uint32_t y0 = static_cast<uint32_t>(std::floor(py));
  const uint32_t x1 = (std::min)(x0 + 1, PrismNdfGridSize - 1);
  const uint32_t y1 = (std::min)(y0 + 1, PrismNdfGridSize - 1);
  const double tx = px - x0;
  const double ty = py - y0;
  const auto at = [&grid](uint32_t column, uint32_t row) {
    return static_cast<double>(grid[static_cast<size_t>(row) * PrismNdfGridSize + column]);
  };
  return std::lerp(std::lerp(at(x0, y0), at(x1, y0), tx), std::lerp(at(x0, y1), at(x1, y1), tx), ty);
}
} // namespace

auto EvaluatePrismZernikeBasis(uint32_t coefficientIndex, double x, double y) noexcept -> double {
  if (coefficientIndex >= PrismNdfCoefficientCount || !std::isfinite(x) || !std::isfinite(y)) {
    return 0.0;
  }
  uint32_t index = 0;
  for (uint32_t n = 0; n <= PrismNdfDegree; ++n) {
    for (int32_t m = -static_cast<int32_t>(n); m <= static_cast<int32_t>(n); m += 2, ++index) {
      if (index == coefficientIndex) {
        return EvaluateBasis(n, m, x, y);
      }
    }
  }
  return 0.0;
}

auto BuildPrismNdfResidualMipChain(std::span<const float> residuals, bool useDiskCoverage)
    -> std::vector<std::vector<float>> {
  if (residuals.size() != PrismNdfSampleCount) {
    return {};
  }
  std::vector<std::vector<float>> levels;
  levels.emplace_back(residuals.begin(), residuals.end());
  std::vector<float> coverage;
  if (useDiskCoverage) {
    constexpr int extent = static_cast<int>(PrismNdfGridSize) - 1;
    coverage.resize(PrismNdfSampleCount);
    for (int row = 0; row <= extent; ++row) {
      for (int column = 0; column <= extent; ++column) {
        const int x = 2 * column - extent;
        const int y = 2 * row - extent;
        coverage[static_cast<size_t>(row) * PrismNdfGridSize + static_cast<size_t>(column)] =
            x * x + y * y <= extent * extent ? 1.0F : 0.0F;
      }
    }
  }
  uint32_t size = PrismNdfGridSize;
  while (size > 1) {
    const uint32_t nextSize = size / 2;
    auto& previous = levels.back();
    std::vector<float> next(static_cast<size_t>(nextSize) * nextSize);
    std::vector<float> nextCoverage(useDiskCoverage ? next.size() : 0);
    for (uint32_t y = 0; y < nextSize; ++y) {
      for (uint32_t x = 0; x < nextSize; ++x) {
        const size_t top = (static_cast<size_t>(y) * 2U) * size + static_cast<size_t>(x) * 2U;
        const size_t target = static_cast<size_t>(y) * nextSize + x;
        if (useDiskCoverage) {
          const std::array<size_t, 4> footprint{top, top + 1, top + size, top + size + 1};
          float total = 0.0F;
          float weighted = 0.0F;
          for (const size_t index : footprint) {
            total += coverage[index];
            weighted += previous[index] * coverage[index];
          }
          nextCoverage[target] = total * 0.25F;
          next[target] = total > 0.0F ? weighted / total : 0.0F;
        } else {
          next[target] =
              0.25F * (previous[top] + previous[top + 1] + previous[top + size] + previous[top + size + 1]);
        }
      }
    }
    coverage = std::move(nextCoverage);
    levels.push_back(std::move(next));
    size = nextSize;
  }
  return levels;
}

namespace {
auto MapPreviewResidualUv(const PrismNdfData& data, float x, float y) -> std::array<float, 2> {
  const float radius = std::sqrt(x * x + y * y);
  if (data.equalAngleResiduals && !data.baseNonnegative && radius > 1.0e-6F) {
    const float mappedRadius = std::asin(std::min(radius, 1.0F)) * (2.0F / std::numbers::pi_v<float>);
    x *= mappedRadius / radius;
    y *= mappedRadius / radius;
  }
  float u = x * 0.5F + 0.5F;
  float v = y * 0.5F + 0.5F;
  if (data.baseNonnegative) {
    constexpr float size = static_cast<float>(PrismNdfGridSize);
    u = (u * (size - 1.0F) + 0.5F) / size;
    v = (v * (size - 1.0F) + 0.5F) / size;
  }
  if (data.residualFilter == PrismNdfResidualFilter::QuinticUv) {
    const auto warp = [](float coordinate) {
      const float texel = coordinate * static_cast<float>(PrismNdfGridSize) - 0.5F;
      const float fraction = texel - std::floor(texel);
      const float square = fraction * fraction;
      const float warped = square * fraction * (fraction * (fraction * 6.0F - 15.0F) + 10.0F);
      return (std::floor(texel) + warped + 0.5F) / static_cast<float>(PrismNdfGridSize);
    };
    u = warp(u);
    v = warp(v);
  }
  return {u, v};
}

auto SamplePreviewResidual(const std::vector<std::vector<float>>& mipLevels, const std::array<float, 2>& uv,
                           uint32_t mip) -> double {
  const auto& level = mipLevels[mip];
  const uint32_t size = PrismNdfGridSize >> mip;
  const float x = uv[0] * static_cast<float>(size) - 0.5F;
  const float y = uv[1] * static_cast<float>(size) - 0.5F;
  const float floorX = std::floor(x);
  const float floorY = std::floor(y);
  const int32_t x0 = static_cast<int32_t>(floorX);
  const int32_t y0 = static_cast<int32_t>(floorY);
  const auto clampIndex = [size](int32_t index) {
    return static_cast<uint32_t>(std::clamp(index, 0, static_cast<int32_t>(size) - 1));
  };
  const uint32_t x1 = clampIndex(x0 + 1);
  const uint32_t y1 = clampIndex(y0 + 1);
  const uint32_t sx0 = clampIndex(x0);
  const uint32_t sy0 = clampIndex(y0);
  const double tx = x - floorX;
  const double ty = y - floorY;
  const auto at = [&level, size](uint32_t sx, uint32_t sy) {
    return static_cast<double>(level[static_cast<size_t>(sy) * size + sx]);
  };
  const double top = std::lerp(at(sx0, sy0), at(x1, sy0), tx);
  const double bottom = std::lerp(at(sx0, y1), at(x1, y1), tx);
  return std::lerp(top, bottom, ty);
}
} // namespace

auto EvaluatePrismNdfPreview(const PrismNdfData& data, const std::vector<std::vector<float>>& mipLevels, float x,
                             float y, float footprint) -> float {
  return EvaluatePrismNdfPreview(data, mipLevels, x, y, footprint, std::sqrt((std::max)(0.0F, 1.0F - x * x - y * y)));
}

auto EvaluatePrismNdfPreview(const PrismNdfData& data, const std::vector<std::vector<float>>& mipLevels, float x,
                             float y, float footprint, float noV) -> float {
  if (data.residuals.size() != PrismNdfSampleCount || x * x + y * y > 1.0F || mipLevels.empty() ||
      !std::isfinite(footprint) || footprint <= 0.0F || !std::isfinite(noV)) {
    return 0.0F;
  }
  double value = 0.0;
  for (uint32_t index = 0; index < PrismNdfCoefficientCount; ++index) {
    value += static_cast<double>(data.zernikeCoefficients[index]) * EvaluatePrismZernikeBasis(index, x, y);
  }
  if (data.baseNonnegative) {
    value = (std::max)(0.0, value);
  }
  const auto uv = MapPreviewResidualUv(data, x, y);
  const auto uvX = MapPreviewResidualUv(data, x + footprint, y);
  const auto uvY = MapPreviewResidualUv(data, x, y + footprint);
  const float gradientX = std::hypot((uvX[0] - uv[0]) * static_cast<float>(PrismNdfGridSize),
                                     (uvX[1] - uv[1]) * static_cast<float>(PrismNdfGridSize));
  const float gradientY = std::hypot((uvY[0] - uv[0]) * static_cast<float>(PrismNdfGridSize),
                                     (uvY[1] - uv[1]) * static_cast<float>(PrismNdfGridSize));
  const float rho = (std::max)(gradientX, gradientY);
  const float maxMip = static_cast<float>(mipLevels.size() - 1);
  const float lod = data.mipmappedResiduals ? std::clamp(std::log2((std::max)(rho, 1.0F)), 0.0F, maxMip) : 0.0F;
  const uint32_t lowerMip = static_cast<uint32_t>(lod);
  const uint32_t upperMip = (std::min)(lowerMip + 1, static_cast<uint32_t>(mipLevels.size() - 1));
  const double blend = static_cast<double>(lod - static_cast<float>(lowerMip));
  const double lowerResidual = SamplePreviewResidual(mipLevels, uv, lowerMip);
  const double upperResidual = SamplePreviewResidual(mipLevels, uv, upperMip);
  const float fadeT = std::clamp(noV / 0.1F, 0.0F, 1.0F);
  const float horizon = data.horizonFade ? fadeT * fadeT * (3.0F - 2.0F * fadeT) : 1.0F;
  const double residual = data.residualsEnabled ? std::lerp(lowerResidual, upperResidual, blend) * horizon : 0.0;
  value = (std::max)(0.0, value + residual);
  return static_cast<float>(value * data.normalization);
}
auto SamplePrismNdfGrid(std::span<const float> grid, float x, float y, bool forceIsotropic) -> float {
  if (grid.size() != PrismNdfSampleCount || !std::isfinite(x) || !std::isfinite(y)) {
    return 0.0F;
  }
  return forceIsotropic ? static_cast<float>(SampleGrid(grid, std::hypot(x, y), 0.0))
                        : static_cast<float>(SampleGrid(grid, x, y));
}

namespace {
auto ReconstructPrismNdfGrid(const PrismNdfData& data, bool includeResidual) -> std::vector<float> {
  if (data.residuals.size() != PrismNdfSampleCount) {
    return {};
  }
  constexpr int size = static_cast<int>(PrismNdfGridSize);
  constexpr int extent = size - 1;
  std::vector<float> grid(PrismNdfSampleCount);
  for (int row = 0; row < size; ++row) {
    for (int column = 0; column < size; ++column) {
      const int diskX = 2 * column - extent;
      const int diskY = 2 * row - extent;
      if (diskX * diskX + diskY * diskY > extent * extent) {
        continue;
      }
      const auto basis = BasisAt(static_cast<double>(diskX) / extent, static_cast<double>(diskY) / extent);
      double base = 0.0;
      for (size_t term = 0; term < basis.size(); ++term) {
        base += basis[term] * data.zernikeCoefficients[term];
      }
      if (data.baseNonnegative) {
        base = std::max(0.0, base);
      }
      const auto index = static_cast<size_t>(row) * PrismNdfGridSize + static_cast<size_t>(column);
      grid[index] = static_cast<float>(std::max(0.0, base + (includeResidual ? data.residuals[index] : 0.0F)));
    }
  }
  return grid;
}
} // namespace

auto ComputePrismBasisNormalization(const PrismNdfData& data) -> float {
  const auto grid = ReconstructPrismNdfGrid(data, false);
  float normalization = 0.0F;
  std::string error;
  return ComputePrismProjectedEnergyNormalization(grid, normalization, error) ? normalization : data.normalization;
}

auto TranslatePrismNdfGrid(std::span<const float> grid, const std::array<float, 2>& sourceOffset)
    -> std::vector<float> {
  if (grid.size() != PrismNdfSampleCount) {
    return {};
  }
  constexpr int extent = static_cast<int>(PrismNdfGridSize) - 1;
  std::vector<float> result(PrismNdfSampleCount);
  const auto at = [grid](int column, int row) {
    if (column < 0 || column > extent || row < 0 || row > extent) {
      return 0.0;
    }
    return static_cast<double>(grid[static_cast<size_t>(row) * PrismNdfGridSize + static_cast<size_t>(column)]);
  };
  for (int row = 0; row <= extent; ++row) {
    for (int column = 0; column <= extent; ++column) {
      const int x = 2 * column - extent;
      const int y = 2 * row - extent;
      if (x * x + y * y > extent * extent) {
        continue;
      }
      const double sx = column + static_cast<double>(sourceOffset[0]) * extent * 0.5;
      const double sy = row + static_cast<double>(sourceOffset[1]) * extent * 0.5;
      const int x0 = static_cast<int>(std::floor(sx));
      const int y0 = static_cast<int>(std::floor(sy));
      const double top = std::lerp(at(x0, y0), at(x0 + 1, y0), sx - x0);
      const double bottom = std::lerp(at(x0, y0 + 1), at(x0 + 1, y0 + 1), sx - x0);
      result[static_cast<size_t>(row) * PrismNdfGridSize + static_cast<size_t>(column)] =
          static_cast<float>(std::lerp(top, bottom, sy - y0));
    }
  }
  return result;
}

namespace {
struct PrismRingBand {
  double inner;
  double outer;
};

// The radial detector is only valid for a near-centered, near-circular lobe.
auto FindPrismRingBand(std::span<const float> grid) -> std::optional<PrismRingBand> {
  double mass = 0.0;
  double meanX = 0.0;
  double meanY = 0.0;
  double xx = 0.0;
  double yy = 0.0;
  double xy = 0.0;
  constexpr double extent = PrismNdfGridSize - 1;
  for (uint32_t row = 0; row < PrismNdfGridSize; ++row) {
    const double y = 2.0 * row / extent - 1.0;
    for (uint32_t column = 0; column < PrismNdfGridSize; ++column) {
      const double x = 2.0 * column / extent - 1.0;
      const double d = grid[static_cast<size_t>(row) * PrismNdfGridSize + column];
      mass += d;
      meanX += d * x;
      meanY += d * y;
      xx += d * x * x;
      yy += d * y * y;
      xy += d * x * y;
    }
  }
  if (!(mass > 0.0) || std::hypot(meanX, meanY) > 0.04 * mass) {
    return {};
  }
  xx -= meanX * meanX / mass;
  yy -= meanY * meanY / mass;
  xy -= meanX * meanY / mass;
  const double trace = xx + yy;
  const double spread = std::hypot(xx - yy, 2.0 * xy);
  // Covariance eigenvalue ratio above 1.15 indicates authored azimuthal structure.
  if (!(trace > 0.0) || spread > trace * (0.15 / 2.15)) {
    return {};
  }

  constexpr double step = 0.005;
  constexpr size_t angularSamples = 256;
  std::array<double, 145> profile{};
  for (size_t sample = 0; sample < angularSamples; ++sample) {
    const double phi = 2.0 * std::numbers::pi * static_cast<double>(sample) / angularSamples;
    const double x = std::cos(phi);
    const double y = std::sin(phi);
    for (size_t bin = 0; bin < profile.size(); ++bin) {
      const double r = static_cast<double>(bin) * step;
      profile[bin] += SampleGrid(grid, r * x, r * y) / angularSamples;
    }
  }
  const double peak = *std::ranges::max_element(profile);
  double bestRise = 0.001 * peak;
  std::optional<PrismRingBand> ring;
  for (size_t trough = 32; trough <= 102; ++trough) {
    for (size_t crest = trough + 3; crest <= trough + 14; ++crest) {
      const double rise = profile[crest] - profile[trough];
      if (rise > bestRise && profile[trough - 4] > profile[trough] + 0.5 * rise &&
          profile[crest + 4] < profile[crest] - 0.5 * rise) {
        bestRise = rise;
        ring = PrismRingBand{static_cast<double>(trough) * step, static_cast<double>(crest) * step};
      }
    }
  }
  return ring;
}
// Use the first half-height crossing so rings outside the main lobe do not widen the fit.
auto PrismLobeHalfWidth(std::span<const float> grid, double x, double y, double peak) -> double {
  constexpr int extent = static_cast<int>(PrismNdfGridSize) - 1;
  constexpr double minWidth = 2.0 / extent;
  double previous = peak;
  for (int step = 1; step <= extent; ++step) {
    const double radius = static_cast<double>(step) / extent;
    const double value = SampleGrid(grid, radius * x, radius * y);
    const double halfPeak = 0.5 * peak;
    if (value < halfPeak) {
      const double crossing = (static_cast<double>(step - 1) + (previous - halfPeak) / (previous - value)) / extent;
      return std::max(crossing, minWidth);
    }
    previous = value;
  }
  return 1.0;
}

void BlendPrismSingleLobe(std::vector<float>& grid, float strength) {
  constexpr int extent = static_cast<int>(PrismNdfGridSize) - 1;
  constexpr double diagonal = std::numbers::sqrt2 / 2.0;
  const double center = SampleGrid(grid, 0.0, 0.0);
  const double peak = center > 0.0 ? center : *std::ranges::max_element(grid);
  if (peak <= 0.0) {
    return;
  }
  const auto inverseWidthSquared = [&](double x, double y) {
    const double width = center > 0.0
                             ? 0.5 * (PrismLobeHalfWidth(grid, x, y, peak) + PrismLobeHalfWidth(grid, -x, -y, peak))
                             : 2.0 / extent;
    return 1.0 / (width * width);
  };
  const double xx = inverseWidthSquared(1.0, 0.0);
  const double yy = inverseWidthSquared(0.0, 1.0);
  const double xy = 0.5 * (inverseWidthSquared(diagonal, diagonal) - inverseWidthSquared(diagonal, -diagonal));
  // Limit inconsistent directional measurements to a positive-definite ellipse.
  const double crossLimit = 0.98 * std::sqrt(xx * yy);
  const double cross = std::clamp(xy, -crossLimit, crossLimit);
  for (int row = 0; row <= extent; ++row) {
    const int diskY = 2 * row - extent;
    const double y = static_cast<double>(diskY) / extent;
    for (int column = 0; column <= extent; ++column) {
      const int diskX = 2 * column - extent;
      if (diskX * diskX + diskY * diskY > extent * extent) {
        continue;
      }
      const double x = static_cast<double>(diskX) / extent;
      const double ellipse = xx * x * x + 2.0 * cross * x * y + yy * y * y;
      const double lobe = peak * std::exp2(-ellipse);
      auto& sample = grid[static_cast<size_t>(row) * PrismNdfGridSize + static_cast<size_t>(column)];
      sample = static_cast<float>(std::lerp(static_cast<double>(sample), lobe, strength));
    }
  }
}
} // namespace

auto BuildCookedPrismNdf(const PrismNdfData& data) -> std::vector<float> {
  if (data.residuals.size() != PrismNdfSampleCount) {
    return {};
  }
  constexpr int size = static_cast<int>(PrismNdfGridSize);
  constexpr int extent = size - 1;
  constexpr std::array weights{1, 4, 6, 4, 1};
  const auto inDisk = [](int row, int column) {
    const int x = 2 * column - extent;
    const int y = 2 * row - extent;
    return x * x + y * y <= extent * extent;
  };
  const auto indexOf = [](int row, int column) {
    return static_cast<size_t>(row) * PrismNdfGridSize + static_cast<size_t>(column);
  };
  auto grid = ReconstructPrismNdfGrid(data, data.residualsEnabled);
  if (data.centerOffset[0] != 0.0F || data.centerOffset[1] != 0.0F) {
    grid = TranslatePrismNdfGrid(grid, data.centerOffset);
  }
  std::vector<float> filtered = grid;
  const bool useSingleLobe = data.singleLobeStrength > 0.0F;
  const auto ring = !useSingleLobe && data.ringFilterStrength > 0.0F ? FindPrismRingBand(grid) : std::nullopt;
  const bool smoothWholeGrid = !useSingleLobe && data.ringFilterStrength == 0.0F && data.filterDecodedNdf;
  const bool preserveProfile = useSingleLobe && data.forceIsotropic && data.preserveSingleLobeProfile;
  if (useSingleLobe && !preserveProfile) {
    BlendPrismSingleLobe(filtered, data.singleLobeStrength);
  } else if (smoothWholeGrid || ring) {
    for (int row = 0; row < size; ++row) {
      for (int column = 0; column < size; ++column) {
        if (!inDisk(row, column)) {
          continue;
        }
        double sum = 0.0;
        int totalWeight = 0;
        for (size_t tapY = 0; tapY < weights.size(); ++tapY) {
          const int sampleRow = row + static_cast<int>(tapY) - 2;
          for (size_t tapX = 0; tapX < weights.size(); ++tapX) {
            const int sampleColumn = column + static_cast<int>(tapX) - 2;
            if (!inDisk(sampleRow, sampleColumn)) {
              continue;
            }
            const int weight = weights[tapY] * weights[tapX];
            sum += static_cast<double>(grid[indexOf(sampleRow, sampleColumn)]) * weight;
            totalWeight += weight;
          }
        }
        const auto index = indexOf(row, column);
        double blend = 1.0;
        if (ring) {
          const double radius = std::hypot(2.0 * column - extent, 2.0 * row - extent) / extent;
          const double edge = std::min(radius - ring->inner + 0.04, ring->outer + 0.04 - radius);
          const double t = std::clamp(edge / 0.035, 0.0, 1.0);
          blend = data.ringFilterStrength * t * t * (3.0 - 2.0 * t);
        }
        filtered[index] = static_cast<float>(std::lerp(static_cast<double>(grid[index]), sum / totalWeight, blend));
      }
    }
  }
  float normalization = 0.0F;
  if (data.forceIsotropic) {
    constexpr size_t angularSamples = 256;
    std::array<double, PrismNdfGridSize> profile{};
    for (size_t sample = 0; sample < angularSamples; ++sample) {
      const double angle = (static_cast<double>(sample) + 0.5) * 2.0 * std::numbers::pi / angularSamples;
      const double x = std::cos(angle);
      const double y = std::sin(angle);
      for (size_t bin = 0; bin < profile.size(); ++bin) {
        const double radius = static_cast<double>(bin) / extent;
        profile[bin] += SampleGrid(filtered, radius * x, radius * y) / angularSamples;
      }
    }
    if (preserveProfile) {
      // The prefix minimum is the highest non-increasing profile that never raises a sample.
      double ceiling = profile.front();
      for (double& value : profile) {
        ceiling = std::min(ceiling, value);
        value = std::lerp(value, ceiling, data.singleLobeStrength);
      }
    }
    for (int row = 0; row < size; ++row) {
      for (int column = 0; column < size; ++column) {
        if (inDisk(row, column)) {
          const double bin =
              (std::min)(std::hypot(2.0 * column - extent, 2.0 * row - extent), static_cast<double>(extent));
          const auto nearest = static_cast<size_t>(bin);
          const auto next = (std::min)(nearest + 1U, profile.size() - 1U);
          filtered[indexOf(row, column)] =
              static_cast<float>(std::lerp(profile[nearest], profile[next], bin - static_cast<double>(nearest)));
        }
      }
    }
    double radialIntegral = 0.0;
    for (uint32_t index = 0; index < RadialQuadratureResolution; ++index) {
      const double radius = (static_cast<double>(index) + 0.5) / RadialQuadratureResolution;
      radialIntegral += SampleGrid(filtered, radius, 0.0) * radius;
    }
    radialIntegral *= 2.0 * std::numbers::pi / RadialQuadratureResolution;
    if (radialIntegral <= 1.0e-12 || !std::isfinite(radialIntegral)) {
      return {};
    }
    normalization = static_cast<float>(1.0 / radialIntegral);
  } else {
    std::string error;
    if (!ComputePrismProjectedEnergyNormalization(filtered, normalization, error)) {
      return {};
    }
  }
  if (!std::isfinite(normalization) || normalization <= 0.0F) {
    return {};
  }
  for (auto& sample : filtered) {
    sample *= normalization;
  }
  return filtered;
}

auto FitPrismNdfPayload(std::span<const float> grid, PrismNdfData& output, std::string& error) -> bool {
  error.clear();
  if (!IsFiniteGrid(grid, error)) {
    return false;
  }
  if (std::ranges::none_of(grid, [](float value) { return value > 0.0F; })) {
    error = "PRISM NDF grid must contain positive energy";
    return false;
  }
  TriangularMatrix upper{};
  BasisVector transformedTarget{};
  for (uint32_t row = 0; row < PrismNdfGridSize; ++row) {
    const double y = 2.0 * static_cast<double>(row) / static_cast<double>(PrismNdfGridSize - 1) - 1.0;
    for (uint32_t column = 0; column < PrismNdfGridSize; ++column) {
      const double x = 2.0 * static_cast<double>(column) / static_cast<double>(PrismNdfGridSize - 1) - 1.0;
      if (x * x + y * y > 1.0) {
        continue;
      }
      const BasisVector basis = BasisAt(x, y);
      const double value = grid[static_cast<size_t>(row) * PrismNdfGridSize + column];
      AccumulateQrRow(upper, transformedTarget, basis, value);
    }
  }
  BasisVector coefficients{};
  if (!SolveQr(upper, transformedTarget, coefficients)) {
    error = "PRISM NDF least-squares projection is rank deficient or non-finite";
    return false;
  }
  PrismNdfData result;
  for (size_t index = 0; index < coefficients.size(); ++index) {
    if (!std::isfinite(coefficients[index]) || std::abs(coefficients[index]) > std::numeric_limits<float>::max()) {
      error = "PRISM NDF coefficient fit produced an unrepresentable value";
      return false;
    }
    result.zernikeCoefficients[index] = static_cast<float>(coefficients[index]);
  }
  result.residuals.resize(PrismNdfSampleCount);
  for (uint32_t row = 0; row < PrismNdfGridSize; ++row) {
    const double y = 2.0 * static_cast<double>(row) / static_cast<double>(PrismNdfGridSize - 1) - 1.0;
    for (uint32_t column = 0; column < PrismNdfGridSize; ++column) {
      const size_t sampleIndex = static_cast<size_t>(row) * PrismNdfGridSize + column;
      const double x = 2.0 * static_cast<double>(column) / static_cast<double>(PrismNdfGridSize - 1) - 1.0;
      if (x * x + y * y > 1.0) {
        continue;
      }
      const BasisVector basis = BasisAt(x, y);
      double polynomial = 0.0;
      for (size_t index = 0; index < coefficients.size(); ++index) {
        polynomial += static_cast<double>(result.zernikeCoefficients[index]) * basis[index];
      }
      result.residuals[sampleIndex] = grid[sampleIndex] - static_cast<float>(polynomial);
    }
  }
  output = std::move(result);
  return true;
}

auto ComputePrismProjectedEnergyNormalization(std::span<const float> grid, float& output, std::string& error) -> bool {
  error.clear();
  if (!IsFiniteGrid(grid, error)) {
    return false;
  }
  double integral = 0.0;
  constexpr double radialStep = 1.0 / static_cast<double>(RadialQuadratureResolution);
  constexpr double angularStep = 2.0 * std::numbers::pi / static_cast<double>(AngularQuadratureResolution);
  static const auto diskDirections = [] {
    std::array<std::array<double, 2>, AngularQuadratureResolution> directions{};
    for (uint32_t index = 0; index < AngularQuadratureResolution; ++index) {
      const double angle = (static_cast<double>(index) + 0.5) * angularStep;
      directions[index] = {std::cos(angle), std::sin(angle)};
    }
    return directions;
  }();
  for (uint32_t radialIndex = 0; radialIndex < RadialQuadratureResolution; ++radialIndex) {
    const double radius = (static_cast<double>(radialIndex) + 0.5) * radialStep;
    for (const auto& direction : diskDirections) {
      integral += SampleGrid(grid, radius * direction[0], radius * direction[1]) * radius * radialStep * angularStep;
    }
  }
  if (!std::isfinite(integral) || integral <= 1.0e-12) {
    error = "PRISM NDF projected-disk energy must be finite and greater than zero";
    return false;
  }
  const double normalization = 1.0 / integral;
  if (!std::isfinite(normalization) || normalization > std::numeric_limits<float>::max()) {
    error = "PRISM NDF projected-energy normalization is not representable";
    return false;
  }
  output = static_cast<float>(normalization);
  return true;
}

} // namespace Engine::Renderer
