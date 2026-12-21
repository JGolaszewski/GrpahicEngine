#pragma once

#include "rendering/include/renderer/Vertex.h"

#include <cmath>
#include <cstdint>
#include <numbers>
#include <vector>

namespace Engine::Renderer::PrimitiveMeshGeometry {

/// Generates a unit cone with its apex at z=0 and base at z=1.
/// Triangle winding and vertex normals point outward from the side and base.
inline void GenerateConeData(std::vector<Vertex>& outVertices, std::vector<uint32_t>& outIndices, uint32_t segments) {
  outVertices.clear();
  outIndices.clear();

  outVertices.push_back({{0.0F, 0.0F, 0.0F}, {0.0F, 0.0F, -1.0F}, {0.5F, 0.0F}});

  constexpr float twoPi = 6.2831853071795864769F;
  constexpr float inverseSqrtTwo = 0.7071067811865475244F;
  for (uint32_t i = 0; i < segments; ++i) {
    const float u = static_cast<float>(i) / static_cast<float>(segments);
    const float angle = u * twoPi;
    const float x = std::cos(angle);
    const float y = std::sin(angle);
    const DirectX::XMFLOAT3 normal(x * inverseSqrtTwo, y * inverseSqrtTwo, -inverseSqrtTwo);
    outVertices.push_back({{x, y, 1.0F}, normal, {u, 1.0F}});
  }

  outVertices.push_back({{0.0F, 0.0F, 1.0F}, {0.0F, 0.0F, 1.0F}, {0.5F, 0.5F}});
  const uint32_t baseCenter = static_cast<uint32_t>(outVertices.size() - 1);

  for (uint32_t i = 0; i < segments; ++i) {
    const uint32_t a = 1 + i;
    const uint32_t b = 1 + ((i + 1) % segments);

    // Reversing the ring order makes the side face normal point radially out
    // and toward the cone tip (negative z).
    outIndices.push_back(0);
    outIndices.push_back(b);
    outIndices.push_back(a);

    // The base faces toward positive z, away from the cone interior.
    outIndices.push_back(baseCenter);
    outIndices.push_back(a);
    outIndices.push_back(b);
  }
}

/// Generates a unit UV sphere with a seam at +X and per-longitude pole frames.
inline void GenerateSphereData(std::vector<Vertex>& outVertices, std::vector<uint32_t>& outIndices, uint32_t stacks,
                               uint32_t slices) {
  outVertices.clear();
  outIndices.clear();

  constexpr float pi = std::numbers::pi_v<float>;
  constexpr float twoPi = 2.0F * pi;

  for (uint32_t stack = 0; stack <= stacks; ++stack) {
    const float v = static_cast<float>(stack) / static_cast<float>(stacks);
    const float phi = v * pi;

    const float y = std::cos(phi);
    const float radius = (stack == 0 || stack == stacks) ? 0.0F : std::sin(phi);

    for (uint32_t slice = 0; slice <= slices; ++slice) {
      const float u = static_cast<float>(slice) / static_cast<float>(slices);
      // Share the geometric frame at the two UV seam endpoints.
      const float theta = slice == slices ? 0.0F : u * twoPi;
      const float cosTheta = std::cos(theta);
      const float sinTheta = std::sin(theta);
      const DirectX::XMFLOAT3 radial{radius * cosTheta, y, radius * sinTheta};

      // The normalized U derivative has a longitude-dependent limit at each pole.
      // Keep that limit on each duplicated pole vertex. cross(N, T) follows +V.
      auto& vertex = outVertices.emplace_back(radial, radial, DirectX::XMFLOAT2{u, v});
      vertex.Tangent = {-sinTheta, 0.0F, cosTheta, 1.0F};
    }
  }

  const uint32_t ringVertexCount = slices + 1;
  for (uint32_t stack = 0; stack < stacks; ++stack) {
    for (uint32_t slice = 0; slice < slices; ++slice) {
      const uint32_t i0 = (stack * ringVertexCount) + slice;
      const uint32_t i1 = i0 + 1;
      const uint32_t i2 = i0 + ringVertexCount;
      const uint32_t i3 = i2 + 1;

      outIndices.push_back(i0);
      outIndices.push_back(i1);
      outIndices.push_back(i2);

      outIndices.push_back(i1);
      outIndices.push_back(i3);
      outIndices.push_back(i2);
    }
  }
}

} // namespace Engine::Renderer::PrimitiveMeshGeometry
