uniform float4 c_under_fire_blur;

static const float2 under_fire_disk[16] =
{
    float2(-0.14, -0.26), float2( 0.36, -0.13),
    float2(-0.37,  0.24), float2( 0.12,  0.45),
    float2(-0.55, -0.20), float2( 0.49,  0.30),
    float2( 0.22, -0.62), float2(-0.27,  0.63),
    float2(-0.72,  0.41), float2( 0.74, -0.26),
    float2(-0.24, -0.83), float2( 0.53,  0.69),
    float2( 0.89,  0.17), float2(-0.91, -0.28),
    float2( 0.57, -0.77), float2(-0.08,  0.96)
};

float3 under_fire_peripheral_blur(float3 image, float2 uv)
{
    float amount = saturate(c_under_fire_blur.x);
    if (amount <= 0.002)
        return image;

    float radius = length((uv * 2.0 - 1.0) * float2(1.0, 0.87));
    float clear_radius = lerp(0.72, 0.25, amount);
    float weight = smoothstep(clear_radius, clear_radius + 0.30, radius);
    if (weight <= 0.002)
        return image;

    uint width, height;
    s_base0.GetDimensions(width, height);
    float radius_px = (3.0 + 17.0 * amount) * weight * (float(height) / 1080.0);
    float2 stride = radius_px / float2(width, height);
    float3 sum = image * 2.0;
    [unroll]
    for (int i = 0; i < 16; ++i)
        sum += s_base0.SampleLevel(smp_rtlinear, saturate(uv + under_fire_disk[i] * stride), 0).rgb;

    return lerp(image, sum / 18.0, weight * saturate(amount * 1.6));
}
