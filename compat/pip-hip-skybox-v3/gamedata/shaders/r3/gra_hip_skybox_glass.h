TextureCube gra_hip_sky0;
TextureCube gra_hip_sky1;

float3 gra_hip_sky(float3 direction, float mip)
{
    return lerp(gra_hip_sky0.SampleLevel(smp_base, direction, mip).rgb,
        gra_hip_sky1.SampleLevel(smp_base, direction, mip).rgb, saturate(L_ambient.w));
}

float3 gra_hip_skybox_glass(float2 uv, float3 position, float3 normal, float3 tangent, float3 bitangent)
{
    const float2 field = uv * 2.0 - 1.0;
    const float radius = length(field);
    const float3 eye = normalize(eye_position - position);
    float3 axis = normalize(normal);
    axis *= dot(axis, eye) < 0.0 ? -1.0 : 1.0;
    const float3 radial = normalize(tangent) * field.x + normalize(bitangent) * field.y;
    const float3 curved = normalize(axis + radial * (0.19 + 0.12 * radius * radius));
    const float3 ray = reflect(-eye, curved);

    // Lower the apparent horizon and ease into the upper sky instead of sampling empty faces.
    const float sky_height = 0.16 + 0.5 * (ray.y + sqrt(ray.y * ray.y + 0.04));
    const float3 direction = normalize(float3(ray.x, sky_height, ray.z));
    const float mip = 1.4 + 1.2 * saturate(radius);
    const float3 across = normalize(float3(-ray.z, 0.0, ray.x) + float3(0.0001, 0.0, 0.0));
    const float3 vertical = cross(direction, across);
    const float spread = lerp(0.026, 0.062, saturate(radius));
    // Filter explicitly because some weather cubemaps have no lower mip levels.
    const float3 sky = gra_hip_sky(direction, mip) * 0.40 +
        (gra_hip_sky(direction + across * spread, mip) + gra_hip_sky(direction - across * spread, mip) +
         gra_hip_sky(direction + vertical * spread, mip) + gra_hip_sky(direction - vertical * spread, mip)) * 0.15;

    const float rim = 1.0 - smoothstep(0.42, 1.0, radius);
    const float height = smoothstep(-0.55, 0.48, ray.y);
    const float3 glass = lerp(float3(0.004, 0.005, 0.009), float3(0.023, 0.029, 0.045), rim);
    const float3 shaded_sky = sky * float3(0.73, 0.81, 0.94) * lerp(0.065, 0.38, height);
    return glass + shaded_sky * rim;
}
