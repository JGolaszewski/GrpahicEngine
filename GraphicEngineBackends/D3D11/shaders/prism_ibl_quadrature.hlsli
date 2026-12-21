#ifndef ENGINE_PRISM_IBL_QUADRATURE
#define ENGINE_PRISM_IBL_QUADRATURE

uint PrismIblSampleCount(uint options)
{
    const uint quality = (options >> 8u) & 3u;
    return quality == 1u ? 512u : quality == 2u ? 2048u : 128u;
}

float3 PrismIblDiskSample(uint index, uint count)
{
    const float rSquared = (float(index) + 0.5f) / float(count);
    // One golden-angle step in unsigned turns with 32 fractional bits.
    // Integer wrap keeps the sincos argument bounded for every supported budget.
    const uint phase = index * 1640531527u;
    const float angle = float(phase >> 8u) * ((2.0f * BRDF_PI) / 16777216.0f);
    float sinPhi;
    float cosPhi;
    sincos(angle, sinPhi, cosPhi);
    return float3(sqrt(rSquared) * float2(cosPhi, sinPhi), sqrt(1.0f - rSquared));
}

#endif
