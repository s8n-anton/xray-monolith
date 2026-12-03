/*
	=====================================================================
	Addon      : Shader 3D Scopes
	Link       : https://www.moddb.com/mods/stalker-anomaly/addons/shader-3d-scopes
	Authors    : LVutner, party_50

	All credit to original authors.
	=====================================================================
*/

#include "scope_3dss_common.h"

float4 svp_glass;
float4 svp_control;
float svp_image_distortion;
float4 svp_vudu_glass;

#define LCD_RES float2(640,640)

bool scope_passive_optical_pip()
{
	return isSVPActive() && shader_scope_params.w < -1.5 && IMAGE_TYPE == IT_NONE &&
		RETICLE_TYPE != RT_SCREEN && RETICLE_TYPE != RT_FLAT_SCREEN;
}

bool scope_passive_optical_nvg()
{
	return shader_param_8.x >= 1.0 && scope_passive_optical_pip();
}

float optical_glass_strength()
{
	return max(svp_vudu_glass.x, svp_vudu_glass.z);
}

bool optical_glass_active()
{
	return optical_glass_strength() > 0.0 && isSVPActive() && shader_scope_params.w < -1.5 &&
		IMAGE_TYPE == IT_NONE && RETICLE_TYPE != RT_SCREEN && RETICLE_TYPE != RT_FLAT_SCREEN &&
		RETICLE_TYPE != RT_MARK_MAGNIFIER;
}

float3 optical_internal_reflection(float3 image, float2 scene_uv, float2 view_tangent, Scope s)
{
	float2 field = (s.tc0 - 0.5) * 2.0;
	float rim = smoothstep(0.52, 1.0, length(field));
	// The reflected image fades continuously into the rim over the whole lens.
	float ghost_weight = rim * rim * 0.075 * optical_glass_strength();
	float3 color = image;
	[branch] if (ghost_weight > 0.0)
	{
		float curvature = 1.0 + 0.28 * saturate(dot(field, field));
		float2 reflected = (scene_uv - 0.5) * float2(-0.47, 0.40) * curvature;
		float2 uv = 0.5 + reflected + view_tangent * 0.065;
		const float spread = 0.018;
		float3 ghost = sampleScopeTex(uv).rgb * 0.40;
		ghost += sampleScopeTex(uv + float2(spread, 0.0)).rgb * 0.15;
		ghost += sampleScopeTex(uv - float2(spread, 0.0)).rgb * 0.15;
		ghost += sampleScopeTex(uv + float2(0.0, spread)).rgb * 0.15;
		ghost += sampleScopeTex(uv - float2(0.0, spread)).rgb * 0.15;
		color += ghost * float3(0.58, 0.78, 1.0) * ghost_weight;
	}
	return color;
}

float2 SCOPECOORD_TO_TEXCOORD_SCREEN(float2 sc) {
	if (!isSVPActive() && scope_phase & SCOPE_PHASE_IMAGE) {
		// This is fake pip mode, so we have to correct the coordinates
		// FIXME: These coordinates need to be rotated to align with eye up
		float screen_delta  = length(ddy(scope.hpos.xy * output_res.zw));
		float texture_delta = length(ddy(scope.tc0.xy));
		float tc_multiplier = texture_delta / screen_delta;

		sc -= 0.5;

		float angle = hack_tex_angle;

		sc = float2( sc.x * cos(angle) - sc.y * sin(angle)
		           , sc.x * sin(angle) + sc.y * cos(angle));

		float f = (digitalZoom() * tc_multiplier);
		return ASPECT_UNCORRECT_TC(sc / f + 0.5);

	} else {
		return sc;
	}
}

float3 scope_custom_image(Scope s) {
	
	int FFP = s3ds_param_1.w;
	float CHROMA_POWER = s3ds_param_3.w;
	const bool pip = isSVPActive() && shader_scope_params.w < -1.5;
	const bool optical_pip = scope_passive_optical_pip();
	const bool optical_nvg = scope_passive_optical_nvg();
	float2 reticle_tc = FFP ? s.ffp : s.sfp;
	
	float current_zoom = (curMag()-minMag()) * 0.4 + 1.0;
	
	float3x3 TBN = cotangent_frame(s.v_N + 0.0039, s.v_P + 0.0039, s.tc0.xy);
	float3 V_tangent = normalize(float3(dot(-s.v_P, TBN[0]), dot(-s.v_P, TBN[1]), dot(-s.v_P, TBN[2])));
	
	float2 coord = s.sfp;
	const bool capture_guard = optical_pip && svp_capture_scale > 1.0;
	if (capture_guard)
	{
		// Bound the translation as a whole at large offsets. Per-pixel clamping would smear the edge.
		const float guard = max(0.0, 0.5 * (svp_capture_scale - 1.0) - 0.025);
		const float2 shift = s.sfp - s.tc0;
		coord = s.tc0 + shift * min(1.0, guard / max(length(shift), 1e-6));
	}
	if (RETICLE_TYPE == RT_SCREEN || RETICLE_TYPE == RT_FLAT_SCREEN) {
		coord = s.tc0;
	}

	float2 scope_tc = SCOPECOORD_TO_TEXCOORD(coord);
	
	if (RETICLE_TYPE != RT_FLAT_SCREEN)
	{
		float2 fish = fisheye(s.tc0, (V_tangent.xy * mas_scale())) / current_zoom;
		scope_tc += fish;
		reticle_tc += fish;
	}
	
	bool blur = SETTING(SETTINGS, ST_NVG_BLUR) && floor(shader_param_8.x) != 0 || zoomRotateFactor() == 0;
	bool chroma = SETTING(SETTINGS, ST_CHROMATISM) != 0;
	const float generic_glass = optical_glass_active() ? svp_vudu_glass.z : 0.0;
	float2 chroma_shift = 0.0;
	float rim = 0.0;
	if (optical_pip)
	{
		float radius = length((s.tc0.xy - 0.5) * 2.0);
		CHROMA_POWER *= clamp(curMag() / max(minMag(), 1.0), 1.0, 3.0) * saturate(radius);
		chroma = chroma && svp_control.y < 0.5;
		rim = saturate(smoothstep(0.65, 1.0, radius) * svp_glass.y);
		const float distortion = max(svp_image_distortion, generic_glass);
		if (distortion > 0.0)
		{
			float2 from_center = scope_tc - 0.5;
			float2 field = from_center * 2.0;
			float edge = smoothstep(0.2, 1.0, length(field));
			float tilt = clamp(dot(field, V_tangent.xy), -1.0, 1.0);
			float scale = 1.0 - (0.19 + 0.045 * tilt) * edge * distortion;
			scope_tc = 0.5 + from_center * scale;
			if (!capture_guard)
				scope_tc = saturate(scope_tc);
		}
		chroma_shift = (scope_tc - 0.5) * (0.052 * generic_glass * smoothstep(0.50, 1.0, radius));
	}
	float3 back = back_image_sample(s.tc0, scope_tc, CHROMA_POWER, blur, chroma && generic_glass <= 0.0);
	if (generic_glass > 0.0 && chroma && !blur)
	{
		const float2 red_tc = scope_tc + chroma_shift;
		const float2 blue_tc = scope_tc - chroma_shift;
		back.r = sampleScopeTex(capture_guard ? red_tc : saturate(red_tc)).r;
		back.b = sampleScopeTex(capture_guard ? blue_tc : saturate(blue_tc)).b;
	}
	if (rim > 0.001 && !blur)
	{
		const float spread = 0.004;
		const float2 blur_min = capture_guard ? -0.5 * (svp_capture_scale - 1.0) : 0.0;
		const float2 blur_max = 1.0 - blur_min;
		float3 softened = sampleScopeTex(clamp(scope_tc + float2(spread, 0), blur_min, blur_max)).rgb
			+ sampleScopeTex(clamp(scope_tc - float2(spread, 0), blur_min, blur_max)).rgb
			+ sampleScopeTex(clamp(scope_tc + float2(0, spread), blur_min, blur_max)).rgb
			+ sampleScopeTex(clamp(scope_tc - float2(0, spread), blur_min, blur_max)).rgb;
		back = lerp(back, softened * 0.25, rim * 0.65);
	}
	if ((IMAGE_TYPE == IT_THERMAL || IMAGE_TYPE == IT_THERMAL_COLOR) && markswitch_current.x < 2) {
		const bool pixelation = SETTING(SETTINGS, ST_THERMAL_PIXELATION) != 0;
		if (!pip && pixelation) {
			float pixelate = curMag();

			float2 sfp = (floor(coord * LCD_RES / pixelate) * pixelate + 0.5) / LCD_RES;
			scope_tc = SCOPECOORD_TO_TEXCOORD_SCREEN(sfp);
		}

		if (pip && RETICLE_TYPE == RT_FLAT_SCREEN) {
			// Match the projected panel's UV density to the actual SVP texture.
			float2 dx = ddx_coarse(s.tc0);
			float2 dy = ddy_coarse(s.tc0);
			float2 uv_rate = sqrt(dx * dx + dy * dy);
			float2 texel_rate = uv_rate * screen_res.xy;
			float ratio = texel_rate.y / max(texel_rate.x, 1e-6);
			float2 crop = min(float2(1.0, 1.0), float2(ratio, rcp(max(ratio, 1e-6))));
			scope_tc = 0.5 + (scope_tc - 0.5) * crop;
		}

		float2 rez = screen_res.xy;
		if (pip && pixelation) {
			// Use integer zoom steps from the minimum magnification, in raster pixels.
			// The absolute curMag() in PiP includes the viewport-to-panel ratio.
			float block_size = floor(max(current_zoom, 1.0) + 1e-4);
			if (block_size > 1.0) {
				float2 raster_center = (floor(s.hpos.xy / block_size) + 0.5) * block_size;
				float2 offset = raster_center - s.hpos.xy;
				scope_tc += ddx_coarse(scope_tc) * offset.x + ddy_coarse(scope_tc) * offset.y;
				float2 half_texel = 0.5 / rez;
				scope_tc = clamp(scope_tc, half_texel, 1.0 - half_texel);
			}
		}

		gbuffer_data gbd = gbuffer_load_data(scope_tc, scope_tc * rez.xy, 0);
#ifndef USE_MSAA
		if (pip) {
			float3 heat = s_heat.SampleLevel(smp_rtlinear, scope_tc, 0).rgb;
			back = infrared_with_hotness(gbd, scope_tc * rez.xy, heat);
		} else
#endif
		back = infrared(gbd, scope_tc * rez.xy, scope_tc);
		if (markswitch_current.x == 1) {
			back = 1 - back;
		}
		if (IMAGE_TYPE == IT_THERMAL_COLOR) {
		    back = s_heat_map.Sample(smp_base, float2(back.x, 0.5));
		}
	} else {
		// FIXME: Incorrect colorspace
		// Head-mounted NVG already encoded the scene for the tube. The daylight lens
		// color scales its packed luminance, lighting, and albedo as if they were RGB.
		if (!optical_nvg)
			back *= LENS_COLOR;
		if (!optical_nvg && optical_glass_active() && !blur)
			back = optical_internal_reflection(back, scope_tc, V_tangent.xy, s);
	}

	if (false) {
		if (IMAGE_TYPE == IT_THERMAL || IMAGE_TYPE == IT_THERMAL_COLOR) {
			float SUBPIXELS = (LCD_RES * 4.0);
			float digitalZoom = SETTING(SETTINGS, ST_THERMAL_PIXELATION)
				? curMag()
				: 1.0;

			float multiplier = (SUBPIXELS / digitalZoom);

			float2 c = (coord - s.center) * multiplier + SUBPIXELS*10;

			// The LCD effect is designed for 1:1 pixel ratio, and LCD effect in general requires high output resolution to look correct.
			// It is absolutely necessary to multisample to get even a barely passable output.
			float2 o = float2(0.25,-0.25);
			float3 s = lcd_effect(c)
					+ lcd_effect(c + o.xx)
					+ lcd_effect(c + o.yy)
					+ lcd_effect(c + o.xy)
					+ lcd_effect(c + o.yx);

			back *= s / 5.0;
		}
	}

	if (IMAGE_TYPE == IT_NV && markswitch_current.x == 0) {
		// FIXME: Incorrect colorspace
		back = apply_nvg(scope_tc, back);
	}

	return back;
}
