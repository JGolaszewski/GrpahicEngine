#include "rendering/include/renderer/PrismNdfMath.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <numbers>
#include <string>
#include <vector>

namespace {
auto Factorial(uint32_t value) -> double {
  double result = 1.0;
  for (uint32_t factor = 2; factor <= value; ++factor) {
    result *= factor;
  }
  return result;
}

auto IndependentBasis(uint32_t n, int32_t m, double x, double y) -> double {
  const uint32_t absoluteM = static_cast<uint32_t>(std::abs(m));
  const double radiusSquared = x * x + y * y;
  if (radiusSquared > 1.0) {
    return 0.0;
  }
  const double radius = std::sqrt(radiusSquared);
  double radial = 0.0;
  for (uint32_t k = 0; k <= (n - absoluteM) / 2; ++k) {
    const double sign = (k % 2 == 0) ? 1.0 : -1.0;
    const double numerator = Factorial(n - k);
    const double denominator = Factorial(k) * Factorial((n + absoluteM) / 2 - k) * Factorial((n - absoluteM) / 2 - k);
    radial += sign * numerator / denominator * std::pow(radius, static_cast<int>(n - 2 * k));
  }
  const double angle = std::atan2(y, x);
  return radial * (m < 0 ? std::sin(absoluteM * angle) : std::cos(absoluteM * angle));
}

auto GridAt(std::span<const float> grid, double x, double y) -> double {
  if (x * x + y * y > 1.0) {
    return 0.0;
  }
  const double px = (x + 1.0) * 0.5 * static_cast<double>(Engine::PrismNdfGridSize - 1);
  const double py = (y + 1.0) * 0.5 * static_cast<double>(Engine::PrismNdfGridSize - 1);
  const uint32_t x0 = static_cast<uint32_t>(std::floor(px));
  const uint32_t y0 = static_cast<uint32_t>(std::floor(py));
  const uint32_t x1 = (std::min)(x0 + 1, Engine::PrismNdfGridSize - 1);
  const uint32_t y1 = (std::min)(y0 + 1, Engine::PrismNdfGridSize - 1);
  const double tx = px - x0;
  const double ty = py - y0;
  const auto at = [&grid](uint32_t column, uint32_t row) {
    return static_cast<double>(grid[row * Engine::PrismNdfGridSize + column]);
  };
  return std::lerp(std::lerp(at(x0, y0), at(x1, y0), tx), std::lerp(at(x0, y1), at(x1, y1), tx), ty);
}
} // namespace

TEST(PrismNdfMathTests, AllFortyFiveBasisTermsMatchIndependentFactorialDefinition) {
  const std::array points{std::array{0.0, 0.0},  std::array{0.31, -0.47}, std::array{0.6, 0.8},
                          std::array{-1.0, 0.0}, std::array{0.0, 1.0},    std::array{0.6, 0.8 + 1.0e-12},
                          std::array{1.01, -0.2}};
  uint32_t coefficientIndex = 0;
  for (uint32_t n = 0; n <= Engine::PrismNdfDegree; ++n) {
    for (int32_t m = -static_cast<int32_t>(n); m <= static_cast<int32_t>(n); m += 2, ++coefficientIndex) {
      for (const auto& point : points) {
        EXPECT_NEAR(Engine::Renderer::EvaluatePrismZernikeBasis(coefficientIndex, point[0], point[1]),
                    IndependentBasis(n, m, point[0], point[1]), 1.0e-11)
            << "n=" << n << " m=" << m << " x=" << point[0] << " y=" << point[1];
      }
    }
  }
  EXPECT_EQ(coefficientIndex, Engine::PrismNdfCoefficientCount);
}

TEST(PrismNdfMathTests, ResidualMaskClampAndNormalizationMatchIndependentDoubleReference) {
  const std::array points{std::array{0.0, 0.0},  std::array{0.31, -0.47}, std::array{0.6, 0.8},
                          std::array{-1.0, 0.0}, std::array{0.0, 1.0},    std::array{1.0001, 0.0}};
  std::array<float, Engine::PrismNdfCoefficientCount> coefficients{};
  for (size_t index = 0; index < coefficients.size(); ++index) {
    coefficients[index] = static_cast<float>((static_cast<int>(index % 9) - 4) * 0.0375);
  }
  constexpr double residual = -0.025;
  constexpr double normalization = 1.375;
  for (const auto& point : points) {
    double implementationPolynomial = 0.0;
    double referencePolynomial = 0.0;
    uint32_t coefficient = 0;
    for (uint32_t n = 0; n <= Engine::PrismNdfDegree; ++n) {
      for (int32_t m = -static_cast<int32_t>(n); m <= static_cast<int32_t>(n); m += 2, ++coefficient) {
        implementationPolynomial += static_cast<double>(coefficients[coefficient]) *
                                    Engine::Renderer::EvaluatePrismZernikeBasis(coefficient, point[0], point[1]);
        referencePolynomial +=
            static_cast<double>(coefficients[coefficient]) * IndependentBasis(n, m, point[0], point[1]);
      }
    }
    const double diskMask = point[0] * point[0] + point[1] * point[1] <= 1.0 ? 1.0 : 0.0;
    const double implementation = std::max(implementationPolynomial + residual, 0.0) * diskMask * normalization;
    const double reference = std::max(referencePolynomial + residual, 0.0) * diskMask * normalization;
    EXPECT_NEAR(implementation, reference, 1.0e-11);
    EXPECT_GE(reference, 0.0);
    if (diskMask == 0.0) {
      EXPECT_DOUBLE_EQ(reference, 0.0);
    }
    EXPECT_NEAR(implementation / normalization, reference / normalization, 1.0e-11);
  }

  // Isolate signed residual, ReLU, mask, and scale semantics from the polynomial.
  const auto compose = [](double base, double signedResidual, double mask, double scale) {
    return std::max(base + signedResidual, 0.0) * mask * scale;
  };
  EXPECT_DOUBLE_EQ(compose(0.0, -0.25, 1.0, normalization), 0.0);
  EXPECT_DOUBLE_EQ(compose(0.0, 0.25, 1.0, normalization), 0.25 * normalization);
  EXPECT_DOUBLE_EQ(compose(0.0, 0.25, 0.0, normalization), 0.0);
}

TEST(PrismNdfMathTests, V11BaseActivationOccursBeforeSignedResidual) {
  Engine::PrismNdfData legacy;
  legacy.zernikeCoefficients[0] = -1.0F;
  legacy.residuals.assign(Engine::PrismNdfSampleCount, 0.25F);
  legacy.horizonFade = false;
  const auto mips = Engine::Renderer::BuildPrismNdfResidualMipChain(legacy.residuals);
  const float legacyValue = Engine::Renderer::EvaluatePrismNdfPreview(legacy, mips, 0.0F, 0.0F, 1.0F, 1.0F);
  legacy.baseNonnegative = true;
  const float v11Value = Engine::Renderer::EvaluatePrismNdfPreview(legacy, mips, 0.0F, 0.0F, 1.0F, 1.0F);
  EXPECT_FLOAT_EQ(legacyValue, 0.0F);
  EXPECT_NEAR(v11Value, 0.25F, 1.0e-6F);
}

TEST(PrismNdfMathTests, LeastSquaresCoefficientsAndSignedResidualReconstructEverySample) {
  std::array<float, Engine::PrismNdfSampleCount> grid{};
  for (uint32_t row = 0; row < Engine::PrismNdfGridSize; ++row) {
    const double y = 2.0 * row / static_cast<double>(Engine::PrismNdfGridSize - 1) - 1.0;
    for (uint32_t column = 0; column < Engine::PrismNdfGridSize; ++column) {
      const double x = 2.0 * column / static_cast<double>(Engine::PrismNdfGridSize - 1) - 1.0;
      if (x * x + y * y <= 1.0) {
        grid[row * Engine::PrismNdfGridSize + column] =
            static_cast<float>(std::exp(-3.0 * (x * x + 1.4 * y * y)) * (1.0 + 0.1 * x * y));
      }
    }
  }
  Engine::PrismNdfData payload;
  std::string error;
  ASSERT_TRUE(Engine::Renderer::FitPrismNdfPayload(grid, payload, error)) << error;
  bool hasNegativeResidual = false;
  bool hasPositiveResidual = false;
  for (uint32_t row = 0; row < Engine::PrismNdfGridSize; ++row) {
    const double y = 2.0 * row / static_cast<double>(Engine::PrismNdfGridSize - 1) - 1.0;
    for (uint32_t column = 0; column < Engine::PrismNdfGridSize; ++column) {
      const size_t sample = row * Engine::PrismNdfGridSize + column;
      const double x = 2.0 * column / static_cast<double>(Engine::PrismNdfGridSize - 1) - 1.0;
      double base = 0.0;
      for (uint32_t coefficient = 0; coefficient < Engine::PrismNdfCoefficientCount; ++coefficient) {
        base +=
            payload.zernikeCoefficients[coefficient] * Engine::Renderer::EvaluatePrismZernikeBasis(coefficient, x, y);
      }
      EXPECT_NEAR(base + payload.residuals[sample], grid[sample], 2.0e-6);
      hasNegativeResidual |= payload.residuals[sample] < -1.0e-7F;
      hasPositiveResidual |= payload.residuals[sample] > 1.0e-7F;
    }
  }
  EXPECT_TRUE(hasNegativeResidual);
  EXPECT_TRUE(hasPositiveResidual);
}

TEST(PrismNdfMathTests, StreamingQrRecoversIndependentKnownCoefficientOracle) {
  std::array<double, Engine::PrismNdfCoefficientCount> oracle{};
  oracle[0] = 1.75;
  oracle[1] = 0.08;
  oracle[3] = -0.035;
  oracle[9] = 0.012;
  std::array<float, Engine::PrismNdfSampleCount> grid{};
  for (uint32_t row = 0; row < Engine::PrismNdfGridSize; ++row) {
    const double y = 2.0 * row / static_cast<double>(Engine::PrismNdfGridSize - 1) - 1.0;
    for (uint32_t column = 0; column < Engine::PrismNdfGridSize; ++column) {
      const double x = 2.0 * column / static_cast<double>(Engine::PrismNdfGridSize - 1) - 1.0;
      if (x * x + y * y > 1.0) {
        continue;
      }
      double expected = 0.0;
      uint32_t index = 0;
      for (uint32_t n = 0; n <= Engine::PrismNdfDegree; ++n) {
        for (int32_t m = -static_cast<int32_t>(n); m <= static_cast<int32_t>(n); m += 2, ++index) {
          expected += oracle[index] * IndependentBasis(n, m, x, y);
        }
      }
      grid[row * Engine::PrismNdfGridSize + column] = static_cast<float>(expected);
    }
  }
  Engine::PrismNdfData payload;
  std::string error;
  ASSERT_TRUE(Engine::Renderer::FitPrismNdfPayload(grid, payload, error)) << error;
  for (size_t index = 0; index < oracle.size(); ++index) {
    EXPECT_NEAR(payload.zernikeCoefficients[index], oracle[index], 2.0e-6) << "coefficient=" << index;
  }
}

TEST(PrismNdfMathTests, ProjectedEnergyNormalizationIsFiniteAndUnitIntegral) {
  std::array<float, Engine::PrismNdfSampleCount> grid{};
  for (uint32_t row = 0; row < Engine::PrismNdfGridSize; ++row) {
    const double y = 2.0 * row / 63.0 - 1.0;
    for (uint32_t column = 0; column < Engine::PrismNdfGridSize; ++column) {
      const double x = 2.0 * column / 63.0 - 1.0;
      if (x * x + y * y <= 1.0) {
        grid[row * Engine::PrismNdfGridSize + column] = static_cast<float>(std::exp(-5.0 * (x * x + y * y)));
      }
    }
  }
  float normalization = 0.0F;
  std::string error;
  ASSERT_TRUE(Engine::Renderer::ComputePrismProjectedEnergyNormalization(grid, normalization, error)) << error;
  ASSERT_TRUE(std::isfinite(normalization));
  constexpr uint32_t radialSamples = 1536;
  constexpr uint32_t angularSamples = 3072;
  constexpr double radialStep = 1.0 / radialSamples;
  constexpr double angularStep = 2.0 * std::numbers::pi / angularSamples;
  double integral = 0.0;
  for (uint32_t radial = 0; radial < radialSamples; ++radial) {
    const double radius = (radial + 0.5) * radialStep;
    for (uint32_t angular = 0; angular < angularSamples; ++angular) {
      const double angle = (angular + 0.5) * angularStep;
      integral += GridAt(grid, radius * std::cos(angle), radius * std::sin(angle)) * normalization * radius *
                  radialStep * angularStep;
    }
  }
  EXPECT_NEAR(integral, 1.0, 1.0e-4);
}

TEST(PrismNdfMathTests, InspectorPreviewUsesIndependentResidualEdgeControls) {
  Engine::PrismNdfData horizonData;
  horizonData.residuals.assign(Engine::PrismNdfSampleCount, 1.0F);
  horizonData.zernikeCoefficients[0] = 2.0F;
  horizonData.horizonFade = false;
  const auto horizonMips = Engine::Renderer::BuildPrismNdfResidualMipChain(horizonData.residuals);
  EXPECT_FLOAT_EQ(Engine::Renderer::EvaluatePrismNdfPreview(horizonData, horizonMips, 1.0F, 0.0F, 0.01F, 1.0F), 3.0F);
  horizonData.horizonFade = true;
  EXPECT_FLOAT_EQ(Engine::Renderer::EvaluatePrismNdfPreview(horizonData, horizonMips, 1.0F, 0.0F, 0.01F, 0.0F), 2.0F);
  EXPECT_FLOAT_EQ(Engine::Renderer::EvaluatePrismNdfPreview(horizonData, horizonMips, 0.999F, 0.0F, 0.01F, 1.0F), 3.0F);
  const float nearHorizonRadius = 0.999F;
  const float noV = 0.05F;
  const float fadeT = noV / 0.1F;
  const float expectedFade = fadeT * fadeT * (3.0F - 2.0F * fadeT);
  EXPECT_NEAR(Engine::Renderer::EvaluatePrismNdfPreview(horizonData, horizonMips, nearHorizonRadius, 0.0F, 0.01F, noV),
              2.0F + expectedFade, 1.0e-4F);

  Engine::PrismNdfData mipData;
  mipData.residuals.resize(Engine::PrismNdfSampleCount);
  mipData.horizonFade = false;
  mipData.mipmappedResiduals = false;
  mipData.equalAngleResiduals = false;
  for (uint32_t y = 0; y < Engine::PrismNdfGridSize; ++y) {
    for (uint32_t x = 0; x < Engine::PrismNdfGridSize; ++x) {
      mipData.residuals[static_cast<size_t>(y) * Engine::PrismNdfGridSize + x] = x % 2U == 0U ? 1.0F : -1.0F;
    }
  }
  const auto mipLevels = Engine::Renderer::BuildPrismNdfResidualMipChain(mipData.residuals);
  const float aliasedValue = Engine::Renderer::EvaluatePrismNdfPreview(mipData, mipLevels, 0.13F, 0.0F, 0.0625F, 1.0F);
  mipData.mipmappedResiduals = true;
  const float mipFilteredValue =
      Engine::Renderer::EvaluatePrismNdfPreview(mipData, mipLevels, 0.13F, 0.0F, 0.0625F, 1.0F);
  EXPECT_GT(aliasedValue, 0.5F);
  EXPECT_NEAR(mipFilteredValue, 0.0F, 1.0e-6F);

  Engine::PrismNdfData equalAngleData;
  equalAngleData.residuals.resize(Engine::PrismNdfSampleCount);
  equalAngleData.horizonFade = false;
  equalAngleData.mipmappedResiduals = false;
  equalAngleData.equalAngleResiduals = false;
  for (uint32_t y = 0; y < Engine::PrismNdfGridSize; ++y) {
    for (uint32_t x = 0; x < Engine::PrismNdfGridSize; ++x) {
      equalAngleData.residuals[static_cast<size_t>(y) * Engine::PrismNdfGridSize + x] =
          2.0F * static_cast<float>(x) / static_cast<float>(Engine::PrismNdfGridSize - 1) - 1.0F;
    }
  }
  const auto equalAngleMips = Engine::Renderer::BuildPrismNdfResidualMipChain(equalAngleData.residuals);
  const float sineMappedValue =
      Engine::Renderer::EvaluatePrismNdfPreview(equalAngleData, equalAngleMips, 0.8F, 0.0F, 0.01F, 1.0F);
  equalAngleData.equalAngleResiduals = true;
  const float equalAngleValue =
      Engine::Renderer::EvaluatePrismNdfPreview(equalAngleData, equalAngleMips, 0.8F, 0.0F, 0.01F, 1.0F);
  EXPECT_GT(sineMappedValue - equalAngleValue, 0.15F);
}
TEST(PrismNdfMathTests, InvalidGridValuesAreRejected) {
  std::vector<float> grid(Engine::PrismNdfSampleCount, 1.0F);
  Engine::PrismNdfData payload;
  payload.normalization = 3.0F;
  const Engine::PrismNdfData original = payload;
  std::string error;
  grid[0] = std::numeric_limits<float>::quiet_NaN();
  EXPECT_FALSE(Engine::Renderer::FitPrismNdfPayload(grid, payload, error));
  EXPECT_FALSE(error.empty());
  EXPECT_EQ(payload, original);
  grid[0] = -1.0F;
  EXPECT_FALSE(Engine::Renderer::FitPrismNdfPayload(grid, payload, error));
  EXPECT_EQ(payload, original);
  std::ranges::fill(grid, 0.0F);
  EXPECT_FALSE(Engine::Renderer::FitPrismNdfPayload(grid, payload, error));
  EXPECT_EQ(payload, original);
}

TEST(PrismNdfMathTests, DecoderGridNodesSampleAtTheirTexelCenters) {
  Engine::PrismNdfData data;
  data.baseNonnegative = true;
  data.mipmappedResiduals = false;
  data.residuals.assign(Engine::PrismNdfSampleCount, 0.0F);
  constexpr uint32_t column = 111;
  constexpr uint32_t row = 56;
  data.residuals[row * Engine::PrismNdfGridSize + column] = 2.0F;
  const auto mips = Engine::Renderer::BuildPrismNdfResidualMipChain(data.residuals);
  constexpr float extent = static_cast<float>(Engine::PrismNdfGridSize - 1);
  constexpr float x = 2.0F * column / extent - 1.0F;
  constexpr float y = 2.0F * row / extent - 1.0F;
  EXPECT_NEAR(Engine::Renderer::EvaluatePrismNdfPreview(data, mips, x, y, 0.02F, 1.0F), 2.0F, 1.0e-4F);
}

TEST(PrismNdfMathTests, CookedFilterUsesTheSelectedReconstructionAndPreservesProjectedEnergy) {
  Engine::PrismNdfData data;
  data.baseNonnegative = true;
  data.zernikeCoefficients[0] = 1.0F;
  data.residuals.assign(Engine::PrismNdfSampleCount, 0.0F);
  constexpr size_t center = 64 * Engine::PrismNdfGridSize + 64;
  data.residuals[center] = 8.0F;
  data.filterDecodedNdf = true;
  const auto full = Engine::Renderer::BuildCookedPrismNdf(data);
  ASSERT_EQ(full.size(), Engine::PrismNdfSampleCount);
  data.residualsEnabled = false;
  const auto basis = Engine::Renderer::BuildCookedPrismNdf(data);
  ASSERT_EQ(basis.size(), full.size());
  EXPECT_GT(full[center], basis[center]);
  // The center weight is (6/16)^2 and the added impulse has height 8.
  EXPECT_NEAR(full[center] / basis[center], 1.0F + 8.0F * 36.0F / 256.0F, 0.01F);
  EXPECT_FLOAT_EQ(full.front(), 0.0F);
  EXPECT_TRUE(std::ranges::all_of(full, [](float value) { return std::isfinite(value) && value >= 0.0F; }));
  for (const auto* grid : {&full, &basis}) {
    float scale = 0.0F;
    std::string error;
    ASSERT_TRUE(Engine::Renderer::ComputePrismProjectedEnergyNormalization(*grid, scale, error)) << error;
    EXPECT_NEAR(scale, 1.0F, 1.0e-5F);
  }
  EXPECT_FLOAT_EQ(data.residuals[center], 8.0F);
}

TEST(PrismNdfMathTests, IsotropyOverrideUsesOnlyTheProjectedRadius) {
  Engine::PrismNdfData data;
  data.baseNonnegative = true;
  data.forceIsotropic = true;
  data.zernikeCoefficients[0] = 1.0F;
  data.zernikeCoefficients[2] = 0.9F;
  data.residuals.assign(Engine::PrismNdfSampleCount, 0.0F);
  const auto grid = Engine::Renderer::BuildCookedPrismNdf(data);
  ASSERT_EQ(grid.size(), Engine::PrismNdfSampleCount);
  const float a = Engine::Renderer::SamplePrismNdfGrid(grid, 0.65F, 0.0F, true);
  const float b = Engine::Renderer::SamplePrismNdfGrid(grid, 0.0F, -0.65F, true);
  EXPECT_GT(a, 0.0F);
  EXPECT_FLOAT_EQ(a, b);
}

TEST(PrismNdfMathTests, DecoderResidualMipsExcludeInvalidDiskSamples) {
  std::vector<float> samples(Engine::PrismNdfSampleCount);
  constexpr int extent = static_cast<int>(Engine::PrismNdfGridSize) - 1;
  for (int y = 0; y <= extent; ++y) {
    for (int x = 0; x <= extent; ++x) {
      const int dx = 2 * x - extent;
      const int dy = 2 * y - extent;
      if (dx * dx + dy * dy <= extent * extent) {
        samples[static_cast<size_t>(y) * Engine::PrismNdfGridSize + static_cast<size_t>(x)] = -2.0F;
      }
    }
  }
  const auto mips = Engine::Renderer::BuildPrismNdfResidualMipChain(samples, true);
  ASSERT_FALSE(mips.empty());
  ASSERT_EQ(mips.back().size(), 1U);
  EXPECT_FLOAT_EQ(mips.back().front(), -2.0F);
}

TEST(PrismNdfMathTests, RingFilterTargetsAClosedAnnularReboundAndPreservesProjectedMass) {
  Engine::PrismNdfData data;
  data.baseNonnegative = true;
  data.residuals.resize(Engine::PrismNdfSampleCount);
  constexpr double extent = Engine::PrismNdfGridSize - 1;
  for (uint32_t row = 0; row < Engine::PrismNdfGridSize; ++row) {
    for (uint32_t column = 0; column < Engine::PrismNdfGridSize; ++column) {
      const double r = std::hypot(2.0 * column / extent - 1.0, 2.0 * row / extent - 1.0);
      if (r <= 1.0) {
        const double ring = (r - 0.275) / 0.016;
        data.residuals[static_cast<size_t>(row) * Engine::PrismNdfGridSize + column] =
            static_cast<float>(std::exp(-80.0 * r * r) + 0.04 * std::exp(-ring * ring));
      }
    }
  }
  const auto originalResiduals = data.residuals;
  const auto original = Engine::Renderer::BuildCookedPrismNdf(data);
  data.ringFilterStrength = 0.5F;
  const auto filtered = Engine::Renderer::BuildCookedPrismNdf(data);
  ASSERT_EQ(original.size(), Engine::PrismNdfSampleCount);
  ASSERT_EQ(filtered.size(), original.size());
  const auto relativeRing = [](const auto& grid) {
    return Engine::Renderer::SamplePrismNdfGrid(grid, 0.275F, 0.0F) /
           Engine::Renderer::SamplePrismNdfGrid(grid, 0.0F, 0.0F);
  };
  EXPECT_LT(relativeRing(filtered), relativeRing(original));
  EXPECT_EQ(data.residuals, originalResiduals);
  EXPECT_EQ(Engine::Renderer::SamplePrismNdfGrid(filtered, 1.01F, 0.0F), 0.0F);
  float normalization = 0.0F;
  std::string error;
  ASSERT_TRUE(Engine::Renderer::ComputePrismProjectedEnergyNormalization(filtered, normalization, error)) << error;
  EXPECT_NEAR(normalization, 1.0F, 1.0e-5F);

  std::ranges::fill(data.residuals, 0.0F);
  data.zernikeCoefficients[0] = 1.0F;
  const auto constant = Engine::Renderer::BuildCookedPrismNdf(data);
  data.ringFilterStrength = 0.0F;
  EXPECT_EQ(constant, Engine::Renderer::BuildCookedPrismNdf(data));
}

TEST(PrismNdfMathTests, SingleLobeSuppressionRemovesBroadRingsAndRetainsEllipticalCore) {
  Engine::PrismNdfData data;
  data.baseNonnegative = true;
  data.residuals.resize(Engine::PrismNdfSampleCount);
  constexpr double extent = Engine::PrismNdfGridSize - 1;
  for (uint32_t row = 0; row < Engine::PrismNdfGridSize; ++row) {
    for (uint32_t column = 0; column < Engine::PrismNdfGridSize; ++column) {
      const double x = 2.0 * column / extent - 1.0;
      const double y = 2.0 * row / extent - 1.0;
      const double radius = std::hypot(x, y);
      if (radius <= 1.0) {
        const double u = (x + y) / std::numbers::sqrt2;
        const double v = (x - y) / std::numbers::sqrt2;
        const double ring = (radius - 0.39) / 0.05;
        const double secondRing = (radius - 0.62) / 0.045;
        data.residuals[static_cast<size_t>(row) * Engine::PrismNdfGridSize + column] =
            static_cast<float>(std::exp2(-u * u / (0.18 * 0.18) - v * v / (0.09 * 0.09)) +
                               0.18 * std::exp(-ring * ring) + 0.10 * std::exp(-secondRing * secondRing));
      }
    }
  }
  const auto originalResiduals = data.residuals;
  data.ringFilterStrength = 1.0F;
  const auto local = Engine::Renderer::BuildCookedPrismNdf(data);
  data.singleLobeStrength = 0.75F;
  const auto partial = Engine::Renderer::BuildCookedPrismNdf(data);
  data.singleLobeStrength = 1.0F;
  const auto strong = Engine::Renderer::BuildCookedPrismNdf(data);
  ASSERT_EQ(local.size(), Engine::PrismNdfSampleCount);
  ASSERT_EQ(partial.size(), local.size());
  ASSERT_EQ(strong.size(), local.size());
  const auto relative = [](const auto& grid, float x, float y) {
    return Engine::Renderer::SamplePrismNdfGrid(grid, x, y) / Engine::Renderer::SamplePrismNdfGrid(grid, 0.0F, 0.0F);
  };
  EXPECT_GT(relative(local, 0.39F, 0.0F), 0.15F);
  EXPECT_GT(relative(local, 0.62F, 0.0F), 0.07F);
  EXPECT_LT(relative(partial, 0.39F, 0.0F), 0.06F);
  EXPECT_LT(relative(strong, 0.39F, 0.0F), 0.002F);
  EXPECT_LT(relative(strong, 0.62F, 0.0F), 0.0001F);
  constexpr float diagonal = 0.70710678F;
  EXPECT_NEAR(relative(strong, diagonal * 0.18F, diagonal * 0.18F), 0.5F, 0.025F);
  EXPECT_NEAR(relative(strong, diagonal * 0.09F, -diagonal * 0.09F), 0.5F, 0.025F);
  EXPECT_EQ(data.residuals, originalResiduals);
  EXPECT_TRUE(std::ranges::all_of(strong, [](float sample) { return std::isfinite(sample) && sample >= 0.0F; }));
  EXPECT_EQ(Engine::Renderer::SamplePrismNdfGrid(strong, 1.01F, 0.0F), 0.0F);
  float normalization = 0.0F;
  std::string error;
  ASSERT_TRUE(Engine::Renderer::ComputePrismProjectedEnergyNormalization(strong, normalization, error)) << error;
  EXPECT_NEAR(normalization, 1.0F, 1.0e-5F);

  data.forceIsotropic = true;
  data.ringFilterStrength = 0.0F;
  data.singleLobeStrength = 0.0F;
  data.preserveSingleLobeProfile = true;
  const auto isotropic = Engine::Renderer::BuildCookedPrismNdf(data);
  data.singleLobeStrength = 1.0F;
  const auto preserved = Engine::Renderer::BuildCookedPrismNdf(data);
  ASSERT_EQ(preserved.size(), isotropic.size());
  ASSERT_EQ(preserved.size(), Engine::PrismNdfSampleCount);
  EXPECT_NEAR(relative(preserved, 0.05F, 0.0F), relative(isotropic, 0.05F, 0.0F), 1.0e-5F);
  EXPECT_NEAR(relative(preserved, 0.12F, 0.0F), relative(isotropic, 0.12F, 0.0F), 1.0e-5F);
  EXPECT_LT(relative(preserved, 0.39F, 0.0F), 0.09F);
  float last = 1.0F;
  for (int step = 1; step <= 512; ++step) {
    const float value = relative(preserved, static_cast<float>(step) / 512.0F, 0.0F);
    EXPECT_LE(value, last + 1.0e-6F) << "radial sample " << step;
    last = value;
  }

  data.forceIsotropic = false;
  data.residualsEnabled = false;
  data.zernikeCoefficients[0] = 1.0F;
  const auto basisOnly = Engine::Renderer::BuildCookedPrismNdf(data);
  ASSERT_EQ(basisOnly.size(), strong.size());
  EXPECT_NEAR(relative(basisOnly, 0.5F, 0.0F), std::exp2(-0.25F), 0.005F);
}
