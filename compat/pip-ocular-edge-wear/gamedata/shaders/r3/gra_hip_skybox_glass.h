TextureCube gra_hip_sky0;
TextureCube gra_hip_sky1;
Texture2D gra_hip_ground;

float3 gra_hip_sky(float3 direction, float mip)
{
    return lerp(gra_hip_sky0.SampleLevel(smp_base, direction, mip).rgb,
        gra_hip_sky1.SampleLevel(smp_base, direction, mip).rgb, saturate(L_ambient.w));
}

float3 gra_hip_skybox_glass(float2 uv, float3 position, float3 normal, float3 tangent, float3 bitangent)
{
    const float2 field = uv * 2.0 - 1.0;
    const float radius = length(field);
    const float wear = s_svp_ocular_surface.Sample(smp_base, uv).a;
    const float3 eye = normalize(eye_position - position);
    float3 axis = normalize(normal);
    axis *= dot(axis, eye) < 0.0 ? -1.0 : 1.0;
    const float3 radial = normalize(tangent) * field.x + normalize(bitangent) * field.y;
    const float3 curved = normalize(axis + radial * (0.19 + 0.12 * radius * radius));
    const float3 ray = reflect(-eye, curved);

    // Tilt the reflected environment up by 33 degrees without compressing the horizon.
    const float3 horizontal = float3(axis.x, 0.0, axis.z);
    const float3 heading = dot(horizontal, horizontal) > 1e-6 ? normalize(horizontal) : float3(0.0, 0.0, 1.0);
    const float3 across = float3(-heading.z, 0.0, heading.x);
    const float tilt_sin = 0.544639;
    const float tilt_cos = 0.838671;
    const float forward = dot(ray, heading);
    const float3 direction = across * dot(ray, across) + heading * (forward * tilt_cos - ray.y * tilt_sin)
        + float3(0.0, forward * tilt_sin + ray.y * tilt_cos, 0.0);
    const float mip = 1.4 + 1.2 * saturate(radius) + wear * 0.85;
    const float3 vertical = normalize(cross(direction, across));
    const float spread = lerp(0.026, 0.062, saturate(radius)) + wear * 0.032;
    // Filter explicitly because some weather cubemaps have no lower mip levels.
    const float3 sky = gra_hip_sky(direction, mip) * 0.40 +
        (gra_hip_sky(direction + across * spread, mip) + gra_hip_sky(direction - across * spread, mip) +
         gra_hip_sky(direction + vertical * spread, mip) + gra_hip_sky(direction - vertical * spread, mip)) * 0.15;

    const float rim = 1.0 - smoothstep(0.42, 1.0, radius);
    const float sky_weight = smoothstep(0.02, 0.20, direction.y);
    const float3 edge = float3(0.004, 0.005, 0.009);
    // Look up the soil in world direction so it follows the reflected scene, not the lens UV.
    const float2 ground_uv = 0.5 + ray.xz * (0.43 / (1.0 + 0.35 * saturate(-ray.y)));
    const float ground_mip = 5.5 + 1.5 * saturate(radius);
    const float3 soil = gra_hip_ground.SampleLevel(smp_base, ground_uv, ground_mip).rgb;
    const float3 lower_glass = 0.008 + soil * 0.19;
    const float3 sky_glass = float3(0.021, 0.022, 0.025) + sky * float3(0.80, 0.91, 0.86) * 0.30;
    const float3 reflection = lerp(lower_glass, sky_glass, sky_weight);
    const float3 scatter = lerp(lower_glass, sky * 0.17, 0.65);
    return lerp(edge, reflection, rim) + (0.034 + scatter * 0.25) * wear;
}
