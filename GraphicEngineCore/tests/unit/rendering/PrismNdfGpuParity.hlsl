#include "brdf_common.hlsli"
#include "prism_ndf_footprint.hlsli"

struct PrismNdfCase
{
    float4 coefficients[12];
    float2 diskCoord;
    float residual;
    float normalization;
    uint clampBaseNonnegative;
    uint footprintMode;
    float2 dx;
    float2 dy;
};

StructuredBuffer<PrismNdfCase> g_Cases : register(t0);
RWStructuredBuffer<float> g_Results : register(u0);
Texture2D<float> g_AffineGrid : register(t1);
SamplerState g_GridSampler : register(s0);

[numthreads(64, 1, 1)]
void main_cs(uint3 dispatchThreadId : SV_DispatchThreadID)
{
    uint caseCount;
    uint caseStride;
    g_Cases.GetDimensions(caseCount, caseStride);
    if (dispatchThreadId.x >= caseCount)
    {
        return;
    }

    const PrismNdfCase testCase = g_Cases[dispatchThreadId.x];
    if (testCase.footprintMode != 0u)
    {
        g_Results[dispatchThreadId.x] = SamplePrismNdfFootprint(g_AffineGrid, g_GridSampler, testCase.diskCoord,
            testCase.dx, testCase.dy, testCase.footprintMode == 2u);
        return;
    }
    g_Results[dispatchThreadId.x] = PrismZernikeNdf(
        testCase.diskCoord, testCase.coefficients, testCase.residual, testCase.normalization,
        testCase.clampBaseNonnegative != 0u);
}
