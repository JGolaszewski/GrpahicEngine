#include "PrimitiveMeshGeometry.h"

#include <gtest/gtest.h>

#include <array>
#include <vector>

namespace {

using DirectX::XMLoadFloat3;
using DirectX::XMLoadFloat4;
using DirectX::XMVector3Cross;
using DirectX::XMVector3Dot;
using DirectX::XMVector3LengthSq;
using DirectX::XMVector3Normalize;
using DirectX::XMVectorGetX;
using DirectX::XMVectorLerp;
using DirectX::XMVectorScale;
using DirectX::XMVectorSubtract;
using Engine::Renderer::Vertex;
using Engine::Renderer::PrimitiveMeshGeometry::GenerateSphereData;

TEST(PrimitiveSphereGeometryTests, UvFrameIsOrthonormalAndMatchesBothTextureAxes) {
  constexpr uint32_t stacks = 8;
  constexpr uint32_t slices = 12;
  constexpr uint32_t stride = slices + 1U;
  std::vector<Vertex> vertices;
  std::vector<uint32_t> indices;
  GenerateSphereData(vertices, indices, stacks, slices);
  ASSERT_EQ(vertices.size(), (stacks + 1U) * stride);
  ASSERT_EQ(indices.size(), stacks * slices * 6U);

  for (uint32_t stack = 0; stack <= stacks; ++stack) {
    for (uint32_t slice = 0; slice <= slices; ++slice) {
      const auto& vertex = vertices[stack * stride + slice];
      const auto position = XMLoadFloat3(&vertex.Position);
      const auto normal = XMLoadFloat3(&vertex.Normal);
      const auto tangent = XMLoadFloat4(&vertex.Tangent);
      EXPECT_NEAR(XMVectorGetX(XMVector3LengthSq(normal)), 1.0F, 1.0e-6F);
      EXPECT_NEAR(XMVectorGetX(XMVector3LengthSq(tangent)), 1.0F, 1.0e-6F);
      EXPECT_NEAR(XMVectorGetX(XMVector3Dot(normal, tangent)), 0.0F, 1.0e-6F);
      EXPECT_FLOAT_EQ(vertex.Tangent.w, 1.0F);

      if (stack < stacks) {
        const auto nextV = XMLoadFloat3(&vertices[(stack + 1U) * stride + slice].Position);
        const auto uvBitangent = XMVector3Normalize(XMVectorSubtract(nextV, position));
        EXPECT_GT(XMVectorGetX(XMVector3Dot(XMVector3Cross(normal, tangent), uvBitangent)), 0.97F);
      }
      if (stack > 0 && stack < stacks && slice < slices) {
        const auto nextU = XMLoadFloat3(&vertices[stack * stride + slice + 1U].Position);
        const auto uvTangent = XMVector3Normalize(XMVectorSubtract(nextU, position));
        EXPECT_GT(XMVectorGetX(XMVector3Dot(tangent, uvTangent)), 0.96F);
      }
      if (stack == 0 || stack == stacks) {
        EXPECT_FLOAT_EQ(vertex.Position.x, 0.0F);
        EXPECT_FLOAT_EQ(vertex.Position.z, 0.0F);
        EXPECT_FLOAT_EQ(vertex.Position.y, stack == 0 ? 1.0F : -1.0F);
      }
    }

    const auto& first = vertices[static_cast<size_t>(stack) * stride];
    const auto& last = vertices[stack * stride + slices];
    EXPECT_FLOAT_EQ(first.UV[0].x, 0.0F);
    EXPECT_FLOAT_EQ(last.UV[0].x, 1.0F);
    EXPECT_FLOAT_EQ(first.UV[0].y, last.UV[0].y);
    EXPECT_FLOAT_EQ(first.Position.x, last.Position.x);
    EXPECT_FLOAT_EQ(first.Position.z, last.Position.z);
    EXPECT_FLOAT_EQ(first.Tangent.x, last.Tangent.x);
    EXPECT_FLOAT_EQ(first.Tangent.z, last.Tangent.z);
  }
}

TEST(PrimitiveSphereGeometryTests, InterpolatedFramesKeepANonDegenerateProjectedTangent) {
  std::vector<Vertex> vertices;
  std::vector<uint32_t> indices;
  constexpr std::array tessellations{std::array{2U, 3U}, std::array{8U, 12U}, std::array{64U, 96U}};
  for (const auto& [stacks, slices] : tessellations) {
    GenerateSphereData(vertices, indices, stacks, slices);
    for (size_t triangle = 0; triangle < indices.size(); triangle += 3U) {
      const auto& a = vertices[indices[triangle]];
      const auto& b = vertices[indices[triangle + 1U]];
      const auto& c = vertices[indices[triangle + 2U]];
      for (const float alongEdge : {0.0F, 0.5F, 1.0F}) {
        for (const float towardC : {0.0F, 0.5F, 1.0F}) {
          const auto normal =
              XMVector3Normalize(XMVectorLerp(XMVectorLerp(XMLoadFloat3(&a.Normal), XMLoadFloat3(&b.Normal), alongEdge),
                                              XMLoadFloat3(&c.Normal), towardC));
          const auto tangent = XMVectorLerp(XMVectorLerp(XMLoadFloat4(&a.Tangent), XMLoadFloat4(&b.Tangent), alongEdge),
                                            XMLoadFloat4(&c.Tangent), towardC);
          const auto projected =
              XMVectorSubtract(tangent, XMVectorScale(normal, XMVectorGetX(XMVector3Dot(normal, tangent))));
          EXPECT_GT(XMVectorGetX(XMVector3LengthSq(projected)), 0.15F) << slices << " slices, triangle " << triangle;
        }
      }
    }
  }
}

} // namespace
