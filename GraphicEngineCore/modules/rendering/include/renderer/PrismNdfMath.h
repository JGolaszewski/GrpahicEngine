#pragma once

#include "runtime/include/CoreExport.h"
#include "runtime/include/PrismNdfData.h"

#include <span>
#include <string>
#include <vector>

namespace Engine::Renderer {

/// Fits the canonical degree-8 basis with streaming Givens QR and stores a signed residual
/// that reconstructs each in-disk source sample within float storage precision. Returns false
/// for malformed or zero-energy grids, rank-deficient fits, or values that cannot be represented in the payload.
ENGINE_API auto FitPrismNdfPayload(std::span<const float> grid, PrismNdfData& output, std::string& error) -> bool;

/// Computes the projected-disk energy scale using deterministic bilinear midpoint quadrature.
ENGINE_API auto ComputePrismProjectedEnergyNormalization(std::span<const float> grid, float& output, std::string& error)
    -> bool;

/// Evaluates one canonical real Zernike term using recurrence-only polynomial math.
ENGINE_API auto EvaluatePrismZernikeBasis(uint32_t coefficientIndex, double x, double y) noexcept -> double;

/// Builds the complete power-of-two mip chain for a signed residual grid by averaging each 2x2 footprint.
/// Returns an empty chain unless the input contains exactly PrismNdfSampleCount samples.
ENGINE_API auto BuildPrismNdfResidualMipChain(std::span<const float> residuals, bool useDiskCoverage = false)
    -> std::vector<std::vector<float>>;

/// Computes the basis-only unit-energy scale for a v1.1 payload.
ENGINE_API auto ComputePrismBasisNormalization(const PrismNdfData& data) -> float;

/// Translates the disk grid with bilinear zero-fill and masks the destination disk.
ENGINE_API auto TranslatePrismNdfGrid(std::span<const float> grid, const std::array<float, 2>& sourceOffset)
    -> std::vector<float>;

/// Reconstructs, centers and optionally smooths the selected NDF, then normalizes projected energy.
ENGINE_API auto BuildCookedPrismNdf(const PrismNdfData& data) -> std::vector<float>;

/// Samples a cooked projected-disk grid using the decoder node convention.
ENGINE_API auto SamplePrismNdfGrid(std::span<const float> grid, float x, float y,
                                 bool forceIsotropic = false) -> float;

/// Evaluates one Inspector preview sample using the same residual mapping, filtering, mip, and horizon controls as the
/// shaders. `footprint` is the disk-space distance to a neighboring preview sample; mipLevels comes from
/// BuildPrismNdfResidualMipChain. The compatibility overload infers the aligned-view `noV` from the disk coordinate.
ENGINE_API auto EvaluatePrismNdfPreview(const PrismNdfData& data, const std::vector<std::vector<float>>& mipLevels,
                                        float x, float y, float footprint) -> float;
/// Evaluates the preview with the explicit view/normal cosine used by the renderer's residual horizon fade.
ENGINE_API auto EvaluatePrismNdfPreview(const PrismNdfData& data, const std::vector<std::vector<float>>& mipLevels,
                                        float x, float y, float footprint, float noV) -> float;

} // namespace Engine::Renderer
