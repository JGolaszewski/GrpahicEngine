#ifndef ENGINE_PRISM_NDF_FOOTPRINT
#define ENGINE_PRISM_NDF_FOOTPRINT

float2 PrismProjectedGridUv(float2 disk)
{
    // Match the endpoints of the 128-node CPU grid to texel centers.
    return (disk * 63.5f + 64.0f) / 128.0f;
}

float SamplePrismNdfFootprint(Texture2D<float> distribution, SamplerState samplerState,
    float2 center, float2 dx, float2 dy, bool radial)
{
    if (!all(isfinite(center)) || !all(isfinite(dx)) || !all(isfinite(dy))) return 0.0f;

    float average = 0.0f;
    [loop]
    for (uint row = 0u; row < 4u; ++row)
    {
        [loop]
        for (uint column = 0u; column < 4u; ++column)
        {
            const float2 offset = (float2(column, row) + 0.5f) * 0.25f - 0.5f;
            float2 tapCoord = center + offset.x * dx + offset.y * dy;
            const float radiusSquared = dot(tapCoord, tapCoord);
            if (radiusSquared <= 1.0f)
            {
                if (radial) tapCoord = float2(sqrt(radiusSquared), 0.0f);
                average += distribution.SampleLevel(samplerState, PrismProjectedGridUv(tapCoord), 0.0f) * (1.0f / 16.0f);
            }
        }
    }
    // Exterior taps contribute zero and retain their share of the footprint area.
    return average;
}

#endif
