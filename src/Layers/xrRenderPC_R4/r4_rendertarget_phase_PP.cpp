#include "stdafx.h"
#include "svp_target.h"
#include "../xrRender/svp_constants.h"
#include "../../xrEngine/CustomHUD.h"
#include "../../xrEngine/UnderFirePostprocess.h"
#include "r4_rendertarget.h"
#include "../../../gamedata/shaders/r3/scope_defines.h"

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

bool CRenderTarget::CanUseNativeOpticalOverlay()
{
    return dlss::Active() && !dlss::UsesFsr() && !RImplementation.o.dx11_hdr10 &&
        ps_r2_nightvision <= 0 && ps_r2_heatvision <= 0;
}

bool CRenderTarget::CanReplayOpticalLasersUnderNvg()
{
    return Device.true_pip_on && dlss::Active() && !dlss::UsesFsr() && !RImplementation.o.dx11_hdr10 &&
        ps_r2_nightvision > 0 && ps_r2_heatvision <= 0;
}

// Resolve scope images that move independently of the main view outside its temporal history.
void CRenderTarget::phase_3DSSReticle_temporal()
{
    thermal_overlay_ready = false;
    optical_overlay_ready = false;
    const auto optic = ReadSvpOptics();
    const bool active = dlss::Active();
    const bool thermal = active && optic.IsThermalDisplayOn();
    const bool nativeOptical = CanUseNativeOpticalOverlay();
    const bool optical = nativeOptical && svp_has_optical_scene() &&
        Device.m_SecondViewport.svp_image_ready && RImplementation.TargetSVP &&
        !RImplementation.GMBase.RGraph.mapScopeHUDSorted.empty();
    const bool legacy_optical = nativeOptical && !Device.true_pip_on &&
        !optic.HasElectronicImage() && !optic.IsScreen() &&
        !RImplementation.GMBase.RGraph.mapScopeHUDSorted.empty();
    if (!thermal && !optical && !legacy_optical)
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
    rendering_thermal_overlay = thermal;
    optical_overlay_ready = optical || legacy_optical;
    phase_3DSSReticle(legacy_optical ? &rt_gra_thermal_overlay : nullptr);
    // The image pass fills the aperture. Preserve opaque coverage after translucent lens layers.
    if (Device.true_pip_on && !RImplementation.GMBase.RGraph.mapScopeHUDSorted.empty())
    {
        u_setrt(rt_Generic_0, nullptr, nullptr, dlss::SceneDepth());
        RCache.set_CullMode(CULL_CCW);
        RCache.set_Stencil(FALSE);
        draw_scope(s_scope_color_write, []()
        {
            RCache.set_c("scope_phase", SCOPE_PHASE_JITTERFIX);
            RCache.set_ColorWriteEnable(D3DCOLORWRITEENABLE_ALPHA);
        });
        RCache.set_ColorWriteEnable();
    }
    rendering_thermal_overlay = false;
    std::swap(rt_Generic_0, rt_gra_thermal_overlay);
    thermal_overlay_ready = thermal;
    if (optical_overlay_ready && !thermal)
    {
        // Occlude the scene with the same coverage used by the late lens composite.
        HW.pContext->OMSetRenderTargets(0, nullptr, nullptr);
        u_setrt(rt_Generic_0, nullptr, nullptr, nullptr);
        auto& coverage = s_dlss_copy->E[5];
        RCache.set_Element(coverage);
        RCache.set_CullMode(CULL_NONE);
        RCache.set_Stencil(FALSE);
        RCache.set_ColorWriteEnable(D3DCOLORWRITEENABLE_RED | D3DCOLORWRITEENABLE_GREEN | D3DCOLORWRITEENABLE_BLUE);
        RCache.set_c("gra_encode", 1.f, 0.f, 0.f, 0.f);
        DrawNativeScreenQuad(coverage, float(rt_Generic_0->dwWidth), float(rt_Generic_0->dwHeight));
        RCache.set_ColorWriteEnable();
        RCache.set_CullMode(CULL_CCW);
    }
    u_setrt(rt_Generic_0, nullptr, nullptr, dlss::SceneDepth());
    // Release the overlay RTV before the near-blur pass binds it as an SRV.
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
    RCache.set_c("gra_nvg_sensor_color", 1.f);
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
        // Main-view motion cannot reproject a different camera's image.
        if (ps_r_upscaler_motion && !dlss::UsesFsr() &&
            (svp_has_optical_scene() || ps_r2_nightvision > 0) && Device.true_pip_on
            && Device.m_SecondViewport.svp_image_ready && !thermal_overlay_ready && !optical_overlay_ready
            && !RImplementation.GMBase.RGraph.mapScopeHUDSorted.empty())
        {
            EnsureScopeShaders();
            u_setrt(rt_gra_reactive, nullptr, nullptr, dlss::SceneDepth());
            RCache.set_CullMode(CULL_CCW);
            RCache.set_Stencil(FALSE);
            RCache.set_ColorWriteEnable();
            draw_scope(s_scope_color_write, []()
            {
                RCache.set_c("scope_phase", SCOPE_PHASE_JITTERFIX);
                RCache.set_c("gra_scope_reactive", 1.f);
            });
            HW.pContext->OMSetRenderTargets(0, nullptr, nullptr);
        }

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
	const bool nativeReflex = dlss::Active();
    const bool nativeDlss = nativeReflex && !dlss::UsesFsr();
    const auto& viewport = Device.m_SecondViewport;
    const bool primaryScopeActive = viewport.IsSVPActive() && !viewport.svp_alt_sight;
    const bool nvgScopeReplay = primaryScopeActive && CanReplayOpticalLasersUnderNvg();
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
    const bool flat_panel_nvg = thermal_overlay_ready && ps_r2_nightvision > 0 && ReadSvpOptics().IsFlatScreen();
    RCache.set_c("gra_thermal_panel_depth", flat_panel_nvg ? 1.f : 0.f);
    RCache.set_c("gra_post_scale", float(dlss::RenderWidth()) / w, float(dlss::RenderHeight()) / h,
        sceneJitter.x, sceneJitter.y);
    RCache.set_ZFunc(D3DCMP_ALWAYS);
    RCache.set_ColorWriteEnable();
    RCache.Render(D3DPT_TRIANGLELIST, offset, 0, 4, 0, 2);
    gra_temporal::DisplayInputs(rt_Position->pTexture._get(), rt_gra_post_position->pTexture->get_SRView(),
        rt_Heat->pTexture._get(), rt_gra_post_heat->pTexture->get_SRView());
    RCache.InvalidateAfterCommandList();
    u_setrt(rt_dlss_post_source, nullptr, nullptr, HW.pBaseZB);

    const auto composite_scope_overlay = [&]()
    {
        u_setrt(rt_dlss_post_source, nullptr, nullptr, nullptr);
        RCache.set_Element(s_dlss_copy->E[4]);
        RCache.set_CullMode(CULL_NONE);
        RCache.set_Stencil(FALSE);
        RCache.set_ColorWriteEnable();
        RCache.set_c("gra_encode", 1.f, 0, 0, 0);
        DrawNativeScreenQuad(s_dlss_copy->E[4], w, h);
    };
    if (optical_overlay_ready)
    {
        composite_scope_overlay();
        u_setrt(rt_dlss_post_source, nullptr, nullptr, HW.pBaseZB);
    }

    const bool capture_nvg_laser = ps_r2_nightvision > 0 && rt_gra_nvg_laser;
    if (capture_nvg_laser)
    {
        const float clear[4] = {};
        HW.pContext->ClearRenderTargetView(rt_gra_nvg_laser->pRT, clear);
    }

    const auto& graph = RImplementation.GMBase.RGraph;
    const bool hasLasers = !graph.mapGraWorldLasers.empty() || !graph.mapGraHudLasers.empty();
    const bool opticalOverlayNeedsDepth = nativeReflex && optical_overlay_ready &&
        (hasLasers || !graph.mapReflexHUDSorted.empty());
    if (opticalOverlayNeedsDepth || (nvgScopeReplay && hasLasers && !graph.mapScopeHUDSorted.empty()))
    {
        u_setrt(rt_dlss_post_source, nullptr, nullptr, HW.pBaseZB);
        RCache.set_CullMode(CULL_CCW);
        RCache.set_Stencil(FALSE);
        draw_eyepiece_depth();
    }

    u32 laserOcclusionBit = 0;
    if (capture_nvg_laser && nativeDlss && hasLasers && !graph.mapScopeHUDSorted.empty() &&
        !primaryScopeActive)
    {
        const auto optic = ReadSvpOptics();
        if (!optic.HasElectronicImage() && !optic.IsScreen())
        {
            EnsureScopeShaders();
            if (s_scope_depth_write && s_scope_depth_write->E[0])
            {
                laserOcclusionBit = 0x80;
                // Mask the aperture in display space so HUD and world lasers use the same occlusion.
                auto& clearStencilBit = s_dlss_copy->E[1];
                RCache.set_Element(clearStencilBit);
                RCache.set_c("gra_encode", 1.f, 0.f, 0.f, 0.f);
                RCache.set_CullMode(CULL_NONE);
                RCache.set_ColorWriteEnable(0);
                RCache.set_Stencil(TRUE, D3DCMP_ALWAYS, 0, laserOcclusionBit, laserOcclusionBit,
                    D3DSTENCILOP_KEEP, D3DSTENCILOP_REPLACE, D3DSTENCILOP_KEEP);
                DrawBoundNativeScreenQuad(w, h);

                RCache.set_CullMode(CULL_CCW);
                draw_scope(s_scope_depth_write, [laserOcclusionBit]()
                {
                    RCache.set_c("scope_phase", 0);
                    RCache.set_c("scope_depth_value", -1.f);
                    RCache.set_Z(FALSE);
                    RCache.set_ColorWriteEnable(0);
                    RCache.set_Stencil(TRUE, D3DCMP_ALWAYS, laserOcclusionBit, laserOcclusionBit, laserOcclusionBit,
                        D3DSTENCILOP_KEEP, D3DSTENCILOP_REPLACE, D3DSTENCILOP_KEEP);
                });
                RCache.set_ColorWriteEnable();
                RCache.set_Stencil(FALSE);
            }
        }
    }
    extern Fvector4 ps_ssfx_wpn_dof_1;
    extern int ps_r__svp_wpn_dof;
    const bool world_laser_dof = !graph.mapGraWorldLasers.empty() && s_dof && s_dof->E[2] &&
        RImplementation.o.ssfx_core && ps_r2_ls_flags.test(R2FLAG_DOF) &&
        (ps_ssfx_wpn_dof_1.w > 0.f || ps_ssfx_wpn_dof_1.z > 0.f) &&
        (ps_r__svp_wpn_dof || !Device.true_pip_on || !Device.m_SecondViewport.IsScopeRenderActive());
    if (world_laser_dof)
    {
        PROF_EVENT("Render.Upscaler.WorldLaserDof");
        const float clear[4] = {};
        HW.pContext->ClearRenderTargetView(rt_dlss_post_color->pRT, clear);
        u_setrt(rt_dlss_post_color, nullptr, nullptr, HW.pBaseZB);
        RCache.set_CullMode(CULL_CCW);
        RCache.set_Stencil(FALSE);
        RCache.set_ColorWriteEnable();
        RImplementation.GMBase.r_dsgraph_render_native_lasers(true, false, laserOcclusionBit);

        u_setrt(rt_dlss_post_source, nullptr, nullptr, HW.pBaseZB);
        if (capture_nvg_laser)
            RCache.set_RT(rt_gra_nvg_laser->pRT, 3);
        // Unbind the laser capture before applying it as a shader input.
        HW.pContext->OMSetRenderTargets(1, &rt_dlss_post_source->pRT, HW.pBaseZB);
        RCache.set_Element(s_dof->E[2]);
        RCache.set_CullMode(CULL_NONE);
        RCache.set_Stencil(laserOcclusionBit != 0, D3DCMP_EQUAL, 0, laserOcclusionBit, 0);
        RCache.set_ColorWriteEnable();
        DrawBoundNativeScreenQuad(w, h);
    }
    if (capture_nvg_laser)
        RCache.set_RT(rt_gra_nvg_laser->pRT, 3);
    if (hasLasers)
    {
        RCache.set_CullMode(CULL_CCW);
        RCache.set_Stencil(FALSE);
        RCache.set_ColorWriteEnable();
        RImplementation.GMBase.r_dsgraph_render_native_lasers(true, true, laserOcclusionBit);
        RCache.set_Stencil(FALSE);
    }

    if (!graph.mapReflexHUDSorted.empty())
    {
        if (nativeReflex && !(Device.m_SecondViewport.IsScopeRenderActive() && Device.m_SecondViewport.svp_reflex_proxy_ok))
        {
            RCache.set_CullMode(CULL_CCW);
            RCache.set_Stencil(FALSE);
            RCache.set_ColorWriteEnable();
            draw_reflex();
        }
        RImplementation.GMBase.RGraph.mapReflexHUDSorted.clear();
    }

    if (capture_nvg_laser)
    {
        RCache.set_RT(nullptr, 3);
        // The backend binds shader resources before applying queued render targets.
        HW.pContext->OMSetRenderTargets(1, &rt_dlss_post_source->pRT, HW.pBaseZB);
    }

	// Only defer direct UI draws when wearable surfaces were found in this view.
	// A normal weapon/device must not trigger an additional native depth pass.
	const bool renderHudUi = RImplementation.GMBase.RGraph.hasNativeHudAttachments &&
		g_hud && g_hud->RenderActiveItemUIQuery();
	if (renderHudUi || !RImplementation.GMBase.RGraph.mapHUDNativeUi.empty())
	{
        PROF_EVENT("Render.Upscaler.NativeHUD");
		if (!reported_native_ui)
		{
			Msg("[Upscaler] HUD UI drawn after reconstruction: native=%ux%u, scene=%ux%u, meshes=%u, item_ui=%u",
				Device.dwWidth, Device.dwHeight, dlss::RenderWidth(), dlss::RenderHeight(),
				unsigned(RImplementation.GMBase.RGraph.mapHUDNativeUi.size()), unsigned(renderHudUi));
			reported_native_ui = true;
		}
		// Display depth was prepared together with the other postprocess inputs.
		RCache.set_CullMode(CULL_CCW);
		RImplementation.GMBase.r_dsgraph_render_native_ui(renderHudUi);
	}

    if (thermal_overlay_ready)
        composite_scope_overlay();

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
    if (ps_r2_heatvision > 0)
    {
        phase_heatvision();
        if (s_heatvision->E[4])
        {
            // Native HeatVision passes through combine_2 grading. The
            // display-resolution heat pass needs that grading here instead.
            u_setrt(rt_dlss_post_color, nullptr, nullptr, nullptr);
            HW.pContext->OMSetRenderTargets(1, &rt_dlss_post_color->pRT, nullptr);
            RCache.set_CullMode(CULL_NONE);
            RCache.set_Stencil(FALSE);
            RCache.set_ColorWriteEnable();
            DrawNativeScreenQuad(s_heatvision->E[4], w, h);
            HW.pContext->CopyResource(rt_dlss_post_source->pSurface, rt_dlss_post_color->pSurface);
        }
    }
	if (ps_r2_heatvision == 0 && scope_fake_enabled
		&& !(Device.true_pip_on && Device.m_SecondViewport.IsScopeRenderActive()))
		phase_fakescope();
}

void CRenderTarget::phase_pp()
{
	phase_dlss_postprocess();
	if (this == RImplementation.TargetMain)
		RImplementation.GMBase.RGraph.mapScopeHUDSorted.clear();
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
