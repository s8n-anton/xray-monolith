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

    // Tilt the reflected environment up by 24 degrees without compressing the horizon.
    const float3 horizontal = float3(axis.x, 0.0, axis.z);
    const float3 heading = dot(horizontal, horizontal) > 1e-6 ? normalize(horizontal) : float3(0.0, 0.0, 1.0);
    const float3 across = float3(-heading.z, 0.0, heading.x);
    const float tilt_sin = 0.406737;
    const float tilt_cos = 0.913545;
    const float forward = dot(ray, heading);
    const float3 direction = across * dot(ray, across) + heading * (forward * tilt_cos - ray.y * tilt_sin)
        + float3(0.0, forward * tilt_sin + ray.y * tilt_cos, 0.0);
    const float mip = 1.4 + 1.2 * saturate(radius);
    const float3 vertical = normalize(cross(direction, across));
    const float spread = lerp(0.026, 0.062, saturate(radius));
    // Filter explicitly because some weather cubemaps have no lower mip levels.
    const float3 sky = gra_hip_sky(direction, mip) * 0.40 +
        (gra_hip_sky(direction + across * spread, mip) + gra_hip_sky(direction - across * spread, mip) +
         gra_hip_sky(direction + vertical * spread, mip) + gra_hip_sky(direction - vertical * spread, mip)) * 0.15;

    const float rim = 1.0 - smoothstep(0.42, 1.0, radius);
    const float sky_weight = smoothstep(0.02, 0.20, direction.y);
    const float3 edge = float3(0.004, 0.005, 0.009);
    const float3 lower_glass = float3(79.0, 55.0, 25.0) / 255.0;
    const float3 sky_glass = float3(0.021, 0.017, 0.024) + sky * float3(0.73, 0.81, 0.94) * 0.31;
    return lerp(edge, lerp(lower_glass, sky_glass, sky_weight), rim);
}
