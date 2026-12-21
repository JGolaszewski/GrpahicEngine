#ifndef ENGINE_MAX_LIGHTS
#define ENGINE_MAX_LIGHTS 8
#endif

#include "brdf_common.hlsli"

cbuffer PerObjectCB : register(b0)
{
    float4x4 g_MVP;
    float4x4 g_World;
    float4x4 g_NormalMatrix;
    float4   g_ObjectParams;
};

// Material buffer
cbuffer MaterialCB : register(b1)
{
    float4 g_BaseColor;
    float4 g_EmissiveMetallic;
    float4 g_SurfaceParams;
    float4 g_SpecularParams;
    uint4  g_ModelFlags;
    float4 g_AlphaParams;
    uint4 g_TextureCoordinates0;
    uint4 g_TextureCoordinates1;
    float4 g_TextureParams;
    float4 g_TextureTransformRows[5];
    float4 g_TextureTransformOffsets[5];
    float4 g_NdfCoefficients[12];
    float4 g_NdfParams;
};

struct LightData
{
    float4   DirectionIntensity;
    float4   ColorUsePosition;
    float4   PositionRange;
    float4   ConeParams;
    float4x4 LightViewProj;
    float4   ShadowParams;
};

cbuffer LightsCB : register(b2)
{
    LightData g_Lights[ENGINE_MAX_LIGHTS];
    uint      g_LightCount;
    uint      g_EnvironmentEnabled;
    float     g_EnvironmentIntensity;
    float     g_AmbientLightIntensity;
    float4    g_AmbientLightColor;
};

cbuffer CameraCB : register(b4)
{
    float4 g_CameraPosition;
    float4 g_AmbientOcclusionParams;
};

Texture2DArray<float>  g_ShadowMaps    : register(t7);
SamplerComparisonState g_ShadowSampler : register(s7);
Texture2D<float4> g_IrradianceMap : register(t8);
SamplerState g_IrradianceSampler : register(s8);
Texture2D<float4> g_PrefilteredEnvironment : register(t9);
SamplerState g_PrefilteredEnvironmentSampler : register(s9);
Texture2D<float2> g_BrdfIntegrationLut : register(t10);
SamplerState g_BrdfIntegrationSampler : register(s10);
Texture2D<float> g_AmbientOcclusionTexture : register(t11);
Texture2D<float> g_NdfResidual : register(t3);
SamplerState g_NdfResidualSampler : register(s3);
Texture2D<float4> g_EnvironmentPanorama : register(t12);
SamplerState g_EnvironmentPanoramaSampler : register(s12);
Texture2D<float> g_NdfDistribution : register(t6);
SamplerState g_NdfDistributionSampler : register(s6);

#include "environment_lighting.hlsli"

float2 PrismNdfGridUv(float2 uv)
{
    // Decoder nodes include both endpoints. Sample them at the actual texel centers.
    return ((uint)g_NdfParams.z & 48u) != 0u ? (uv * 127.0f + 0.5f) / 128.0f : uv;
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
float3 EvaluatePrismNdfEnvironmentSpecular(float3 normal, float3 viewDirection, float3 tangent,
    float3 bitangent, float3 f0, float alpha, float2 pixelPosition)
{
    static const uint SAMPLE_COUNT = 128u;
    static const float GOLDEN_COS = -0.737368878f;
    static const float GOLDEN_SIN = 0.675490294f;
    const float horizonNoV = saturate(dot(normal, viewDirection));
    if (horizonNoV <= BRDF_EPSILON) return 0.0f;
    const float noV = max(horizonNoV, BRDF_EPSILON);
    const float3 localTangent = BrdfTangentForNormal(normal, tangent);
    const float handedness = dot(cross(normal, localTangent), bitangent) < 0.0f ? -1.0f : 1.0f;
    const float3 localBitangent = cross(normal, localTangent) * handedness;
    const float phase = frac(sin(dot(pixelPosition, float2(12.9898f, 78.233f))) * 43758.5453f) * 2.0f * BRDF_PI;
    float2 rotation = float2(cos(phase), sin(phase));
    // The per-pixel phase only stratifies Monte Carlo samples; it is not a texture footprint.
    // Estimate the footprint from coherent surface and view variation so random phase changes do
    // not force unrelated residual samples into coarse mip levels.
    const float surfaceFootprintX = length(ddx(normal)) + length(ddx(viewDirection));
    const float surfaceFootprintY = length(ddy(normal)) + length(ddy(viewDirection));
    float2 golden = float2(GOLDEN_COS, GOLDEN_SIN);
    float3 accumulated = 0.0f;
    [loop]
    for (uint index = 0u; index < SAMPLE_COUNT; ++index)
    {
        const float radius = sqrt((float(index) + 0.5f) / float(SAMPLE_COUNT));
        const float2 disk = rotation * radius;
        const float2 uv = disk * 0.5f + 0.5f;
        const float2 uvDx = float2(surfaceFootprintX, 0.0f) * (radius * 0.5f);
        const float2 uvDy = float2(0.0f, surfaceFootprintY) * (radius * 0.5f);
        const float2 residualUv = PrismNdfFilterUv(uv);
        float2 residualDx;
        float2 residualDy;
        PrismNdfFilterGradients(uv, uvDx, uvDy, residualDx, residualDy);
        const float baseDistribution = g_NdfDistribution.SampleLevel(g_NdfDistributionSampler, PrismNdfGridUv(uv), 0.0f);
        float sampledResidual = 0.0f;
        if (((uint)g_NdfParams.z & 32u) == 0u && g_NdfParams.y > 0.5f)
        {
            sampledResidual = ((uint)g_NdfParams.z & 4u) != 0u
                ? g_NdfResidual.SampleGrad(g_NdfResidualSampler, residualUv, residualDx, residualDy)
                : g_NdfResidual.SampleLevel(g_NdfResidualSampler, residualUv, 0.0f);
        }
        const float horizonFade = ((uint)g_NdfParams.z & 2u) != 0u
            ? smoothstep(0.0f, 0.1f, horizonNoV) : 1.0f;
        const float residual = g_NdfParams.y > 0.5f ? sampledResidual * horizonFade : 0.0f;
        const float distribution = max(baseDistribution + residual * g_NdfParams.x, 0.0f);
        const float noH = sqrt(max(1.0f - dot(disk, disk), 0.0f));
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
                accumulated += radiance * fresnel * (distribution * ((2.0f * noL / smithDenominator) * voH / noH));
            }
        }
        rotation = float2(rotation.x * golden.x - rotation.y * golden.y,
                          rotation.x * golden.y + rotation.y * golden.x);
    }
    return accumulated * (BRDF_PI / float(SAMPLE_COUNT));
}

Texture2D<float4> g_BaseColorMap : register(t0);
SamplerState g_BaseColorSampler : register(s0);
Texture2D<float4> g_NormalMap : register(t1);
SamplerState g_NormalSampler : register(s1);
Texture2D<float4> g_MetallicRoughnessMap : register(t2);
SamplerState g_MetallicRoughnessSampler : register(s2);
Texture2D<float4> g_OcclusionMap : register(t4);
SamplerState g_OcclusionSampler : register(s4);
Texture2D<float4> g_EmissiveMap : register(t5);
SamplerState g_EmissiveSampler : register(s5);

// Input structure
struct VS_OUTPUT
{
    float4 pos      : SV_POSITION;
    float3 normalWS : TEXCOORD0;
    float3 worldPos : TEXCOORD1;
    float2 uv       : TEXCOORD2;
    float4 tangentWS : TEXCOORD3;
    float2 uv1 : TEXCOORD4;
    float4 color : TEXCOORD5;
    float2 uv2 : TEXCOORD6;
    float2 uv3 : TEXCOORD7;
    float2 uv4 : TEXCOORD8;
    float2 uv5 : TEXCOORD9;
    float2 uv6 : TEXCOORD10;
    float2 uv7 : TEXCOORD11;
};

float2 GetTextureCoordinate(uint index, VS_OUTPUT input)
{
    switch (index)
    {
    case 0u: return input.uv;
    case 1u: return input.uv1;
    case 2u: return input.uv2;
    case 3u: return input.uv3;
    case 4u: return input.uv4;
    case 5u: return input.uv5;
    case 6u: return input.uv6;
    default: return input.uv7;
    }
}

float SampleShadowPCF(uint lightIndex, float3 worldPos, float3 normalWS, float3 lightVec)
{
    if (g_ObjectParams.x < 0.5f)
    {
        return 1.0f;
    }

    const LightData light           = g_Lights[lightIndex];
    const float     shadowEnabled   = light.ShadowParams.w;
    const float     shadowMapIndex  = light.ShadowParams.x;
    if (shadowEnabled < 0.5f || shadowMapIndex < 0.0f)
    {
        return 1.0f;
    }

    uint shadowWidth;
    uint shadowHeight;
    uint shadowElements;
    uint shadowLevels;
    g_ShadowMaps.GetDimensions(0, shadowWidth, shadowHeight, shadowElements, shadowLevels);

    float2 texelSize = 1.0f / float2(max(shadowWidth, 1), max(shadowHeight, 1));

    const float NdotL        = saturate(dot(normalWS, lightVec));
    const float bias         = light.ShadowParams.y + (1.0f - NdotL) * light.ShadowParams.z;
    float2 uv = 0.0f;
    float compareDepth = 1.0f;
    float slice = shadowMapIndex;
    if (light.ConeParams.z > 0.5f)
    {
        const float3 fromLight = worldPos - light.PositionRange.xyz;
        const float3 magnitude = abs(fromLight);
        const float major = max(magnitude.x, max(magnitude.y, magnitude.z));
        if (major <= 1e-5f || major > light.PositionRange.w)
        {
            return 1.0f;
        }
        float2 faceUv;
        if (magnitude.x >= magnitude.y && magnitude.x >= magnitude.z)
        {
            if (fromLight.x >= 0.0f) { slice += 0.0f; faceUv = float2(-fromLight.z, -fromLight.y) / major; }
            else                    { slice += 1.0f; faceUv = float2(fromLight.z, -fromLight.y) / major; }
        }
        else if (magnitude.y >= magnitude.z)
        {
            if (fromLight.y >= 0.0f) { slice += 2.0f; faceUv = float2(fromLight.x, fromLight.z) / major; }
            else                    { slice += 3.0f; faceUv = float2(fromLight.x, -fromLight.z) / major; }
        }
        else
        {
            if (fromLight.z >= 0.0f) { slice += 4.0f; faceUv = float2(fromLight.x, -fromLight.y) / major; }
            else                    { slice += 5.0f; faceUv = float2(-fromLight.x, -fromLight.y) / major; }
        }
        uv = faceUv * 0.5f + 0.5f;
        const float nearPlane = 0.05f;
        const float farPlane = max(light.PositionRange.w, nearPlane + 0.01f);
        const float pointDepth = farPlane / (farPlane - nearPlane) -
                                 (farPlane * nearPlane) / ((farPlane - nearPlane) * major);
        compareDepth = saturate(pointDepth - bias);
    }
    else
    {
        const float4 lightClip = mul(float4(worldPos, 1.0f), light.LightViewProj);
        if (abs(lightClip.w) < 1e-5f) return 1.0f;
        const float3 lightNdc = lightClip.xyz / lightClip.w;
        if (lightNdc.x < -1.0f || lightNdc.x > 1.0f || lightNdc.y < -1.0f || lightNdc.y > 1.0f ||
            lightNdc.z < 0.0f || lightNdc.z > 1.0f) return 1.0f;
        uv = lightNdc.xy * float2(0.5f, -0.5f) + 0.5f;
        compareDepth = saturate(lightNdc.z - bias);
    }
    float       visibility = 0.0f;

    [unroll]
    for (int y = -1; y <= 1; ++y)
    {
        [unroll]
        for (int x = -1; x <= 1; ++x)
        {
            float2 sampleUv = uv + float2((float)x, (float)y) * texelSize;
            visibility += g_ShadowMaps.SampleCmpLevelZero(g_ShadowSampler, float3(sampleUv, slice), compareDepth);
        }
    }

    return visibility / 9.0f;
}

// MAIN PIXEL SHADER FUNCTION
struct PS_OUTPUT
{
    float4 FinalColor : SV_TARGET0;
    float Depth : SV_TARGET1;
    float4 WorldNormal : SV_TARGET2;
    float4 SpecularLighting : SV_TARGET3;
    float4 DiffuseLighting : SV_TARGET4;
};

PS_OUTPUT main_ps(VS_OUTPUT input, bool isFrontFace : SV_IsFrontFace)
{
    PS_OUTPUT output;
    const float2 uvBase = GetTextureCoordinate(g_TextureCoordinates0.x, input);
    const float2 uvNormal = GetTextureCoordinate(g_TextureCoordinates0.y, input);
    const float2 uvMetallicRoughness = GetTextureCoordinate(g_TextureCoordinates0.z, input);
    const float2 uvOcclusion = GetTextureCoordinate(g_TextureCoordinates0.w, input);
    const float2 uvEmissive = GetTextureCoordinate(g_TextureCoordinates1.x, input);
    const float2 baseUv = float2(dot(uvBase, g_TextureTransformRows[0].xy),
                                 dot(uvBase, g_TextureTransformRows[0].zw)) + g_TextureTransformOffsets[0].xy;
    const float2 normalUv = float2(dot(uvNormal, g_TextureTransformRows[1].xy),
                                   dot(uvNormal, g_TextureTransformRows[1].zw)) + g_TextureTransformOffsets[1].xy;
    const float2 mrUv = float2(dot(uvMetallicRoughness, g_TextureTransformRows[2].xy),
                               dot(uvMetallicRoughness, g_TextureTransformRows[2].zw)) + g_TextureTransformOffsets[2].xy;
    const float2 occlusionUv = float2(dot(uvOcclusion, g_TextureTransformRows[3].xy),
                                      dot(uvOcclusion, g_TextureTransformRows[3].zw)) + g_TextureTransformOffsets[3].xy;
    const float2 emissiveUv = float2(dot(uvEmissive, g_TextureTransformRows[4].xy),
                                     dot(uvEmissive, g_TextureTransformRows[4].zw)) + g_TextureTransformOffsets[4].xy;
    const float4 baseColorSample = g_BaseColorMap.Sample(g_BaseColorSampler, baseUv);
    const float4 metallicRoughnessSample = g_MetallicRoughnessMap.Sample(g_MetallicRoughnessSampler, mrUv);
    const float occlusionSample = g_OcclusionMap.Sample(g_OcclusionSampler, occlusionUv).r;
    const float3 emissiveSample = g_EmissiveMap.Sample(g_EmissiveSampler, emissiveUv).rgb;
    const float4 baseColorFactor = g_BaseColor * input.color;
    const float3 baseColor = baseColorFactor.rgb * baseColorSample.rgb;
    const float baseAlpha = baseColorFactor.a * baseColorSample.a;
    if ((g_ModelFlags.w & 0xffu) == 1u && baseAlpha < g_AlphaParams.x)
    {
        discard;
    }

    const bool flipBackfaceNormal = (g_ModelFlags.w & 0x100u) != 0u && !isFrontFace;

    if (g_ObjectParams.y > 0.5f)
    {
        const float3 unlit = baseColor + g_EmissiveMetallic.rgb * emissiveSample;
        output.FinalColor = float4(unlit, baseAlpha);
        output.Depth = input.pos.z;
        float3 unlitNormal = BrdfNormalizeOr(input.normalWS, float3(0.0f, 0.0f, 1.0f));
        if (flipBackfaceNormal) unlitNormal = -unlitNormal;
        output.WorldNormal = float4(unlitNormal, 1.0f);
        output.SpecularLighting = float4(0.0f, 0.0f, 0.0f, baseAlpha);
        output.DiffuseLighting = float4(unlit, baseAlpha);
        return output;
    }

    float3 geometricNormal = BrdfNormalizeOr(input.normalWS, float3(0.0f, 0.0f, 1.0f));
    float3 tangentInput = input.tangentWS.xyz;
    float tangentHandedness = input.tangentWS.w < 0.0f ? -1.0f : 1.0f;
    if (flipBackfaceNormal)
    {
        geometricNormal = -geometricNormal;
        tangentInput = -tangentInput;
        tangentHandedness = -tangentHandedness;
    }
    const float3 materialTangent = BrdfTangentForNormal(geometricNormal, tangentInput);
    const float3 materialBitangent = cross(geometricNormal, materialTangent) * tangentHandedness;
    float3 normalMapTangent = materialTangent;
    float normalMapHandedness = tangentHandedness;
    BrdfApplyUvTransformToTangentFrame(geometricNormal, g_TextureTransformRows[1], normalMapTangent,
        normalMapHandedness);
    const float3 normalMapBitangent = cross(geometricNormal, normalMapTangent) * normalMapHandedness;
    float3 tangentNormal = g_NormalMap.Sample(g_NormalSampler, normalUv).xyz * 2.0f - 1.0f;
    tangentNormal.xy *= g_TextureParams.x;
    float3 N = BrdfNormalizeOr(normalMapTangent * tangentNormal.x + normalMapBitangent * tangentNormal.y +
        geometricNormal * tangentNormal.z, geometricNormal);
    const bool isSpecularGlossiness = (g_ModelFlags.z & 0x100u) != 0u;
    float  metallic = saturate(g_EmissiveMetallic.w * metallicRoughnessSample.b);
    const float roughness = isSpecularGlossiness
        ? saturate(1.0f - (1.0f - g_SurfaceParams.x) * metallicRoughnessSample.a)
        : saturate(g_SurfaceParams.x * metallicRoughnessSample.g);
    const float alpha = max(roughness * roughness, BRDF_MIN_ALPHA);
    const float ior = max(g_SurfaceParams.w, 1.0f);
    const float iorRatio = (ior - 1.0f) / (ior + 1.0f);
    const float3 dielectricF0 = (g_ModelFlags.z & 0xffu) == 1u
        ? saturate(g_SpecularParams.rgb)
        : float3(iorRatio * iorRatio, iorRatio * iorRatio, iorRatio * iorRatio);
    const float3 specularF0 = isSpecularGlossiness
        ? saturate(g_SpecularParams.rgb * metallicRoughnessSample.rgb)
        : dielectricF0;
    const float3 diffuseColor = isSpecularGlossiness
        ? baseColor * (1.0f - max(specularF0.r, max(specularF0.g, specularF0.b)))
        : baseColor * (1.0f - metallic);
    const float3 V = g_CameraPosition.xyz - input.worldPos;

    float3 diffuseAccum = 0.0f;
    float3 specAccum    = 0.0f;

    [unroll(8)]
    for (uint i = 0; i < ENGINE_MAX_LIGHTS; ++i)
    {
        if (i >= g_LightCount) continue;
        float3 lightDir   = normalize(g_Lights[i].DirectionIntensity.xyz);
        float  intensity  = g_Lights[i].DirectionIntensity.w;
        float3 lightColor = g_Lights[i].ColorUsePosition.rgb;
        float  usePosition = g_Lights[i].ColorUsePosition.w;
        float  lightType = g_Lights[i].ConeParams.z;

        float3 L            = normalize(-lightDir);
        float  attenuation  = 1.0f;

        if (lightType == 1.0f)
        {
            const float3 lightPosition = g_Lights[i].PositionRange.xyz;
            const float range = max(g_Lights[i].PositionRange.w, 0.001f);
            const float3 toLight = lightPosition - input.worldPos;
            const float distance = length(toLight);
            if (distance <= 0.0001f)
            {
                continue;
            }
            attenuation = BrdfInverseSquareRangeAttenuation(distance, range);
            if (attenuation <= 0.0f)
            {
                continue;
            }
            L = toLight / max(distance, 0.0001f);
        }
        else if (usePosition > 0.5f)
        {
            float3 lightPosition = g_Lights[i].PositionRange.xyz;
            float  range         = max(g_Lights[i].PositionRange.w, 0.001f);
            float3 toLight       = lightPosition - input.worldPos;
            float  distance      = length(toLight);

            if (distance <= 0.0001f)
            {
                continue;
            }

            if (distance > range)
            {
                continue;
            }

            L = toLight / max(distance, 0.0001f);
            float radial = saturate(1.0f - (distance / range));
            attenuation *= radial * radial;

            float3 lightToPixel    = normalize(input.worldPos - lightPosition);
            float  cone            = dot(lightDir, lightToPixel);
            float  innerCos        = g_Lights[i].ConeParams.x;
            float  outerCos        = g_Lights[i].ConeParams.y;
            float  coneAttenuation = smoothstep(outerCos, innerCos, cone);
            attenuation *= coneAttenuation;
        }

        float shadow   = SampleShadowPCF(i, input.worldPos, N, L);


        BrdfQuery query = BuildBrdfQuery(N, V, L);
        const float3 brdfBaseColor = isSpecularGlossiness ? diffuseColor : baseColor;
        const float brdfMetallic = isSpecularGlossiness ? 0.0f : metallic;
        const float3 brdfF0 = isSpecularGlossiness ? specularF0 : dielectricF0;
        const float diffuseFresnelWeight = isSpecularGlossiness ? 0.0f : 1.0f;
        float3 diffuseBrdf;
        float3 specularBrdf;
        if (g_ModelFlags.y == 9u)
        {
            PrismUpdateHalfVector(query);
            const float3 ndfTangent = BrdfTangentForNormal(N, materialTangent);
            const float ndfHandedness = dot(cross(N, ndfTangent), materialBitangent) < 0.0f ? -1.0f : 1.0f;
            const float3 ndfBitangent = cross(N, ndfTangent) * ndfHandedness;
            const float2 ndfCoord = float2(dot(query.H, ndfTangent), dot(query.H, ndfBitangent));
            const float2 residualUv = PrismNdfFilterUv(ndfCoord * 0.5f + 0.5f);
            float residual = 0.0f;
            if (g_NdfParams.y > 0.5f && ((uint)g_NdfParams.z & 32u) == 0u) {
                residual = ((uint)g_NdfParams.z & 4u) != 0u
                    ? g_NdfResidual.SampleGrad(g_NdfResidualSampler, residualUv, ddx(residualUv), ddy(residualUv))
                    : g_NdfResidual.SampleLevel(g_NdfResidualSampler, residualUv, 0.0f);
                if (((uint)g_NdfParams.z & 2u) != 0u) residual *= smoothstep(0.0f, 0.1f, query.NoV);
            }
            float distribution = 0.0f;
            if (dot(ndfCoord, ndfCoord) <= 1.0f)
            {
                if (((uint)g_NdfParams.z & 48u) != 0u)
                {
                    const float baseDistribution = g_NdfDistribution.SampleLevel(g_NdfDistributionSampler,
                        PrismNdfGridUv(ndfCoord * 0.5f + 0.5f), 0.0f);
                    distribution = max(baseDistribution + residual * g_NdfParams.x, 0.0f);
                }
                else
                {
                    distribution = PrismZernikeNdf(ndfCoord, g_NdfCoefficients, residual, g_NdfParams.x, false);
                }
            }
            float3 incidentSpecular;
            EvaluatePrismDirectComponents(query, brdfBaseColor, brdfMetallic, brdfF0, max(alpha, g_NdfParams.w),
                distribution, diffuseFresnelWeight, diffuseBrdf, incidentSpecular);
            specAccum += incidentSpecular * lightColor * (intensity * attenuation * shadow);
            specularBrdf = 0.0f;
        }
        else if (g_ModelFlags.y == 6u)
        {
            const float3 ndfTangent = BrdfTangentForNormal(N, materialTangent);
            const float ndfHandedness = dot(cross(N, ndfTangent), materialBitangent) < 0.0f ? -1.0f : 1.0f;
            const float3 ndfBitangent = cross(N, ndfTangent) * ndfHandedness;
            EvaluateAshikhminShirleyBrdfComponents(query, ndfTangent, ndfBitangent, brdfBaseColor, brdfMetallic,
                brdfF0, g_SpecularParams.w, g_AlphaParams.y, diffuseFresnelWeight, diffuseBrdf, specularBrdf);
        }
        else if (g_ModelFlags.y == 2u)
        {
            EvaluateGtrBrdfComponents(query, brdfBaseColor, brdfMetallic, brdfF0, alpha,
                g_SurfaceParams.z, diffuseFresnelWeight, diffuseBrdf, specularBrdf);
        }
        else if (g_ModelFlags.y == 3u)
        {
            EvaluateBeckmannBrdfComponents(query, brdfBaseColor, brdfMetallic, brdfF0, alpha,
                diffuseFresnelWeight, diffuseBrdf, specularBrdf);
        }
        else if (g_ModelFlags.y == 4u)
        {
            EvaluateGaussBrdfComponents(query, brdfBaseColor, brdfMetallic, brdfF0, alpha,
                diffuseFresnelWeight, diffuseBrdf, specularBrdf);
        }
        else if (g_ModelFlags.y == 5u)
        {
            EvaluateBlinnPhongBrdfComponents(query, brdfBaseColor, brdfMetallic, brdfF0, alpha,
                diffuseFresnelWeight, diffuseBrdf, specularBrdf);
        }
        else if (g_ModelFlags.y == 7u)
        {
            EvaluateSchlickBrdfComponents(query, brdfBaseColor, brdfMetallic, brdfF0, alpha,
                diffuseFresnelWeight, diffuseBrdf, specularBrdf);
        }
        else if (g_ModelFlags.y == 8u)
        {
            EvaluateSawickiBrdfComponents(query, brdfBaseColor, brdfMetallic, brdfF0, alpha, g_AlphaParams.z,
                diffuseFresnelWeight, diffuseBrdf, specularBrdf);
        }
        else
        {
            EvaluateGgxBrdfComponents(query, brdfBaseColor, brdfMetallic, brdfF0, alpha,
                diffuseFresnelWeight, diffuseBrdf, specularBrdf);
        }
        const float3 lightScale = lightColor * (query.NoL * intensity * attenuation * shadow);
        diffuseAccum += diffuseBrdf * lightScale;
        specAccum += specularBrdf * lightScale;

    }

    const float occlusion = lerp(1.0f, occlusionSample, saturate(g_TextureParams.y));
    float3 ambientDiffuse = 0.0f;
    float3 ambientSpecular = 0.0f;
    if (g_EnvironmentEnabled != 0)
    {
        const float3 viewDirection = BrdfNormalizeOr(V, N);
        const float3 reflectionDirection = reflect(-viewDirection, N);
        const float3 irradiance = g_IrradianceMap.SampleLevel(g_IrradianceSampler,
            BrdfEnvironmentUv(N), 0.0f).rgb;
        uint environmentWidth;
        uint environmentHeight;
        uint environmentMipLevels;
        g_PrefilteredEnvironment.GetDimensions(0, environmentWidth, environmentHeight, environmentMipLevels);
        const float environmentMip = saturate(roughness) * float(max(environmentMipLevels, 1u) - 1u);
        const float3 prefiltered = g_PrefilteredEnvironment.SampleLevel(g_PrefilteredEnvironmentSampler,
            BrdfEnvironmentUv(reflectionDirection), environmentMip).rgb;
        const float2 brdfIntegration = g_BrdfIntegrationLut.Sample(g_BrdfIntegrationSampler,
            float2(saturate(dot(N, viewDirection)), saturate(roughness)));
        const float3 iblF0 = isSpecularGlossiness ? specularF0 : lerp(dielectricF0, baseColor, metallic);
        const float diffuseFresnelWeight = isSpecularGlossiness ? 0.0f : 1.0f;
        if (g_ModelFlags.y == 9u)
        {
            if (dot(N, viewDirection) > BRDF_EPSILON)
            {
                const float3 fresnel = BrdfFresnelSchlickRoughness(
                    iblF0, saturate(dot(N, viewDirection)), saturate(roughness));
                ambientDiffuse = irradiance * diffuseColor * lerp(1.0f, 1.0f - fresnel, diffuseFresnelWeight) /
                    BRDF_PI * occlusion;
                ambientSpecular = EvaluatePrismNdfEnvironmentSpecular(N, viewDirection, materialTangent, materialBitangent,
                    iblF0, alpha, input.pos.xy) * occlusion;
            }
        }
        else if (g_ModelFlags.y != 1u)
        {
            if (dot(N, viewDirection) > BRDF_EPSILON)
            {
                const float3 fresnel = BrdfFresnelSchlickRoughness(
                    iblF0, saturate(dot(N, viewDirection)), saturate(roughness));
                ambientDiffuse = irradiance * diffuseColor * lerp(1.0f, 1.0f - fresnel, diffuseFresnelWeight) /
                    BRDF_PI * occlusion;
                ambientSpecular = EvaluateAnalyticNdfEnvironmentSpecular(g_ModelFlags.y, N, viewDirection,
                    materialTangent, materialBitangent, iblF0, roughness, g_SpecularParams.w, g_AlphaParams.y,
                    g_SurfaceParams.z, g_AlphaParams.z, input.pos.xy) * occlusion;
            }
        }
        else
        {
            EvaluateSplitSumIblComponents(irradiance, prefiltered, brdfIntegration, N, viewDirection,
                diffuseColor, iblF0, saturate(roughness), diffuseFresnelWeight, occlusion, ambientDiffuse, ambientSpecular);
        }
    }
    float3 sceneAmbientDiffuse = diffuseColor * g_AmbientLightColor.rgb * max(g_AmbientLightIntensity, 0.0f);
    float3 emissive = g_EmissiveMetallic.rgb * emissiveSample;

    if (g_AmbientOcclusionParams.x > 0.5f)
    {
        const float ambientOcclusion = g_AmbientOcclusionTexture.Load(int3(int2(input.pos.xy), 0));
        ambientDiffuse *= ambientOcclusion;
        sceneAmbientDiffuse *= ambientOcclusion;
    }
    const float3 diffuseLighting = (ambientDiffuse * max(g_EnvironmentIntensity, 0.0f)) + sceneAmbientDiffuse +
                                   diffuseAccum + emissive;
    const float3 specularLighting = (ambientSpecular * max(g_EnvironmentIntensity, 0.0f)) + specAccum;
    output.FinalColor = float4(diffuseLighting + specularLighting, baseAlpha);
    output.Depth = input.pos.z;
    output.WorldNormal = float4(N, 1.0f);
    output.SpecularLighting = float4(specularLighting, baseAlpha);
    output.DiffuseLighting = float4(diffuseLighting, baseAlpha);
    return output;
}
