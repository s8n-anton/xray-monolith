// CAS adapted from OGSR postprocess_cas.ps and AMD FidelityFX CAS:
// https://gpuopen.com/wp-content/uploads/2019/07/FidelityFX-CAS.pptx
// Reconstructed colour is filtered before display overlays and UI.
float3 GraCasSample(float2 uv, int2 offset)
{
    float3 value = max(gra_image.SampleLevel(gra_sampler, uv, 0, offset).rgb, 0);
    return saturate(pow(value, gra_encode.xxx));
}

float4 GraCas(float2 uv)
{
    float4 original = gra_image.SampleLevel(gra_sampler, uv, 0);
    float strength = saturate(gra_sharpening.x);
    float3 e = saturate(pow(max(original.rgb, 0), gra_encode.xxx));
    if (strength <= 0) return float4(e, original.a);
    float3 a = GraCasSample(uv, int2(-1, -1));
    float3 b = GraCasSample(uv, int2(0, -1));
    float3 c = GraCasSample(uv, int2(1, -1));
    float3 d = GraCasSample(uv, int2(-1, 0));
    float3 f = GraCasSample(uv, int2(1, 0));
    float3 g = GraCasSample(uv, int2(-1, 1));
    float3 h = GraCasSample(uv, int2(0, 1));
    float3 i = GraCasSample(uv, int2(1, 1));
    float3 minimum = min(min(min(d, e), min(f, b)), h);
    minimum += min(minimum, min(min(a, c), min(g, i)));
    float3 maximum = max(max(max(d, e), max(f, b)), h);
    maximum += max(maximum, max(max(a, c), max(g, i)));
    float3 amplitude = sqrt(saturate(min(minimum, 2 - maximum) / max(maximum, 1e-6)));
    float3 weight = -amplitude / 5;
    float3 filtered = saturate(((b + d + f + h) * weight + e) / (1 + 4 * weight));
    float3 result = lerp(e, filtered, strength);
    return float4(result, original.a);
}
