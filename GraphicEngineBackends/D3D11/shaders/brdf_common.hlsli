#ifndef ENGINE_BRDF_COMMON_HLSLI
#define ENGINE_BRDF_COMMON_HLSLI

static const float BRDF_PI = 3.14159265358979323846f;
static const float BRDF_EPSILON = 1.0e-6f;
static const float BRDF_MIN_ALPHA = 1.0e-3f;
static const float BRDF_MIN_GTR_GAMMA = 1.0f;
static const float BRDF_MAX_GTR_GAMMA = 8.0f;
static const uint PRISM_ZERNIKE_DEGREE = 8u;
static const uint PRISM_ZERNIKE_COEFFICIENT_COUNT = 45u;

// Evaluates the real, unnormalised Zernike basis used by the PRISM decoder.
// Coefficients are ordered by n=0..8 and m=-n,-n+2,...,n. Negative m uses
// the sine component and non-negative m uses cosine (m=0 is the radial term).
// Jacobi recurrence avoids factorials, per-pixel trigonometry and atan2.
float PrismJacobiP(uint order, float alpha, float beta, float x)
{
    if (order == 0u)
    {
        return 1.0f;
    }

    float previousPrevious = 1.0f;
    float previous = 0.5f * (alpha - beta + (alpha + beta + 2.0f) * x);
    if (order == 1u)
    {
        return previous;
    }

    [unroll]
    for (uint index = 2u; index <= order; ++index)
    {
        const float k = float(index);
        const float twoKAlphaBeta = 2.0f * k + alpha + beta;
        const float denominator = 2.0f * k * (k + alpha + beta) * (twoKAlphaBeta - 2.0f);
        const float first = (twoKAlphaBeta - 1.0f) *
            (twoKAlphaBeta * (twoKAlphaBeta - 2.0f) * x + alpha * alpha - beta * beta) * previous;
        const float second = 2.0f * (k + alpha - 1.0f) * (k + beta - 1.0f) * twoKAlphaBeta * previousPrevious;
        const float current = (first - second) / denominator;
        previousPrevious = previous;
        previous = current;
    }
    return previous;
}

float PrismZernikeBasis(uint n, int signedM, float2 diskCoord)
{
    const uint m = uint(abs(signedM));
    const float radiusSquared = dot(diskCoord, diskCoord);
    if (radiusSquared > 1.0f || m > n || ((n - m) & 1u) != 0u)
    {
        return 0.0f;
    }

    const uint radialOrder = (n - m) / 2u;
    const float radialPolynomial =
        PrismJacobiP(radialOrder, 0.0f, float(m), 2.0f * radiusSquared - 1.0f);

    // (x + iy)^m gives r^m*cos(m*phi) and r^m*sin(m*phi) directly.
    float2 complexPower = float2(1.0f, 0.0f);
    [unroll]
    for (uint power = 0u; power < PRISM_ZERNIKE_DEGREE; ++power)
    {
        if (power < m)
        {
            complexPower = float2(complexPower.x * diskCoord.x - complexPower.y * diskCoord.y,
                                  complexPower.x * diskCoord.y + complexPower.y * diskCoord.x);
        }
    }
    const float realBasis = signedM < 0 ? complexPower.y : complexPower.x;
    return radialPolynomial * realBasis;
}

float PrismZernikeNdf(float2 diskCoord, float4 packedCoefficients[12], float signedResidual,
    float normalization, bool clampBaseNonnegative)
{
    float base = 0.0f;
    uint coefficientIndex = 0u;
    [unroll]
    for (uint n = 0u; n <= PRISM_ZERNIKE_DEGREE; ++n)
    {
        [unroll]
        for (int m = -int(n); m <= int(n); m += 2)
        {
            const float coefficient = packedCoefficients[coefficientIndex >> 2u][coefficientIndex & 3u];
            base += coefficient * PrismZernikeBasis(n, m, diskCoord);
            ++coefficientIndex;
        }
    }

    if (clampBaseNonnegative) base = max(base, 0.0f);
    const float diskMask = dot(diskCoord, diskCoord) <= 1.0f ? 1.0f : 0.0f;
    return max(base + signedResidual, 0.0f) * diskMask * normalization;
}

struct BrdfQuery
{
    float3 N;
    float3 V;
    float3 L;
    float3 H;
    float NoV;
    float NoL;
    float NoH;
    float VoH;
};

float3 BrdfNormalizeOr(float3 value, float3 fallback)
{
    const float lengthSquared = dot(value, value);
    return lengthSquared > BRDF_EPSILON ? value * rsqrt(lengthSquared) : fallback;
}

float3 BrdfTangentForNormal(float3 normal, float3 tangent)
{
    const float3 n = BrdfNormalizeOr(normal, float3(0.0f, 0.0f, 1.0f));
    const float3 projected = tangent - n * dot(n, tangent);
    const float3 fallbackAxis = abs(n.y) < 0.9f ? float3(0.0f, 1.0f, 0.0f) : float3(1.0f, 0.0f, 0.0f);
    const float3 fallbackTangent = BrdfNormalizeOr(cross(fallbackAxis, n), float3(1.0f, 0.0f, 0.0f));
    return BrdfNormalizeOr(projected, fallbackTangent);
}

void BrdfApplyUvTransformToTangentFrame(float3 normal, float4 uvTransform, inout float3 tangent,
    inout float handedness)
{
    const float determinant = uvTransform.x * uvTransform.w - uvTransform.y * uvTransform.z;
    if (!isfinite(determinant) || abs(determinant) <= 1.0e-20f) return;

    const float3 safeNormal = BrdfNormalizeOr(normal, float3(0.0f, 0.0f, 1.0f));
    const float3 sourceTangent = BrdfTangentForNormal(safeNormal, tangent);
    const float3 sourceBitangent = cross(safeNormal, sourceTangent) * handedness;
    // Match the normalized tangent basis generated from transformed UV coordinates.
    const float3 transformedTangent =
        (sourceTangent * uvTransform.w - sourceBitangent * uvTransform.z) / determinant;
    tangent = BrdfTangentForNormal(safeNormal, transformedTangent);
    handedness *= determinant < 0.0f ? -1.0f : 1.0f;
}

BrdfQuery BuildBrdfQuery(float3 normal, float3 view, float3 light)
{
    BrdfQuery query;
    query.N = BrdfNormalizeOr(normal, float3(0.0f, 0.0f, 1.0f));
    query.V = BrdfNormalizeOr(view, query.N);
    query.L = BrdfNormalizeOr(light, query.N);
    query.H = BrdfNormalizeOr(query.V + query.L, query.N);
    query.NoV = saturate(dot(query.N, query.V));
    query.NoL = saturate(dot(query.N, query.L));
    query.NoH = saturate(dot(query.N, query.H));
    query.VoH = saturate(dot(query.V, query.H));
    return query;
}

float3 BrdfFresnelSchlick(float3 f0, float voH)
{
    const float fresnelWeight = pow(1.0f - saturate(voH), 5.0f);
    return f0 + (1.0f - f0) * fresnelWeight;
}

float3 BrdfFresnelSchlickRoughness(float3 f0, float noV, float roughness)
{
    const float3 grazing = max(1.0f - roughness, f0);
    const float fresnelWeight = pow(1.0f - saturate(noV), 5.0f);
    return f0 + (grazing - f0) * fresnelWeight;
}

float2 BrdfEnvironmentUv(float3 direction)
{
    const float3 safeDirection = BrdfNormalizeOr(direction, float3(0.0f, 1.0f, 0.0f));
    const float longitude = atan2(safeDirection.z, safeDirection.x) / (2.0f * BRDF_PI) + 0.5f;
    const float latitude = acos(clamp(safeDirection.y, -1.0f, 1.0f)) / BRDF_PI;
    return float2(frac(longitude), latitude);
}

float3 EvaluateSplitSumIbl(float3 diffuseIrradiance, float3 prefilteredRadiance, float2 brdfIntegration,
    float3 normal, float3 view, float3 diffuseColor, float3 f0, float roughness, float diffuseFresnelWeight,
    float occlusion)
{
    const float rawNoV = dot(normal, view);
    if (rawNoV <= BRDF_EPSILON) return 0.0f;
    const float noV = saturate(rawNoV);
    const float3 fresnel = BrdfFresnelSchlickRoughness(f0, noV, roughness);
    const float3 diffuse = diffuseIrradiance * diffuseColor *
        lerp(1.0f, 1.0f - fresnel, saturate(diffuseFresnelWeight)) / BRDF_PI;
    const float3 specular = prefilteredRadiance * (f0 * brdfIntegration.x + brdfIntegration.y);
    return (diffuse + specular) * saturate(occlusion);
}

void EvaluateSplitSumIblComponents(float3 diffuseIrradiance, float3 prefilteredRadiance, float2 brdfIntegration,
    float3 normal, float3 view, float3 diffuseColor, float3 f0, float roughness, float diffuseFresnelWeight, float occlusion,
    out float3 diffuse, out float3 specular)
{
    const float rawNoV = dot(normal, view);
    if (rawNoV <= BRDF_EPSILON)
    {
        diffuse = 0.0f;
        specular = 0.0f;
        return;
    }
    const float noV = saturate(rawNoV);
    const float3 fresnel = BrdfFresnelSchlickRoughness(f0, noV, roughness);
    diffuse = diffuseIrradiance * diffuseColor * lerp(1.0f, 1.0f - fresnel, saturate(diffuseFresnelWeight)) /
        BRDF_PI * saturate(occlusion);
    specular = prefilteredRadiance * (f0 * brdfIntegration.x + brdfIntegration.y) * saturate(occlusion);
}

float BrdfSmithGgxDenominator(float noV, float noL, float alpha)
{
    const float safeNoV = saturate(noV);
    const float safeNoL = saturate(noL);
    const float safeAlpha = max(alpha, BRDF_MIN_ALPHA);
    const float alphaSquared = safeAlpha * safeAlpha;
    const float smithV = safeNoL * sqrt(max(alphaSquared + (1.0f - alphaSquared) * safeNoV * safeNoV, 0.0f));
    const float smithL = safeNoV * sqrt(max(alphaSquared + (1.0f - alphaSquared) * safeNoL * safeNoL, 0.0f));
    return smithV + smithL;
}

float BrdfSmithGgxCorrelated(float noV, float noL, float alpha)
{
    const float denominator = BrdfSmithGgxDenominator(noV, noL, alpha);
    return denominator > BRDF_EPSILON ? (2.0f * saturate(noV) * saturate(noL)) / denominator : 0.0f;
}

void PrismUpdateHalfVector(inout BrdfQuery query)
{
    const float3 sum = query.V + query.L;
    const float scale = max(abs(sum.x), max(abs(sum.y), abs(sum.z)));
    query.H = scale > 0.0f ? normalize(sum / scale) : query.N;
    query.VoH = saturate(dot(query.V, query.H));
    query.NoH = saturate(dot(query.N, query.H));
}

float3 BrdfLambert(float3 diffuseColor)
{
    return diffuseColor / BRDF_PI;
}

float BrdfInverseSquareRangeAttenuation(float distance, float range)
{
    const float safeRange = max(range, BRDF_EPSILON);
    const float normalizedDistance = saturate(distance / safeRange);
    const float rangeFade = saturate(1.0f - normalizedDistance * normalizedDistance *
        normalizedDistance * normalizedDistance);
    return distance < safeRange
        ? rangeFade * rangeFade / max(distance * distance, 1.0e-4f)
        : 0.0f;
}

float BrdfGgxNdf(float noH, float alpha)
{
    const float safeNoH = saturate(noH);
    const float safeAlpha = max(alpha, BRDF_MIN_ALPHA);
    const float alphaSquared = safeAlpha * safeAlpha;
    const float denominator = 1.0f + (alphaSquared - 1.0f) * safeNoH * safeNoH;
    const float safeDenominator = max(denominator, BRDF_EPSILON);
    return alphaSquared / (BRDF_PI * safeDenominator * safeDenominator);
}

float BrdfBeckmannNdf(float noH, float alpha)
{
    const float safeNoH = saturate(noH);
    const float noHSquared = safeNoH * safeNoH;
    if (noHSquared <= BRDF_EPSILON)
    {
        return 0.0f;
    }

    const float safeAlpha = max(alpha, BRDF_MIN_ALPHA);
    const float alphaSquared = safeAlpha * safeAlpha;
    const float denominator = max(BRDF_PI * alphaSquared * noHSquared * noHSquared, BRDF_EPSILON);
    const float exponent = (noHSquared - 1.0f) / (alphaSquared * noHSquared);
    return exp(exponent) / denominator;
}

float BrdfGaussNdf(float noH, float alpha)
{
    const float safeNoH = saturate(noH);
    const float noHSquared = safeNoH * safeNoH;
    if (safeNoH <= 0.0f)
    {
        return 0.0f;
    }
    const float safeAlpha = max(alpha, BRDF_MIN_ALPHA);
    const float alphaSquared = safeAlpha * safeAlpha;
    const float tanSquared = (1.0f - noHSquared) / max(noHSquared, BRDF_EPSILON);
    const float exponent = -tanSquared / (2.0f * alphaSquared);
    const float cosFourth = noHSquared * noHSquared;
    const float denominator = max(2.0f * BRDF_PI * alphaSquared * cosFourth, BRDF_EPSILON);
    return exp(exponent) / denominator;
}

float BrdfBlinnPhongNdf(float noH, float alpha)
{
    const float safeNoH = saturate(noH);
    const float safeAlpha = max(alpha, BRDF_MIN_ALPHA);
    const float exponent = max(2.0f / (safeAlpha * safeAlpha) - 2.0f, 0.0f);
    const float cosinePower = safeNoH == 0.0f && exponent == 0.0f ? 1.0f : pow(safeNoH, exponent);
    return ((exponent + 2.0f) / (2.0f * BRDF_PI)) * cosinePower;
}

float BrdfSchlickNdf(float noH, float alpha)
{
    const float safeNoH = saturate(noH);
    const float m = clamp(alpha, BRDF_MIN_ALPHA, 1.0f);
    const float x = safeNoH + m - 1.0f;
    if (safeNoH <= 0.0f || x <= 0.0f)
    {
        return 0.0f;
    }
    const float inner = (m - 1.0f) * x * x + m * m;
    const float denominator = BRDF_PI * safeNoH * inner * inner;
    return (m * m * m * x) / max(denominator, 1.0e-30f);
}

float BrdfSawickiNdf(float noH, float nds)
{
    const float safeNoH = saturate(noH);
    const float safeNds = clamp(nds, -2.999f, 3.0e6f);
    const float shifted = (safeNds + 3.0f) * (1.0f - safeNoH) + 4.0f * safeNoH;
    const float denominator = BRDF_PI * shifted * shifted * shifted * shifted;
    return 96.0f * (3.0f + safeNds) * safeNoH / max(denominator, 1.0e-30f);
}

float BrdfAshikhminShirleyNdf(float3 halfTangent, float roughnessU, float roughnessV)
{
    const float noH = saturate(halfTangent.z);
    const float alphaU = max(roughnessU * roughnessU, BRDF_MIN_ALPHA);
    const float alphaV = max(roughnessV * roughnessV, BRDF_MIN_ALPHA);
    const float nu = max(2.0f / (alphaU * alphaU) - 2.0f, 0.0f);
    const float nv = max(2.0f / (alphaV * alphaV) - 2.0f, 0.0f);
    const float tangentSquared = dot(halfTangent.xy, halfTangent.xy);
    const float exponent = tangentSquared > BRDF_EPSILON
        ? (nu * halfTangent.x * halfTangent.x + nv * halfTangent.y * halfTangent.y) / tangentSquared
        : 0.5f * (nu + nv);
    const float cosPower = noH == 0.0f && exponent == 0.0f ? 1.0f : pow(noH, exponent);
    const float normalization = sqrt((nu + 2.0f) * (nv + 2.0f)) / (2.0f * BRDF_PI);
    return normalization * cosPower;
}

float BrdfExpm1Stable(float value)
{
    if (abs(value) > 1.0e-2f) return exp(value) - 1.0f;
    const float valueSquared = value * value;
    return value + 0.5f * valueSquared + valueSquared * value / 6.0f + valueSquared * valueSquared / 24.0f +
        valueSquared * valueSquared * value / 120.0f + valueSquared * valueSquared * valueSquared / 720.0f;
}

float BrdfLog1pStable(float value)
{
    if (abs(value) > 1.0e-2f) return log(1.0f + value);
    const float valueSquared = value * value;
    return value - 0.5f * valueSquared + valueSquared * value / 3.0f - valueSquared * valueSquared / 4.0f +
        valueSquared * valueSquared * value / 5.0f - valueSquared * valueSquared * valueSquared / 6.0f;
}

float BrdfGtrLogNormalization(float alpha, float gamma)
{
    const float safeAlpha = max(alpha, BRDF_MIN_ALPHA);
    const float safeGamma = clamp(gamma, BRDF_MIN_GTR_GAMMA, BRDF_MAX_GTR_GAMMA);
    const float alphaSquared = safeAlpha * safeAlpha;
    if (abs(alphaSquared - 1.0f) <= 1.0e-4f)
    {
        return -log(BRDF_PI);
    }

    const float logAlphaSquared = log(alphaSquared);
    const float exponent = (1.0f - safeGamma) * logAlphaSquared;
    const float baseLogNormalization = log(abs(alphaSquared - 1.0f)) - log(BRDF_PI) - log(abs(logAlphaSquared));
    if (abs(safeGamma - 1.0f) <= 1.0e-4f) return baseLogNormalization;
    float logCorrection;
    if (abs(exponent) <= 1.0e-2f)
    {
        logCorrection = log(exponent / BrdfExpm1Stable(exponent));
    }
    else if (exponent > 0.0f)
    {
        logCorrection = log(exponent) - exponent - log(1.0f - exp(-exponent));
    }
    else
    {
        logCorrection = log(-exponent) - log(1.0f - exp(exponent));
    }
    return baseLogNormalization + logCorrection;
}

float BrdfGtrNdf(float noH, float alpha, float gamma)
{
    const float safeNoH = saturate(noH);
    const float safeAlpha = max(alpha, BRDF_MIN_ALPHA);
    const float safeGamma = clamp(gamma, BRDF_MIN_GTR_GAMMA, BRDF_MAX_GTR_GAMMA);
    const float alphaSquared = safeAlpha * safeAlpha;
    const float denominator = max(1.0f + (alphaSquared - 1.0f) * safeNoH * safeNoH, BRDF_EPSILON);
    return exp(BrdfGtrLogNormalization(safeAlpha, safeGamma) - safeGamma * log(denominator));
}

float BrdfSelectedNdf(uint model, float noH, float3 halfTangent, float alpha,
    float roughnessU, float roughnessV, float gamma, float sawickiNds)
{
    float distribution = BrdfGgxNdf(noH, alpha);
    if (model == 2u) distribution = BrdfGtrNdf(noH, alpha, gamma);
    else if (model == 3u) distribution = BrdfBeckmannNdf(noH, alpha);
    else if (model == 4u) distribution = BrdfGaussNdf(noH, alpha);
    else if (model == 5u) distribution = BrdfBlinnPhongNdf(noH, alpha);
    else if (model == 6u) distribution = BrdfAshikhminShirleyNdf(halfTangent, roughnessU, roughnessV);
    else if (model == 7u) distribution = BrdfSchlickNdf(noH, alpha);
    else if (model == 8u) distribution = BrdfSawickiNdf(noH, sawickiNds);
    return distribution;
}

void EvaluateMicrofacetBrdfComponents(BrdfQuery query, float3 baseColor, float metallic, float3 dielectricF0,
    float alpha, float distribution, float diffuseFresnelWeight, out float3 diffuse, out float3 specular)
{
    if (query.NoV <= BRDF_EPSILON || query.NoL <= BRDF_EPSILON)
    {
        diffuse = 0.0f;
        specular = 0.0f;
        return;
    }

    const float3 f0 = lerp(dielectricF0, baseColor, saturate(metallic));
    const float3 fresnel = BrdfFresnelSchlick(f0, query.VoH);
    const float geometry = BrdfSmithGgxCorrelated(query.NoV, query.NoL, alpha);
    const float specularDenominator = max(4.0f * query.NoV * query.NoL, BRDF_EPSILON);
    const float3 diffuseColor = baseColor * (1.0f - saturate(metallic));
    diffuse = BrdfLambert(diffuseColor * (1.0f - fresnel * diffuseFresnelWeight));
    specular = fresnel * (distribution * geometry / specularDenominator);
}

// Returns specular already weighted by NoL to avoid dividing by a grazing incident cosine.
void EvaluatePrismDirectComponents(BrdfQuery query, float3 baseColor, float metallic, float3 dielectricF0,
    float alpha, float distribution, float diffuseFresnelWeight, out float3 diffuse, out float3 incidentSpecular)
{
    diffuse = 0.0f;
    incidentSpecular = 0.0f;
    if (query.NoV <= 0.0f || query.NoL <= 0.0f || query.NoH <= 0.0f) return;
    const float3 f0 = lerp(dielectricF0, baseColor, saturate(metallic));
    const float3 fresnel = BrdfFresnelSchlick(f0, query.VoH);
    diffuse = BrdfLambert(baseColor * (1.0f - saturate(metallic)) * (1.0f - fresnel * diffuseFresnelWeight));
    const float denominator = BrdfSmithGgxDenominator(query.NoV, query.NoL, alpha);
    if (denominator > 0.0f)
        incidentSpecular = fresnel * (distribution * (0.5f * (query.NoL / denominator)));
}

float3 EvaluateGgxBrdf(BrdfQuery query, float3 baseColor, float metallic, float3 dielectricF0, float alpha)
{
    float3 diffuse;
    float3 specular;
    EvaluateMicrofacetBrdfComponents(query, baseColor, metallic, dielectricF0, alpha,
        BrdfGgxNdf(query.NoH, alpha), 1.0f, diffuse, specular);
    return diffuse + specular;
}

void EvaluateGgxBrdfComponents(BrdfQuery query, float3 baseColor, float metallic, float3 dielectricF0,
    float alpha, float diffuseFresnelWeight, out float3 diffuse, out float3 specular)
{
    EvaluateMicrofacetBrdfComponents(query, baseColor, metallic, dielectricF0, alpha,
        BrdfGgxNdf(query.NoH, alpha), diffuseFresnelWeight, diffuse, specular);
}

float3 EvaluateGtrBrdf(BrdfQuery query, float3 baseColor, float metallic, float3 dielectricF0,
    float alpha, float gamma)
{
    float3 diffuse;
    float3 specular;
    EvaluateMicrofacetBrdfComponents(query, baseColor, metallic, dielectricF0, alpha,
        BrdfGtrNdf(query.NoH, alpha, gamma), 1.0f, diffuse, specular);
    return diffuse + specular;
}

void EvaluateGtrBrdfComponents(BrdfQuery query, float3 baseColor, float metallic, float3 dielectricF0,
    float alpha, float gamma, float diffuseFresnelWeight, out float3 diffuse, out float3 specular)
{
    EvaluateMicrofacetBrdfComponents(query, baseColor, metallic, dielectricF0, alpha,
        BrdfGtrNdf(query.NoH, alpha, gamma), diffuseFresnelWeight, diffuse, specular);
}

void EvaluateBeckmannBrdfComponents(BrdfQuery query, float3 baseColor, float metallic, float3 dielectricF0,
    float alpha, float diffuseFresnelWeight, out float3 diffuse, out float3 specular)
{
    EvaluateMicrofacetBrdfComponents(query, baseColor, metallic, dielectricF0, alpha,
        BrdfBeckmannNdf(query.NoH, alpha), diffuseFresnelWeight, diffuse, specular);
}

void EvaluateGaussBrdfComponents(BrdfQuery query, float3 baseColor, float metallic, float3 dielectricF0,
    float alpha, float diffuseFresnelWeight, out float3 diffuse, out float3 specular)
{
    EvaluateMicrofacetBrdfComponents(query, baseColor, metallic, dielectricF0, alpha,
        BrdfGaussNdf(query.NoH, alpha), diffuseFresnelWeight, diffuse, specular);
}

void EvaluateBlinnPhongBrdfComponents(BrdfQuery query, float3 baseColor, float metallic, float3 dielectricF0,
    float alpha, float diffuseFresnelWeight, out float3 diffuse, out float3 specular)
{
    EvaluateMicrofacetBrdfComponents(query, baseColor, metallic, dielectricF0, alpha,
        BrdfBlinnPhongNdf(query.NoH, alpha), diffuseFresnelWeight, diffuse, specular);
}

void EvaluateSchlickBrdfComponents(BrdfQuery query, float3 baseColor, float metallic, float3 dielectricF0,
    float alpha, float diffuseFresnelWeight, out float3 diffuse, out float3 specular)
{
    EvaluateMicrofacetBrdfComponents(query, baseColor, metallic, dielectricF0, alpha,
        BrdfSchlickNdf(query.NoH, alpha), diffuseFresnelWeight, diffuse, specular);
}

void EvaluateSawickiBrdfComponents(BrdfQuery query, float3 baseColor, float metallic, float3 dielectricF0,
    float alpha, float nds, float diffuseFresnelWeight, out float3 diffuse, out float3 specular)
{
    EvaluateMicrofacetBrdfComponents(query, baseColor, metallic, dielectricF0, alpha,
        BrdfSawickiNdf(query.NoH, nds), diffuseFresnelWeight, diffuse, specular);
}

void EvaluateAshikhminShirleyBrdfComponents(BrdfQuery query, float3 tangent, float3 bitangent,
    float3 baseColor, float metallic, float3 dielectricF0, float roughnessU, float roughnessV,
    float diffuseFresnelWeight,
    out float3 diffuse, out float3 specular)
{
    if (query.NoV <= BRDF_EPSILON || query.NoL <= BRDF_EPSILON)
    {
        diffuse = 0.0f;
        specular = 0.0f;
        return;
    }
    const float3 f0 = lerp(dielectricF0, baseColor, saturate(metallic));
    const float3 fresnel = BrdfFresnelSchlick(f0, query.VoH);
    const float alpha = max(max(roughnessU * roughnessU, roughnessV * roughnessV), BRDF_MIN_ALPHA);
    const float geometry = BrdfSmithGgxCorrelated(query.NoV, query.NoL, alpha);
    const float3 halfTangent = float3(dot(query.H, tangent), dot(query.H, bitangent), dot(query.H, query.N));
    const float distribution = BrdfAshikhminShirleyNdf(halfTangent, roughnessU, roughnessV);
    diffuse = BrdfLambert(baseColor * (1.0f - saturate(metallic)) * (1.0f - fresnel * diffuseFresnelWeight));
    specular = fresnel * (distribution * geometry / max(4.0f * query.NoV * query.NoL, BRDF_EPSILON));
}

#endif
