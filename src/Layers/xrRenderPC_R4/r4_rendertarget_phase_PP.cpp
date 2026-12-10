#include "stdafx.h"
#include "../../xrEngine/CustomHUD.h"
#include "../../xrEngine/UnderFirePostprocess.h"
#include "r4_rendertarget.h"

void CRenderTarget::u_calc_tc_noise(Fvector2& p0, Fvector2& p1)
{
	CTexture* T = RCache.get_ActiveTexture(2);
	VERIFY2(T, "Texture #3 in noise shader should be setted up");
	u32 tw = iCeil(float(T->get_Width()) * param_noise_scale + EPS_S);
	u32 th = iCeil(float(T->get_Height()) * param_noise_scale + EPS_S);
	VERIFY2(tw && th, "Noise scale can't be zero in any way");

	// calculate shift from FPSes
	im_noise_time -= Device.fTimeDelta;
	if (im_noise_time < 0)
	{
		im_noise_shift_w = ::Random.randI(tw ? tw : 1);
		im_noise_shift_h = ::Random.randI(th ? th : 1);
		float fps_time = 1 / param_noise_fps;
		while (im_noise_time < 0) im_noise_time += fps_time;
	}

	u32 shift_w = im_noise_shift_w;
	u32 shift_h = im_noise_shift_h;
	float start_u = (float(shift_w) + .5f) / (tw);
	float start_v = (float(shift_h) + .5f) / (th);
	u32 _w = Device.dwWidth;
	u32 _h = Device.dwHeight;
	u32 cnt_w = _w / tw;
	u32 cnt_h = _h / th;
	float end_u = start_u + float(cnt_w) + 1;
	float end_v = start_v + float(cnt_h) + 1;

	p0.set(start_u, start_v);
	p1.set(end_u, end_v);
}

void CRenderTarget::u_calc_tc_duality_ss(Fvector2& r0, Fvector2& r1, Fvector2& l0, Fvector2& l1)
{
	// Calculate ordinaty TCs from blur and SS
	float tw = float(dwWidth);
	float th = float(dwHeight);
	if (dwHeight != Device.dwHeight) param_blur = 1.f;
	Fvector2 shift, p0, p1;
	shift.set(.5f / tw, .5f / th);
	shift.mul(param_blur);
	p0.set(.5f / tw, .5f / th).add(shift);
	p1.set((tw + .5f) / tw, (th + .5f) / th).add(shift);

	// Calculate Duality TC
	float shift_u = param_duality_h * .5f;
	float shift_v = param_duality_v * .5f;

	r0.set(p0.x, p0.y);
	r1.set(p1.x - shift_u, p1.y - shift_v);
	l0.set(p0.x + shift_u, p0.y + shift_v);
	l1.set(p1.x, p1.y);
}

BOOL CRenderTarget::u_need_PP()
{
	bool _blur = (param_blur > 0.001f);
	bool _gray = (param_gray > 0.001f);
	bool _noise = (param_noise > 0.001f);
	bool _dual = (param_duality_h > 0.001f) || (param_duality_v > 0.001f);

	// bool	_menu_pp= g_pGamePersistent?g_pGamePersistent->OnRenderPPUI_query():false;

	bool _cbase = false;
	{
		int _r = color_get_R(param_color_base);
		_r = _abs(_r - int(0x7f));
		int _g = color_get_G(param_color_base);
		_g = _abs(_g - int(0x7f));
		int _b = color_get_B(param_color_base);
		_b = _abs(_b - int(0x7f));
		if (_r > 2 || _g > 2 || _b > 2) _cbase = true;
	}
	bool _cadd = false;
	{
		//int		_r	= color_get_R(param_color_add)	;
		//int		_g	= color_get_G(param_color_add)	;
		//int		_b	= color_get_B(param_color_add)	;
		//if (_r>2 || _g>2 || _b>2)	_cadd	= true	;
		int _r = _abs((int)(param_color_add.x * 255));
		int _g = _abs((int)(param_color_add.y * 255));
		int _b = _abs((int)(param_color_add.z * 255));
		if (_r > 2 || _g > 2 || _b > 2) _cadd = true;
	}
	return _blur || _gray || _noise || _dual || _cbase || _cadd || u_need_CM() || get_under_fire_edge_blur() > 0.002f;
}

bool CRenderTarget::u_need_CM()
{
	return (param_color_map_influence > 0.001f);
}

struct TL_2c3uv
{
	Fvector4 p;
	u32 color0;
	u32 color1;
	Fvector2 uv [3];
	IC void set(float x, float y, u32 c0, u32 c1, float u0, float v0, float u1, float v1, float u2, float v2)
	{
		p.set(x, y, EPS_S, 1.f);
		color0 = c0;
		color1 = c1;
		uv[0].set(u0, v0);
		uv[1].set(u1, v1);
		uv[2].set(u2, v2);
	}
};

ref_rt& CRenderTarget::PostprocessColor()
{
	return dlss::Configured() ? rt_dlss_post_color : (RImplementation.o.dx10_msaa ? rt_Generic : rt_Color);
}

ref_rt& CRenderTarget::PostprocessSource()
{
	return dlss::Configured() ? rt_dlss_post_source : rt_Generic_0;
}

void CRenderTarget::DrawNativeScreenQuad(ref_selement& element, float width, float height)
{
    RCache.set_Element(element);
    DrawBoundNativeScreenQuad(width, height);
}

void CRenderTarget::DrawBoundNativeScreenQuad(float width, float height)
{
    u32 offset;
    auto* vertices = static_cast<FVF::TL*>(RCache.Vertex.Lock(4, g_combine->vb_stride, offset));
    const u32 color = color_rgba(0, 0, 0, 255);
    vertices[0].set(0, height, EPS_S, 1, color, 0, 1);
    vertices[1].set(0, 0, EPS_S, 1, color, 0, 0);
    vertices[2].set(width, height, EPS_S, 1, color, 1, 1);
    vertices[3].set(width, 0, EPS_S, 1, color, 1, 0);
    RCache.Vertex.Unlock(4, g_combine->vb_stride);
    RCache.set_Geometry(g_combine);
    RCache.Render(D3DPT_TRIANGLELIST, offset, 0, 4, 0, 2);
}

void CRenderTarget::PrepareBlurMotion()
{
    if (!dlss::Configured()) return;
    PROF_EVENT("Render.Upscaler.MotionBlurInput");
    gra_temporal::Restore(RCache);
    u_setrt(rt_gra_blur_vectors, nullptr, nullptr, nullptr);
    RCache.set_Element(s_gra_blur_vectors->E[2]);
    const auto current = dlss::RasterJitter(), previous = dlss::PreviousRasterJitter();
    RCache.set_c("gra_blur_jitter", dlss::TemporalScene() ? (current.x - previous.x) / dlss::RenderWidth() : 0,
        dlss::TemporalScene() ? (current.y - previous.y) / dlss::RenderHeight() : 0, 0, 0);
    RCache.set_CullMode(CULL_NONE);
    RCache.set_Stencil(FALSE);
    RCache.set_ColorWriteEnable();
    DrawNativeScreenQuad(s_gra_blur_vectors->E[2], float(dlss::RenderWidth()), float(dlss::RenderHeight()));
}

void CRenderTarget::PrepareFsrColor(ref_rt& destination)
{
    if (!dlss::UsesFsr()) return;
    PROF_EVENT("Render.Upscaler.LinearColor");
    gra_temporal::Restore(RCache);
    u_setrt(destination, nullptr, nullptr, nullptr);
    RCache.set_Element(s_dlss_copy->E[3]);
    RCache.set_c("gra_gamma", ps_r2_img_gamma, 0, 0, 0);
    RCache.set_CullMode(CULL_NONE);
    RCache.set_Stencil(FALSE);
    RCache.set_ColorWriteEnable();
    DrawNativeScreenQuad(s_dlss_copy->E[3], float(dlss::RenderWidth()), float(dlss::RenderHeight()));
}

// The electronic screen has its own changing image, independent of world motion.
void CRenderTarget::phase_3DSSReticle_temporal()
{
    extern Fvector4 ps_s3ds_param_3;
    extern int ps_markswitch_current;
    thermal_overlay_ready = false;
    optical_overlay_ready = false;
    const bool has_scope = dlss::Active() && RImplementation.mapScopeHUDSorted.size();
    const bool thermal = has_scope && ps_s3ds_param_3.x >= 1.5f && ps_markswitch_current < 2;
    const bool optical = has_scope && ps_s3ds_param_3.x < 1.5f && !dlss::UsesFsr() &&
        !RImplementation.o.dx11_hdr10 && ps_r2_nightvision <= 0 && ps_r2_heatvision <= 0;
    if (!thermal && !optical)
    {
        nvg_scope_mark_ready = dlss::Active() && !dlss::UsesFsr() && ps_r2_nightvision > 0 && rt_gra_nvg_scope_mark;
        if (nvg_scope_mark_ready)
        {
            const float clear[4]{};
            HW.pContext->ClearRenderTargetView(rt_gra_nvg_scope_mark->pRT, clear);
        }
        phase_3DSSReticle();
        return;
    }
    if (!rt_gra_thermal_overlay)
        rt_gra_thermal_overlay.create("$user$gra_thermal_overlay", dlss::RenderWidth(), dlss::RenderHeight(), D3DFMT_A16B16G16R16F);
    const float clear[4]{};
    HW.pContext->ClearRenderTargetView(rt_gra_thermal_overlay->pRT, clear);
    std::swap(rt_Generic_0, rt_gra_thermal_overlay);
    phase_3DSSReticle(&rt_gra_thermal_overlay);
    std::swap(rt_Generic_0, rt_gra_thermal_overlay);
    thermal_overlay_ready = thermal;
    optical_overlay_ready = optical;
    if (optical && !thermal)
    {
        HW.pContext->OMSetRenderTargets(0, nullptr, nullptr);
        u_setrt(rt_Generic_0, nullptr, nullptr, nullptr);
        RCache.set_Element(s_dlss_copy->E[5]);
        RCache.set_CullMode(CULL_NONE);
        RCache.set_Stencil(FALSE);
        RCache.set_ColorWriteEnable(D3DCOLORWRITEENABLE_RED | D3DCOLORWRITEENABLE_GREEN | D3DCOLORWRITEENABLE_BLUE);
        RCache.set_c("gra_encode", 1.f, 0.f, 0.f, 0.f);
        DrawBoundNativeScreenQuad(float(rt_Generic_0->dwWidth), float(rt_Generic_0->dwHeight));
        RCache.set_ColorWriteEnable();
        RCache.set_CullMode(CULL_CCW);
    }
    u_setrt(rt_Generic_0, nullptr, nullptr, dlss::SceneDepth());
    HW.pContext->OMSetRenderTargets(0, nullptr, nullptr);
}

void CRenderTarget::DrawNvgLightPass(ref_rt& destination, ref_selement& element, float eighth, const Fvector4* history)
{
    u_setrt(destination, nullptr, nullptr, nullptr);
    HW.pContext->OMSetRenderTargets(1, &destination->pRT, nullptr);
    set_viewport_size(HW.pContext, float(destination->dwWidth), float(destination->dwHeight));
    RCache.set_CullMode(CULL_NONE);
    RCache.set_Stencil(FALSE);
    RCache.set_Element(element);
    RCache.set_c("gra_washout_filter", 1.f / dlss::RenderWidth(), 1.f / dlss::RenderHeight(), eighth, 0.f);
    RCache.set_c("gra_thermal_ready", thermal_overlay_ready ? 1.f : 0.f);
    RCache.set_c("gra_nvg_sensor_color", 0.f);
    if (history)
        RCache.set_c("gra_history_params", *history);
    DrawNativeScreenQuad(element, float(destination->dwWidth), float(destination->dwHeight));
}

void CRenderTarget::StabilizeNvgWashout(float jitterX, float jitterY)
{
    const unsigned generation = dlss::HistoryGeneration();
    const bool reuse = nvg_history_frame + 1 == Device.dwFrame && nvg_history_generation == generation;
    const float weight = 1.f - expf(-6.32163f * Device.fTimeDelta);
    Fvector4 params;
    params.set(jitterX / dlss::RenderWidth(), jitterY / dlss::RenderHeight(), weight, reuse ? 1.f : 0.f);
    for (unsigned index = 0; index < 2; ++index)
    {
        DrawNvgLightPass(rt_gra_nvg_next[index], s_gra_nvg_history->E[index], 0.f, &params);
        HW.pContext->OMSetRenderTargets(0, nullptr, nullptr);
        HW.pContext->CopyResource(rt_gra_nvg_history[index]->pSurface, rt_gra_nvg_next[index]->pSurface);
        DrawNvgLightPass(index == 0 ? rt_blur_4 : rt_blur_8, s_gra_nvg_history->E[index + 2]);
    }
    nvg_history_generation = generation;
    nvg_history_frame = Device.dwFrame;
}

void CRenderTarget::phase_dlss_postprocess()
{
    if (!dlss::Configured())
    {
        dlss::EndScene();
        return;
    }
    PROF_EVENT("Render.Upscaler.ResolveAndOverlays");
	const auto sceneJitter = dlss::RasterJitter();
    ID3D11Texture2D* color = rt_Color->pSurface;
    if (dlss::Active() && dlss::LinearColor())
    {
        PrepareFsrColor(rt_gra_linear_color);
        color = rt_gra_linear_color->pSurface;
    }
    if (dlss::Active())
    {
        gra_temporal::ProfileFrame();
        PROF_EVENT("Render.Upscaler.ResolveMotion");
        gra_temporal::Restore(RCache);
        u_setrt(rt_gra_motion_resolved, rt_gra_reactive, nullptr, nullptr);
        RCache.set_Element(s_gra_motion_resolve->E[0]);
        Fmatrix reprojection, skyReprojection;
        gra_temporal::Reprojection(reprojection, false, true);
        gra_temporal::Reprojection(skyReprojection, true, true);
        RCache.set_c("gra_reproject", reprojection);
        RCache.set_c("gra_reproject_sky", skyReprojection);
        const auto previousJitter = dlss::PreviousRasterJitter();
        RCache.set_c("gra_resolve_jitter", (sceneJitter.x - previousJitter.x) / dlss::RenderWidth(),
            (sceneJitter.y - previousJitter.y) / dlss::RenderHeight(), 0, 0);
        RCache.set_CullMode(CULL_NONE);
        RCache.set_Stencil(FALSE);
        RCache.set_ColorWriteEnable();
        DrawNativeScreenQuad(s_gra_motion_resolve->E[0], float(dlss::RenderWidth()), float(dlss::RenderHeight()));
        // r_upscaler_motion 0 is a diagnostic: reconstruct with zero motion vectors and no reactive mask.
        if (!ps_r_upscaler_motion)
        {
            const float zero[4]{};
            HW.pContext->ClearRenderTargetView(rt_gra_motion_resolved->pRT, zero);
            HW.pContext->ClearRenderTargetView(rt_gra_reactive->pRT, zero);
        }
    }
    const bool washoutAfterDlss = dlss::Active() && ps_r2_nightvision > 0 && rt_gra_nvg_packed;
    if (washoutAfterDlss)
    {
        gra_temporal::Restore(RCache);
        DrawNvgLightPass(rt_gra_nvg_packed, s_gra_nvg_washout->E[0]);
        color = rt_gra_nvg_packed->pSurface;
        HW.pContext->OMSetRenderTargets(0, nullptr, nullptr);
    }
    const bool nativeDlss = dlss::Active() && !dlss::UsesFsr();
	const bool dlssOutput = dlss::Evaluate(color, rt_gra_motion_resolved->pSurface, rt_gra_reactive->pSurface);
	dlss::EndScene();
	if (!dlss::Configured()) return;

    if (dlssOutput && washoutAfterDlss)
    {
        DrawNvgLightPass(rt_blur_h_4, s_gra_nvg_washout->E[1]);
        DrawNvgLightPass(rt_blur_4, s_gra_nvg_washout->E[2]);
        DrawNvgLightPass(rt_blur_h_8, s_gra_nvg_washout->E[1], 1.f);
        DrawNvgLightPass(rt_blur_8, s_gra_nvg_washout->E[3]);
        StabilizeNvgWashout(sceneJitter.x, sceneJitter.y);
    }

	// Separate display-resolution overlay buffers. Never feed screen-locked
	// distortion, NV noise or fake scopes back into the scene's DLSS history.
	u_setrt(rt_dlss_post_source, nullptr, nullptr, nullptr);
	RImplementation.rmNormal();
	RCache.set_CullMode(CULL_NONE);
	RCache.set_Stencil(FALSE);
	RCache.set_ColorWriteEnable();
	u32 offset;
	const float w = float(Device.dwWidth), h = float(Device.dwHeight);
	FVF::TL* vertices = (FVF::TL*)RCache.Vertex.Lock(4, g_combine->vb_stride, offset);
	vertices[0].set(0, h, EPS_S, 1, 0xffffffff, 0, 1);
	vertices[1].set(0, 0, EPS_S, 1, 0xffffffff, 0, 0);
	vertices[2].set(w, h, EPS_S, 1, 0xffffffff, 1, 1);
	vertices[3].set(w, 0, EPS_S, 1, 0xffffffff, 1, 0);
	RCache.Vertex.Unlock(4, g_combine->vb_stride);
	// Fuse optional CAS into the existing resolve draw: no extra target or copy.
	const bool sharpen = dlssOutput && !dlss::UsesFsr() && ps_r_dlss_sharpness > 0.0f;
	RCache.set_Element(s_dlss_copy->E[dlssOutput ? (sharpen ? 2 : 0) : 1]);
	if (sharpen) RCache.set_c("gra_sharpening", ps_r_dlss_sharpness, 0.f, 0.f, 0.f);
    RCache.set_c("gra_encode", dlssOutput && dlss::LinearColor() ? 1.0f / ps_r2_img_gamma : 1.0f, 0, 0, 0);
	RCache.set_Geometry(g_combine);
	RCache.Render(D3DPT_TRIANGLELIST, offset, 0, 4, 0, 2);

    // Existing NVG/heat/scope shaders see native-sized inputs, including shaders
    // that use integer depth loads rather than normalized texture coordinates.
    u_setrt(rt_gra_post_position, rt_gra_post_heat, nullptr, HW.pBaseZB);
    RCache.set_Element(s_gra_post_inputs->E[1]);
    RCache.set_c("gra_post_scale", float(dlss::RenderWidth()) / w, float(dlss::RenderHeight()) / h,
        sceneJitter.x, sceneJitter.y);
    RCache.set_ZFunc(D3DCMP_ALWAYS);
    RCache.set_ColorWriteEnable();
    RCache.Render(D3DPT_TRIANGLELIST, offset, 0, 4, 0, 2);
    gra_temporal::DisplayInputs(rt_Position->pTexture._get(), rt_gra_post_position->pTexture->get_SRView(),
        rt_Heat->pTexture._get(), rt_gra_post_heat->pTexture->get_SRView());
    RCache.InvalidateAfterCommandList();
    u_setrt(rt_dlss_post_source, nullptr, nullptr, HW.pBaseZB);

    if (optical_overlay_ready || thermal_overlay_ready)
    {
        u_setrt(rt_dlss_post_source, nullptr, nullptr, nullptr);
        RCache.set_CullMode(CULL_NONE);
        RCache.set_Stencil(FALSE);
        RCache.set_ColorWriteEnable();
        RCache.set_Element(s_dlss_copy->E[4]);
        RCache.set_c("gra_encode", 1.f, 0, 0, 0);
        DrawNativeScreenQuad(s_dlss_copy->E[4], w, h);
        u_setrt(rt_dlss_post_source, nullptr, nullptr, HW.pBaseZB);
    }

    const bool capture_nvg_laser = ps_r2_nightvision > 0 && rt_gra_nvg_laser;
    if (capture_nvg_laser)
    {
        const float clear[4] = {};
        HW.pContext->ClearRenderTargetView(rt_gra_nvg_laser->pRT, clear);
    }

	const bool native_lasers = RImplementation.mapGraWorldLasers.size() || RImplementation.mapGraHudLasers.size();
	if (native_lasers)
	{
        extern Fvector4 ps_s3ds_param_3;
        const auto reticleType = int(ps_s3ds_param_3.y);
        constexpr int screenReticle = 6, flatScreenReticle = 8;
        const bool maskOcular = nativeDlss && capture_nvg_laser && RImplementation.mapScopeHUDSorted.size() &&
            !Device.m_SecondViewport.IsSVPActive() && ps_s3ds_param_3.x < 0.5f &&
            reticleType != screenReticle && reticleType != flatScreenReticle;
        if (maskOcular)
        {
            constexpr u32 ocularBit = R_dsgraph_structure::OcularLaserStencilBit;
            RCache.set_Element(s_dlss_copy->E[1]);
            RCache.set_c("gra_encode", 1.f, 0.f, 0.f, 0.f);
            RCache.set_CullMode(CULL_NONE);
            RCache.set_ColorWriteEnable(0);
            RCache.set_Stencil(TRUE, D3DCMP_ALWAYS, 0, ocularBit, ocularBit,
                D3DSTENCILOP_KEEP, D3DSTENCILOP_REPLACE, D3DSTENCILOP_KEEP);
            DrawBoundNativeScreenQuad(w, h);
            RImplementation.r_dsgraph_stamp_laser_ocular();
        }
        if (capture_nvg_laser)
            RCache.set_RT(rt_gra_nvg_laser->pRT, 3);
		RCache.set_CullMode(CULL_CCW);
		RCache.set_Stencil(FALSE);
		RCache.set_ColorWriteEnable();
		RImplementation.r_dsgraph_render_native_lasers(maskOcular);
        RCache.set_Stencil(FALSE);
        if (capture_nvg_laser)
        {
            RCache.set_RT(nullptr, 3);
            // The backend binds shader resources before applying queued render targets.
            HW.pContext->OMSetRenderTargets(1, &rt_dlss_post_source->pRT, HW.pBaseZB);
        }
	}

	// Only defer direct UI draws when wearable surfaces were found in this view.
	// A normal weapon/device must not trigger an additional native depth pass.
	if (g_hud && g_hud->RenderActiveItemUIQuery())
		RImplementation.r_dsgraph_render_hud_ui();

	if (ps_r2_mask_control.x > 0)
	{
		phase_gasmask_dudv();
		if (ps_r2_drops_control.x > 0) phase_gasmask_drops();
	}
	if (ps_r2_nightvision > 0)
		phase_nightvision(dlssOutput && !dlss::UsesFsr() && !RImplementation.o.dx11_hdr10);
    thermal_overlay_ready = false;
    optical_overlay_ready = false;
	nvg_scope_mark_ready = false;
	if (ps_r2_heatvision > 0) phase_heatvision();
	if (scope_fake_enabled) phase_fakescope();
}

void CRenderTarget::phase_pp()
{
	phase_dlss_postprocess();
	// combination/postprocess
	u_setrt(Device.dwWidth, Device.dwHeight, HW.pBaseRT,NULL,NULL, HW.pBaseZB);
	RImplementation.rmNormal();
	//	Element 0 for for normal post-process
	//	Element 4 for color map post-process
	bool bCMap = u_need_CM();
	//RCache.set_Element	(s_postprocess->E[bCMap ? 4 : 0]);
	if (dlss::Configured())
	{
		RCache.set_Element(s_dlss_postprocess->E[bCMap ? 4 : 0]);
	}
	else if (!RImplementation.o.dx10_msaa)
	{
		//		RCache.set_Shader	(s_postprocess	);
		RCache.set_Element(s_postprocess->E[bCMap ? 4 : 0]);
	}
	else
	{
		//		RCache.set_Shader( s_postprocess_msaa );
		RCache.set_Element(s_postprocess_msaa->E[bCMap ? 4 : 0]);
	}

	int gblend = clampr(iFloor((1 - param_gray) * 255.f), 0, 255);
	int nblend = clampr(iFloor((1 - param_noise) * 255.f), 0, 255);
	u32 p_color = subst_alpha(param_color_base, nblend);
	u32 p_gray = subst_alpha(param_color_gray, gblend);
	Fvector p_brightness = param_color_add;
	// Msg				("param_gray:%f(%d),param_noise:%f(%d)",param_gray,gblend,param_noise,nblend);
	// Msg				("base: %d,%d,%d",	color_get_R(p_color),		color_get_G(p_color),		color_get_B(p_color));
	// Msg				("gray: %d,%d,%d",	color_get_R(p_gray),		color_get_G(p_gray),		color_get_B(p_gray));
	// Msg				("add:  %d,%d,%d",	color_get_R(p_brightness),	color_get_G(p_brightness),	color_get_B(p_brightness));

	// Draw full-screen quad textured with our scene image
	u32 Offset;
	float _w = float(Device.dwWidth);
	float _h = float(Device.dwHeight);

	Fvector2 n0, n1, r0, r1, l0, l1;
	u_calc_tc_duality_ss(r0, r1, l0, l1);
	u_calc_tc_noise(n0, n1);

	// Fill vertex buffer
	float du = ps_r1_pps_u, dv = ps_r1_pps_v;
	TL_2c3uv* pv = (TL_2c3uv*)RCache.Vertex.Lock(4, g_postprocess.stride(), Offset);
	pv->set(du + 0, dv + float(_h), p_color, p_gray, r0.x, r1.y, l0.x, l1.y, n0.x, n1.y);
	pv++;
	pv->set(du + 0, dv + 0, p_color, p_gray, r0.x, r0.y, l0.x, l0.y, n0.x, n0.y);
	pv++;
	pv->set(du + float(_w), dv + float(_h), p_color, p_gray, r1.x, r1.y, l1.x, l1.y, n1.x, n1.y);
	pv++;
	pv->set(du + float(_w), dv + 0, p_color, p_gray, r1.x, r0.y, l1.x, l0.y, n1.x, n0.y);
	pv++;
	RCache.Vertex.Unlock(4, g_postprocess.stride());

	// Actual rendering
	static shared_str s_brightness = "c_brightness";
	static shared_str s_colormap = "c_colormap";
	RCache.set_c(s_brightness, p_brightness.x, p_brightness.y, p_brightness.z, 0);
	RCache.set_c(s_colormap, param_color_map_influence, param_color_map_interpolate, 0, 0);
	static shared_str s_under_fire_blur = "c_under_fire_blur";
	const float underFireBlur = get_under_fire_edge_blur();
	RCache.set_c(s_under_fire_blur, underFireBlur, 0, 0, 0);
	RCache.set_Geometry(g_postprocess);
	RCache.Render(D3DPT_TRIANGLELIST, Offset, 0, 4, 0, 2);
}
