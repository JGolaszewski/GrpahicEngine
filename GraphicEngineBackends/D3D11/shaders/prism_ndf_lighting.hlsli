#ifndef ENGINE_PRISM_NDF_LIGHTING
#define ENGINE_PRISM_NDF_LIGHTING

#include "prism_ndf_footprint.hlsli"
#include "prism_ibl_quadrature.hlsli"

float2 PrismNdfGridUv(float2 uv)
{
    // Decoder nodes include both endpoints. Sample them at the actual texel centers.
    return ((uint)g_NdfParams.z & 48u) != 0u ? (uv * 127.0f + 0.5f) / 128.0f : uv;
}

float2 PrismDistributionUv(float2 disk)
{
    if (((uint)g_NdfParams.z & 64u) != 0u)
        disk = float2(length(disk), 0.0f);
    return PrismNdfGridUv(disk * 0.5f + 0.5f);
}

float2 PrismNdfFilterUv(float2 uv)
{
    const uint options = (uint)g_NdfParams.z;
    const float size = 128.0f;
    if ((options & 8u) != 0u) {
        float2 disk = uv * 2.0f - 1.0f;
        const float radius = length(disk);
        if (radius > 1.0e-6f) disk *= (asin(min(radius, 1.0f)) * (2.0f / 3.14159265359f)) / radius;
        uv = disk * 0.5f + 0.5f;
    }
    uv = PrismNdfGridUv(uv);
    const float2 texel = uv * size - 0.5f;
    if ((options & 1u) == 0u) return uv;
    const float2 f = frac(texel);
    const float2 f2 = f * f;
    const float2 warped = f2 * f * (f * (f * 6.0f - 15.0f) + 10.0f);
    return (floor(texel) + warped + 0.5f) / size;
}

void PrismNdfFilterGradients(float2 uv, float2 uvDx, float2 uvDy, out float2 mappedDx, out float2 mappedDy)
{
    const float2 mappedUv = PrismNdfFilterUv(uv);
    mappedDx = PrismNdfFilterUv(uv + uvDx) - mappedUv;
    mappedDy = PrismNdfFilterUv(uv + uvDy) - mappedUv;
}
float SamplePrismResidual(float2 uv, float2 uvDx, float2 uvDy)
{
    float residual = 0.0f;
    [branch]
    if (((uint)g_NdfParams.z & 4u) != 0u)
    {
        residual = g_NdfResidual.SampleGrad(g_NdfResidualSampler, uv, uvDx, uvDy);
    }
    else
    {
        residual = g_NdfResidual.SampleLevel(g_NdfResidualSampler, uv, 0.0f);
    }
    return residual;
}

void PrismFrameForNormal(float3 normal, float3 sourceTangent, float3 sourceBitangent, float handedness,
    out float3 tangent, out float3 bitangent)
{
    const float3 projectedTangent = sourceTangent - normal * dot(normal, sourceTangent);
    // When the shading normal aligns with T, the other material axis still defines the orientation.
    const float3 fromBitangent = cross(sourceBitangent, normal) * handedness;
    tangent = BrdfNormalizeOr(projectedTangent,
        BrdfNormalizeOr(fromBitangent, BrdfTangentForNormal(normal, sourceTangent)));
    bitangent = cross(normal, tangent) * handedness;
}

float3 EvaluatePrismNdfEnvironmentSpecular(float3 normal, float3 viewDirection, float3 tangent,
    float3 bitangent, float handedness, float3 f0, float alpha)
{
    const uint sampleCount = PrismIblSampleCount((uint)g_NdfParams.z);
    const float sampleArea = BRDF_PI / float(sampleCount);
    const float surfaceFootprintX = length(ddx(normal)) + length(ddx(viewDirection));
    const float surfaceFootprintY = length(ddy(normal)) + length(ddy(viewDirection));
    const float horizonNoV = saturate(dot(normal, viewDirection));
    if (horizonNoV <= BRDF_EPSILON) return 0.0f;
    const float noV = max(horizonNoV, BRDF_EPSILON);
    float3 localTangent;
    float3 localBitangent;
    PrismFrameForNormal(normal, tangent, bitangent, handedness, localTangent, localBitangent);
    // Keep the quadrature pattern fixed in the material frame.
    float3 accumulated = 0.0f;
    [loop]
    for (uint index = 0u; index < sampleCount; ++index)
    {
        const float3 diskSample = PrismIblDiskSample(index, sampleCount);
        const float2 disk = diskSample.xy;
        const float radius = sqrt((float(index) + 0.5f) / float(sampleCount));
        const float2 uv = disk * 0.5f + 0.5f;
        const float2 uvDx = float2(surfaceFootprintX, 0.0f) * (radius * 0.5f);
        const float2 uvDy = float2(0.0f, surfaceFootprintY) * (radius * 0.5f);
        const float2 residualUv = PrismNdfFilterUv(uv);
        float2 residualDx;
        float2 residualDy;
        PrismNdfFilterGradients(uv, uvDx, uvDy, residualDx, residualDy);
        const float baseDistribution = g_NdfDistribution.SampleLevel(g_NdfDistributionSampler, PrismDistributionUv(disk), 0.0f);
        float sampledResidual = 0.0f;
        [branch]
        if (((uint)g_NdfParams.z & 32u) == 0u && g_NdfParams.y > 0.5f)
        {
            sampledResidual = SamplePrismResidual(residualUv, residualDx, residualDy);
        }
        const float horizonFade = ((uint)g_NdfParams.z & 2u) != 0u
            ? smoothstep(0.0f, 0.1f, horizonNoV) : 1.0f;
        const float residual = g_NdfParams.y > 0.5f ? sampledResidual * horizonFade : 0.0f;
        const float distribution = max(baseDistribution + residual * g_NdfParams.x, 0.0f);
        const float noH = diskSample.z;
        const float3 halfVector = BrdfNormalizeOr(localTangent * disk.x + localBitangent * disk.y + normal * noH, normal);
        const float voH = dot(viewDirection, halfVector);
        if (distribution > 0.0f && noH > BRDF_EPSILON && voH > 0.0f)
        {
            const float3 lightDirection = 2.0f * voH * halfVector - viewDirection;
            const float noL = dot(normal, lightDirection);
            if (noL > BRDF_EPSILON)
            {
                const float smithDenominator = BrdfSmithGgxDenominator(noV, noL, max(alpha, g_NdfParams.w));
                const float3 fresnel = BrdfFresnelSchlick(f0, voH);
                const float3 radiance = g_EnvironmentPanorama.SampleLevel(
                    g_EnvironmentPanoramaSampler, BrdfEnvironmentUv(lightDirection), 0.0f).rgb;
                const float weight = (2.0f * noL / smithDenominator) * (voH / noH) * sampleArea;
                accumulated += radiance * fresnel * (distribution * weight);
            }
        }
    }
    return accumulated;
}

#endif
