// Optical glass material. RG stores normal slopes, B roughness, A wear.
Texture2D s_svp_ocular_surface;
TextureCube s_svp_glass_env0;
TextureCube s_svp_glass_env1;
float svp_ocular_bloom_enabled;
float svp_ocular_curvature;
float4 svp_optics;

float3 ocular_environment(float3 ray, float mip)
{
	float3 sky0 = s_svp_glass_env0.SampleLevel(smp_base, ray, mip).rgb;
	float3 sky1 = s_svp_glass_env1.SampleLevel(smp_base, ray, mip).rgb;
	return lerp(sky0, sky1, saturate(svp_ocular_glass.y));
}

// The half-vector slope locates a compact solar spot in the ocular plane.
float2 ocular_solar_spot(float3 lens_position, float3 lens_axis, float3 half_vector, float curvature)
{
	float axial = dot(half_vector, lens_axis);
	float validity = smoothstep(0.04, 0.20, axial);
	float3 center = (half_vector - axial * lens_axis) / (max(axial, 0.04) * curvature);
	float3 offset = lens_position - center;
	return validity * exp2(-dot(offset, offset) * float2(400.0, 105.0));
}

float4 optical_glass_surface(Scope s, bool passive, out float4 bloom)
{
	float2 field = (s.tc0 - 0.5) * 2.0;
	float radius = length(field);
	float strength = optical_glass_strength() * (1.0 - smoothstep(0.97, 1.03, radius));
	float4 material = s_svp_ocular_surface.Sample(smp_rtlinear, s.tc0);
	float2 slope = (material.rg - 0.5) / 0.33;
	float roughness = material.b;
	float wear = material.a * svp_ocular_glass.w;

	float3 eye = normalize(eye_position - s.w_P);
	float3 axis = normalize(s.w_N);
	axis *= dot(axis, eye) < 0.0 ? -1.0 : 1.0;
	float3 gradient = normalize(s.w_T) * slope.x + normalize(s.w_B) * slope.y;
	float3 normal = normalize(axis + gradient * (passive ? svp_ocular_curvature : 1.0));
	float3 ray = reflect(-eye, normal);
	float incidence = 1.0 - saturate(dot(normal, eye));
	float rim = smoothstep(0.57, 1.0, radius);
	float fresnel = 0.019 + 0.17 * pow(incidence, 4.0) + 0.085 * rim;
	const float3 clear_coating = float3(0.91, 0.97, 1.0);
	const float3 rim_coating = float3(0.39, 0.70, 1.0);
	float3 coating = lerp(clear_coating, rim_coating, max(rim, incidence));
	float3 environment = ocular_environment(ray, 0.35 + 3.5 * roughness);
	if (passive)
	{
		bloom = 0.0;
		// The unaligned pupil is dark. Only the curved ocular surface reflects the sky.
		const float reflectance = 0.30 + 0.65 * pow(incidence, 4.0);
		const float3 dark_glass = lerp(float3(0.014, 0.015, 0.019), float3(0.004, 0.005, 0.009), rim);
		const float3 sky = environment * reflectance * lerp(clear_coating, rim_coating, saturate(rim * 0.45));
		const float3 color = dark_glass + strength * sky * (1.0 - wear * 0.18);
		return float4(tonemap(color, s.v_P), 1.0);
	}

	float3 scatter = ocular_environment(ray, 3.0 + roughness) * (0.30 * wear);

	float3 to_eye = eye_position - scope_w_eyepiece.xyz;
	float distance_to_eye = max(length(to_eye), 0.02);
	float3 center_eye = to_eye / distance_to_eye;
	float3 optical_axis = scope_w_eyepiece.xyz - scope_w_sfp.xyz;
	float3 lens_axis = dot(optical_axis, optical_axis) > 1e-8 ? normalize(optical_axis) : axis;
	lens_axis *= dot(lens_axis, center_eye) < 0.0 ? -1.0 : 1.0;
	float angular_radius = 0.5 * svp_optics.x;
	float lens_radius = max(distance_to_eye * angular_radius, 0.001);
	float3 lens_position = (s.w_P - scope_w_eyepiece.xyz) / lens_radius;
	lens_position -= dot(lens_position, lens_axis) * lens_axis;

	float3 sun = -L_sun_dir_w;
	float2 rear = ocular_solar_spot(lens_position, lens_axis, center_eye + sun, svp_ocular_curvature * (1.05 + 0.5 * angular_radius));
	float2 front = ocular_solar_spot(lens_position, lens_axis, center_eye - sun, -svp_ocular_curvature * max(0.35, 0.62 - 0.5 * angular_radius));
	float glint = (3.5 * rear.x + 4.8 * front.x) * (1.0 - 0.45 * wear);
	float halo = max(front.y, rear.y) * (0.10 + 0.33 * wear);
	float3 direct = max(L_sun_color.rgb, 0.0) * lerp(0.25, 1.0, saturate(L_material.g));
	float3 bright = strength * direct * (glint + halo) * lerp(lerp(clear_coating, rim_coating, rim), 1.0, 0.72);
	float peak = max(bright.r, max(bright.g, bright.b));
	bloom = svp_ocular_bloom_enabled > 0.5 ? float4(saturate(bright), 1.0) : 0.0;
	// Zero alpha leaves the existing emissive target untouched outside the glint.
	bloom.a *= smoothstep(0.015, 0.08, peak);
	// On the SDR target the glint needs coverage of its own before source-alpha blending.
	float glass_opacity = saturate(strength * (0.019 + rim * 0.085 + wear * 0.14));
	float opacity = max(glass_opacity, saturate(peak));
	float3 color = strength * (environment * fresnel + scatter) * coating + bright;
	return float4(color / max(opacity, 0.001), opacity);
}
