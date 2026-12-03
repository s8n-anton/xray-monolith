TextureCube gra_hip_sky0;
TextureCube gra_hip_sky1;

float3 gra_hip_skybox_glass(vf I)
{
    const float2 field = I.tc0 * 2.0 - 1.0;
    const float3 eye = normalize(eye_position - I.w_P);
    float3 axis = normalize(I.w_N);
    axis *= dot(axis, eye) < 0.0 ? -1.0 : 1.0;
    const float3 slope = normalize(I.w_T) * field.x + normalize(I.w_B) * field.y;
    const float3 normal = normalize(axis + 0.32 * slope);
    const float3 ray = reflect(-eye, normal);
    const float3 sky = lerp(gra_hip_sky0.SampleLevel(smp_base, ray, 1.0).rgb,
        gra_hip_sky1.SampleLevel(smp_base, ray, 1.0).rgb, saturate(L_ambient.w));
    const float rim = smoothstep(0.70, 1.0, length(field));
    const float incidence = 1.0 - saturate(dot(normal, eye));
    const float3 base = lerp(float3(0.014, 0.015, 0.020), float3(0.005, 0.006, 0.009), rim);
    const float reflection = (0.38 + 0.42 * pow(incidence, 4.0)) * (1.0 - 0.45 * rim);
    return tonemap(base + sky * reflection * smoothstep(-0.20, 0.12, ray.y), I.v_P);
}
