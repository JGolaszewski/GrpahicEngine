#include "runtime/include/PrismNdfInferenceService.h"
#include "../../../modules/runtime/src/PrismNdfInferenceComponents.h"
#include "rendering/include/renderer/PrismNdfMath.h"
#include "PrismNdfInferenceControls.h"

#include <gtest/gtest.h>

#include <filesystem>
#include <array>
#include <cmath>
#include <string>
#include <stdexcept>
#include <vector>

namespace Engine {

TEST(PrismNdfInferenceControlsTests, DirectionalModeMapsToDefaultAnisotropy) {
  const auto isotropic = Runtime::Detail::ParsePrismControlFeatures("polished titanium", false);
  const auto directional = Runtime::Detail::ParsePrismControlFeatures("polished titanium", true);
  EXPECT_FLOAT_EQ(isotropic[1], 0.0F);
  EXPECT_FLOAT_EQ(isotropic[5], 0.0F);
  EXPECT_FLOAT_EQ(directional[1], 1.0F);
  EXPECT_FLOAT_EQ(directional[5], 1.0F);
}

TEST(PrismNdfInferenceControlsTests, ExplicitControlsOverrideDirectionalDefault) {
  const auto features = Runtime::Detail::ParsePrismControlFeatures(
      "roughness=25%, anisotropy=35%, orientation=90 degrees", true);
  EXPECT_FLOAT_EQ(features[0], 0.25F);
  EXPECT_FLOAT_EQ(features[1], 0.35F);
  EXPECT_FLOAT_EQ(features[4], 1.0F);
  EXPECT_FLOAT_EQ(features[5], 1.0F);
  EXPECT_NEAR(features[2], 0.0F, 1.0e-6F);
  EXPECT_NEAR(features[3], -1.0F, 1.0e-6F);
  EXPECT_FLOAT_EQ(features[6], 1.0F);
}

TEST(PrismNdfInferenceControlsTests, RejectsOutOfRangeNumericControls) {
  EXPECT_THROW(Runtime::Detail::ParsePrismControlFeatures("anisotropy=120%", false), std::runtime_error);
}

TEST(PrismNdfInferenceComponentsTests, PreservesDecoderCoefficientsAndResidualWithoutRefitting) {
  std::array<float, PrismNdfCoefficientCount> coefficients{};
  coefficients[0] = 1.0F;
  std::vector<float> residual(PrismNdfSampleCount, 0.0F);
  std::vector<float> compatibilityGrid(PrismNdfSampleCount, 0.0F);
  for (uint32_t row = 0; row < PrismNdfGridSize; ++row) {
    const double y = 2.0 * row / static_cast<double>(PrismNdfGridSize - 1) - 1.0;
    for (uint32_t column = 0; column < PrismNdfGridSize; ++column) {
      const double x = 2.0 * column / static_cast<double>(PrismNdfGridSize - 1) - 1.0;
      const size_t index = static_cast<size_t>(row) * PrismNdfGridSize + column;
      if (x * x + y * y <= 1.0) {
        residual[index] = static_cast<float>(0.2 * x);
        compatibilityGrid[index] = 1.0F + residual[index];
      }
    }
  }

  PrismNdfData output;
  std::vector<float> reconstructed;
  std::string error;
  ASSERT_TRUE(Runtime::Detail::BuildPrismNdfPayloadFromComponents(coefficients, residual, compatibilityGrid, false,
                                                                  output, reconstructed, error))
      << error;
  EXPECT_TRUE(output.baseNonnegative);
  EXPECT_EQ(output.zernikeCoefficients, coefficients);
  EXPECT_EQ(output.residuals, residual);
  EXPECT_EQ(reconstructed, compatibilityGrid);
}

TEST(PrismNdfInferenceComponentsTests, DirectionalRecenterMovesGridCentroidAndKeepsDirectBasis) {
  std::array<float, PrismNdfCoefficientCount> coefficients{};
  coefficients[0] = 1.0F;
  std::vector<float> residual(PrismNdfSampleCount, 0.0F);
  std::vector<float> compatibilityGrid(PrismNdfSampleCount, 0.0F);
  for (uint32_t row = 0; row < PrismNdfGridSize; ++row) {
    const double y = 2.0 * row / static_cast<double>(PrismNdfGridSize - 1) - 1.0;
    for (uint32_t column = 0; column < PrismNdfGridSize; ++column) {
      const double x = 2.0 * column / static_cast<double>(PrismNdfGridSize - 1) - 1.0;
      const size_t index = static_cast<size_t>(row) * PrismNdfGridSize + column;
      if (x * x + y * y <= 1.0) {
        residual[index] = static_cast<float>(0.8 * x);
        compatibilityGrid[index] = 1.0F + residual[index];
      }
    }
  }

  PrismNdfData output;
  std::vector<float> reconstructed;
  std::string error;
  double originalMass = 0.0;
  double originalCenterX = 0.0;
  for (uint32_t row = 0; row < PrismNdfGridSize; ++row) {
    const double y = 2.0 * row / static_cast<double>(PrismNdfGridSize - 1) - 1.0;
    for (uint32_t column = 0; column < PrismNdfGridSize; ++column) {
      const double x = 2.0 * column / static_cast<double>(PrismNdfGridSize - 1) - 1.0;
      const size_t index = static_cast<size_t>(row) * PrismNdfGridSize + column;
      if (x * x + y * y <= 1.0) {
        originalMass += compatibilityGrid[index];
        originalCenterX += compatibilityGrid[index] * x;
      }
    }
  }
  ASSERT_TRUE(Runtime::Detail::BuildPrismNdfPayloadFromComponents(coefficients, residual, compatibilityGrid, true,
                                                                  output, reconstructed, error))
      << error;
  double mass = 0.0;
  double centerX = 0.0;
  for (uint32_t row = 0; row < PrismNdfGridSize; ++row) {
    const double y = 2.0 * row / static_cast<double>(PrismNdfGridSize - 1) - 1.0;
    for (uint32_t column = 0; column < PrismNdfGridSize; ++column) {
      const double x = 2.0 * column / static_cast<double>(PrismNdfGridSize - 1) - 1.0;
      const size_t index = static_cast<size_t>(row) * PrismNdfGridSize + column;
      if (x * x + y * y <= 1.0) {
        mass += reconstructed[index];
        centerX += reconstructed[index] * x;
      }
    }
  }
  EXPECT_TRUE(output.baseNonnegative);
  EXPECT_FALSE(output.equalAngleResiduals);
  EXPECT_EQ(output.zernikeCoefficients, coefficients);
  ASSERT_GT(originalMass, 0.0);
  const double initialOffset = std::abs(originalCenterX / originalMass);
  const double recenteredOffset = std::abs(centerX / mass);
  EXPECT_GT(initialOffset, 0.15);
  EXPECT_LT(recenteredOffset, initialOffset * 0.7);
  EXPECT_NE(output.residuals, residual);

  const auto residualMips = Renderer::BuildPrismNdfResidualMipChain(output.residuals);
  ASSERT_FALSE(residualMips.empty());
  const float previewAtRecenteredHorizon = Renderer::EvaluatePrismNdfPreview(
      output, residualMips, 0.9F, 0.0F, 1.0F / static_cast<float>(PrismNdfGridSize), 1.0F);
  EXPECT_NEAR(previewAtRecenteredHorizon, 0.0F, 0.03F);
}

TEST(PrismNdfInferenceServiceTests, PublicApiIsAvailableInEveryBuild) {
  PrismNdfInferenceService service({});
  EXPECT_EQ(PrismNdfInferenceService::IsAvailable(), ENGINE_ENABLE_PRISM_INFERENCE != 0);
  EXPECT_FALSE(service.Poll(1).has_value());
}

#if !ENGINE_ENABLE_PRISM_INFERENCE
TEST(PrismNdfInferenceServiceTests, DisabledBuildReturnsActionableUnavailableStatus) {
  PrismNdfInferenceService service({});
  auto request = service.Start("rough brushed titanium", false);
  ASSERT_FALSE(request.has_value());
  EXPECT_NE(request.error().Message.find("ENGINE_ENABLE_PRISM_INFERENCE=ON"), std::string::npos);
  EXPECT_NE(request.error().Message.find("prism-inference vcpkg feature"), std::string::npos);
}
#else
TEST(PrismNdfInferenceServiceTests, EnabledBuildRejectsMissingAssetsBeforeQueueing) {
  const auto missingRoot = std::filesystem::temp_directory_path() / "GraphicEngine-missing-prism-runtime";
  PrismNdfInferenceService service({.modelDirectory = missingRoot / "models" / "prism",
                                    .pythonExecutable = missingRoot / "python" / "python.exe",
                                    .tokenizerWorker = missingRoot / "python" / "prism_tokenizer_worker.py"});
  auto request = service.Start("rough brushed titanium", false);
  ASSERT_FALSE(request.has_value());
  EXPECT_NE(request.error().Message.find("runtime assets are missing"), std::string::npos);
  EXPECT_NE(request.error().Message.find((missingRoot / "models" / "prism" / "e5_encoder.onnx").string()),
            std::string::npos);
  EXPECT_NE(request.error().Message.find((missingRoot / "models" / "prism" / "e5_encoder.onnx.data").string()),
            std::string::npos);
  EXPECT_NE(request.error().Message.find((missingRoot / "python" / "python.exe").string()), std::string::npos);
  EXPECT_NE(request.error().Message.find("scripts/stage_prism_runtime.py"), std::string::npos);
}
#endif

} // namespace Engine
