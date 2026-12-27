#include "stdafx.h"
#include "../xrRender/texture_history.h"
#include <dxgi1_4.h>
#include "../xrRender/svp_constants.h"
#include <memory>
#include "../../xrEngine/igame_persistent.h"
#include "../xrRender/FBasicVisual.h"
#include "../../xrEngine/customhud.h"
#include "../../xrEngine/xr_object.h"
#include "../xrRender/SkeletonCustom.h"
#include "../../xrParticles/ParticlesAsyncManager.h"

#include "../xrRender/QueryHelper.h"
#include "../../Include/xrAPI/xrAPI.h"          // pip DRender, the debug-line backend for the scope_debug world overlay
#include "../../Include/xrRender/DebugRender.h" // pip IDebugRender::add_lines
#include "../xrRender/SkeletonX.h"              // pip CSkeletonX for the skinned lens bone transform
#include "svp_viewport_history.h"
#include "../../xrEngine/svp_optic_profile.h"
#include "svp_camera.h"                         // pip svpCamera + the hud geometry snapshot
#include "svp_stats.h"                          // pip per-viewport render-stats overlay

#include "gra_probe.inl"

static bool thermal_display_under_nvg()
{
	const auto optic = ReadSvpOptics();
	return dlss::ConfiguredForMainView() && ps_r2_nightvision > 0 && optic.IsFlatScreen()
		&& optic.IsThermalDisplayOn();
}

// set all per-viewport camera globals from an explicit view/proj/proj_hud
// called by SetActive, the main path still uses on_idle
void CRender::SetMatrices(Fmatrix view, Fmatrix projection, Fmatrix projection_hud)
{
	Device.mView.set(view);
	Device.mProject.set(projection);
	Device.mProjectHud.set(projection_hud);
	Device.mFullTransform.mul(Device.mProject, Device.mView);
	Device.mFullTransformHud.mul(Device.mProjectHud, Device.mView);

	Device.mInvView.invert(view);
	Device.mInvProject.invert(projection);
	Device.mInvProjectHud.invert(projection_hud);
	D3DXMatrixInverse((D3DXMATRIX*)&Device.mInvFullTransform, 0, (D3DXMATRIX*)&Device.mFullTransform);

	Device.mInvView.transform(Device.vCameraPosition.set(0, 0, 0));
	Device.mInvView.transform_dir(Device.vCameraDirection.set(0, 0, 1));
	Device.mInvView.transform_dir(Device.vCameraTop.set(0, 1, 0));
	Device.mInvView.transform_dir(Device.vCameraRight.set(1, 0, 0));

	Device.vCameraPosition_saved.set(Device.vCameraPosition);
	Device.mView_saved.set(Device.mView);
	Device.mProject_saved.set(Device.mProject);
	Device.mFullTransform_saved.set(Device.mFullTransform);

	float fFov, fAspect, _;
	projection.decompose_projection(fFov, fAspect, _, _);
	Device.fFOV = rad2deg(fFov);
	Device.fASPECT = fAspect;

	Device.m_pRender->SetCacheXform(Device.mView, Device.mProject);
	Device.prepare_matrices();
}


#include	"../xrRender/dxRenderDeviceRender.h"

void CRender::render_menu()
{
	PIX_EVENT(render_menu);
	//	Globals
	RCache.set_CullMode(CULL_CCW);
	RCache.set_Stencil(FALSE);
	RCache.set_ColorWriteEnable();

	// Main Render
	{
		Target->u_setrt(dlss::Configured() ? Target->rt_dlss_post_source : Target->rt_Generic_0, 0, 0, HW.pBaseZB);
		rmNormal();
		g_pGamePersistent->OnRenderPPUI_main(); // PP-UI
	}

	// Distort
	{
		FLOAT ColorRGBA[4] = {127.0f / 255.0f, 127.0f / 255.0f, 0.0f, 127.0f / 255.0f};
		const ref_rt& distort = dlss::Configured() ? Target->rt_dlss_post_color : Target->rt_Generic_1;
		Target->u_setrt(distort, 0, 0, HW.pBaseZB);
		HW.pContext->ClearRenderTargetView(distort->pRT, ColorRGBA);
		g_pGamePersistent->OnRenderPPUI_PP(); // PP-UI
	}

	// Actual Display
	Target->u_setrt(RenderScreenWidth(), RenderScreenHeight(), HW.pBaseRT,NULL,NULL, dlss::SceneDepth());
	RCache.set_Shader(Target->s_menu);
	RCache.set_Geometry(Target->g_menu);

	Fvector2 p0, p1;
	u32 Offset;
	auto C = color_rgba(255, 255, 255, 255);
	float _w = float(RenderScreenWidth());
	float _h = float(RenderScreenHeight());
	float d_Z = EPS_S;
	float d_W = 1.f;
	p0.set(.5f / _w, .5f / _h);
	p1.set((_w + .5f) / _w, (_h + .5f) / _h);

	FVF::TL* pv = (FVF::TL*)RCache.Vertex.Lock(4, Target->g_menu->vb_stride, Offset);
	pv->set(EPS, float(_h + EPS), d_Z, d_W, C, p0.x, p1.y);
	pv++;
	pv->set(EPS, EPS, d_Z, d_W, C, p0.x, p0.y);
	pv++;
	pv->set(float(_w + EPS), float(_h + EPS), d_Z, d_W, C, p1.x, p1.y);
	pv++;
	pv->set(float(_w + EPS), EPS, d_Z, d_W, C, p1.x, p0.y);
	pv++;
	RCache.Vertex.Unlock(4, Target->g_menu->vb_stride);
	RCache.Render(D3DPT_TRIANGLELIST, Offset, 0, 4, 0, 2);
}

extern u32 g_r;

static SvpViewRoute current_svp_route()
{
	const auto& viewport = Device.m_SecondViewport;
	return {viewport.GetSvpAdsSession(), scope_svp_enabled, viewport.electronic_sensor_active};
}

static void discard_svp_replay(CDSGraphManager& manager, CDetailManager* details)
{
	auto& graph = manager.RGraph;
	graph.clear_graph<false>(graph.mapStaticPasses, 0);
	graph.clear_graph<false>(graph.mapDynamicPasses, 0);
	graph.mapHUD.clear();
	graph.mapLOD.clear();
	graph.mapStaticSorted.Wmark.clear();
	graph.mapDynamicSorted.Wmark.clear();
	graph.mapHUDSorted.Wmark.clear();

	if (details && !ps_r__svp_skip_grass && ps_ssfx_grass_shadows.x <= 0)
	{
		for (auto& list : details->m_visibles)
			for (auto& visible : list)
				visible.clear_not_free();
	}
}

static void reset_svp_history(CRenderTarget* scope)
{
	if (!scope)
		return;

	scope->m_taa_seed_history = true;
	Device.matrices_previous[1] = Device.matrices[1];

	const auto clear = [](const ref_rt& target, float r, float g, float b, float a)
	{
		if (target && target->pRT)
		{
			const FLOAT color[4] = {r, g, b, a};
			HW.pContext->ClearRenderTargetView(target->pRT, color);
		}
	};
	// Invalid depth rejects reprojected pixels from the old view.
	clear(scope->rt_ssfx_prevPos, 0.f, 0.f, -0.001f, 0.f);
	clear(scope->rt_ssfx_ao, 1.f, 1.f, 1.f, 1.f);
	clear(scope->rt_ssfx_il, 0.f, 0.f, 0.f, 1.f);
	clear(scope->rt_ssfx_ssr, 0.f, 0.f, 0.f, 1.f);
	if (g_pGamePersistent && g_pGamePersistent->Environment().CurrentEnv)
	{
		const auto& fog = g_pGamePersistent->Environment().CurrentEnv->fog_color;
		clear(scope->rt_ssfx_water, fog.x, fog.y, fog.z, 1.f);
	}
}

// Estimate additional local usage for six frames after entering an optic.
static void update_optic_budget(bool active,bool entering)
{
    using namespace texture_history;
    aiming=active;
    optic_samples_left=0;
    if (entering) {
        observed=true;
        start_pass();
        baseline_mb=-1;
        sample_frames=6;
    }
    if (!sample_frames) return;
    --sample_frames;
    IDXGIAdapter3* adapter=nullptr;
    if (!HW.m_pAdapter || FAILED(HW.m_pAdapter->QueryInterface(IID_PPV_ARGS(&adapter)))) return;
    DXGI_QUERY_VIDEO_MEMORY_INFO info{};
    if (SUCCEEDED(adapter->QueryVideoMemoryInfo(0,DXGI_MEMORY_SEGMENT_GROUP_LOCAL,&info))) {
        const int mb=int(info.CurrentUsage>>20);
        if (baseline_mb<0) baseline_mb=mb;
        if (mb>baseline_mb) peak_mb=(std::max)(peak_mb,(std::min)(1024u,unsigned(mb-baseline_mb)));
    }
    adapter->Release();
}

void CRender::Render()
{
    dlss::EndScene();
    auto& viewport = Device.m_SecondViewport;
    viewport.svp_image_ready = false;
    viewport.svp_reflex_proxy_ok = false;
    GMBase.RGraph.mapHUDNativeUi.clear();
    GMBase.RGraph.mapGraWorldLasers.clear();
    GMBase.RGraph.mapGraHudLasers.clear();
    GMBase.RGraph.hasNativeHudAttachments = false;
	PIX_EVENT_C(CRender_Render, dx10_marker_frame);
	dx10_annotate_frame();

	rmNormal();

	bool _menu_pp = g_pGamePersistent ? g_pGamePersistent->OnRenderPPUI_query() : false;
	if (_menu_pp)
	{
		render_menu();
		return;
	};

	IMainMenu* pMainMenu = g_pGamePersistent ? g_pGamePersistent->m_pMainMenu : 0;
	bool bMenu = pMainMenu ? pMainMenu->CanSkipSceneRendering() : false;

	if (!(g_pGameLevel && g_hud)
		|| bMenu)
	{
		dlss::EndScene(true);
		Target->u_setrt(RenderScreenWidth(), RenderScreenHeight(), HW.pBaseRT,NULL,NULL, dlss::SceneDepth());
		return;
	}

	if (m_bFirstFrameAfterReset)
	{
		for (light* L : v_all_lights)//critical!!!
			L->m_moving_frames = 0;

		m_bFirstFrameAfterReset = false;
		return;
	}

	const SvpOpticFrame optic_frame(Device.true_pip_on && scope_svp_enabled != 0);

	// Late in precache, after most of the level's allocations. No weapon or ADS required.
	if (TargetMain && Target == TargetMain && !Device.true_pip_on)
	{
		if (svpWarmPending && TargetSVP)
			CheckWarmSVP();
		if (Device.dwPrecacheFrame && Device.dwPrecacheFrame <= 5 && load_screen_renderer.b_registered &&
			Device.true_pip_supported && scope_svp_enabled && !TargetSVP)
		{
			static u32 lastAttempt = 0;
			if (!lastAttempt || Device.dwFrame - lastAttempt > Device.dwPrecacheTotal)
			{
				lastAttempt = Device.dwFrame;
				EnsureTargetSVP(true);
			}
		}
	}

	// pip svp render-stats frame boundary, self-gates to nothing when r__svp_stats is 0
	svp_stats::frame_begin();
	svp_stats::section_begin(svp_stats::SEC_FRAME);

	if ((Device.dwFrame % (u32)ps_r__tex_evict_interval) == 0)
		dxRenderDeviceRender::Instance().Resources->EvictStalledTextures();

	//.	VERIFY					(g_pGameLevel && g_pGameLevel->pHUD);

	dlss::BeginScene();
	// Configure
	RImplementation.o.distortion = FALSE; // disable distorion
	Fcolor sun_color = ((light*)Lights.sun_adapted._get())->color;
	BOOL bSUN = ps_r2_ls_flags.test(R2FLAG_SUN) && (u_diffuse2s(sun_color.r, sun_color.g, sun_color.b)>EPS) && !Core.ParamsData.test(ECoreParams::r4_dev);
	if (o.sunstatic) bSUN = FALSE;
	// Msg						("sstatic: %s, sun: %s",o.sunstatic?;"true":"false", bSUN?"true":"false");

	// HOM
	ViewBase.CreateFromCamera(Device.mFullTransform);
    HOM.MT_RENDER();

	//******* Main calc - DEFERRER RENDERER
	phase = PHASE_NORMAL;
	/*if (RImplementation.o.ssfx_core) // SSS23: DEPRECATED
	{
		// HUD Masking rendering
		FLOAT ColorRGBA[4] = { 1.0f, 0.0f, 0.0f, 1.0f };
		HW.pContext->ClearRenderTargetView(Target->rt_ssfx_hud->pRT, ColorRGBA);

		Target->u_setrt(Target->rt_ssfx_hud, NULL, NULL, dlss::SceneDepth());
		r_dsgraph_render_hud(true);

		// Reset Depth
		HW.pContext->ClearDepthStencilView(dlss::SceneDepth(), D3D_CLEAR_DEPTH, 1.0f, 0);
	}*/

    Fmatrix capture_transform = Device.mFullTransform;
    GMBase.i_extra_view = Device.m_SecondViewport.electronic_sensor_active;
    if (GMBase.i_extra_view)
    {
        // Collect both views. Each pass still clips draws with its own projection.
        Fvector axis = Device.m_SecondViewport.eyepiece.m_W.k;
        axis.normalize_safe();
        float alignment = axis.dotproduct(Device.vCameraDirection);
        clamp(alignment, -1.f, 1.f);
        float fov, aspect, near_plane, far_plane;
        Device.mProject.decompose_projection(fov, aspect, near_plane, far_plane);
        const float main_half = atanf(sqrtf(1.f / _sqr(Device.mProject._11) + 1.f / _sqr(Device.mProject._22)));
        const float half = _min(deg2rad(89.f), _max(main_half, acosf(alignment) + deg2rad(50.f)));
        Fmatrix projection; projection.build_projection(half * 2.f, 1.f, near_plane, far_plane);
        capture_transform.mul(projection, Device.mView);
        ViewBase.CreateFromCamera(capture_transform);
    }
    GMBase.traverse(RImplementation.pLastSector, ViewBase, Device.vCameraPosition, capture_transform);
    GMBase.r_dsgraph_capture_static();
    GMBase.r_dsgraph_capture_dynamic();

	// pip reset the per-frame lens, it is re-derived each frame so an un-scoped frame leaves radius 0
	// the debug overlays hold the last radii while the svp stays active so a culled weapon keeps its lines
	{
		auto& vp = Device.m_SecondViewport;
		if (vp.eyepiece.radius > EPS)
		{
			vp.dbg_eyepiece_r = vp.eyepiece.radius;
			vp.dbg_objective_r = vp.objective.radius;
		}
		if (!(Device.true_pip_on && vp.IsScopeRenderActive()))
		{
			vp.dbg_eyepiece_r = 0.f;
			vp.dbg_objective_r = 0.f;
		}
		vp.electronic_sensor_visible = false;
		vp.eyepiece.radius = 0;
		vp.objective.radius = 0;
	}

	// pip a stale hook must never survive into this frame (it captures this + TargetSVP)
	Device.m_SecondViewport.dual_accum = nullptr;
	// pip double-pass, the captured graph renders once for the main viewport and, when a scope drives
	// the SVP, a second time into TargetSVP, true_pip off keeps the single stock main pass
	const auto requestedRoute = current_svp_route();
	bool svp = Device.true_pip_on && viewport.IsScopeRenderActive();
	static SvpDiscResolution discResolution;
	if (!svp)
		discResolution.Reset();
	// pip diag, an aimed weapon without an svp pass (y is nonzero even at hip, gate on x)
	{
		if (ps_r__svp_diag && Device.true_pip_on && !svp && g_pGamePersistent
			&& g_pGamePersistent->m_pGShaderConstants->hud_params.x > 0.05f)
		{
			static u32 s_ns_ms = 0;
			if (Device.dwTimeGlobal - s_ns_ms > 500)
			{
				s_ns_ms = Device.dwTimeGlobal;
				PipMsg("[SVP-STATE] zoomed hud without an svp pass, active=%d target=%d",
					(int)Device.m_SecondViewport.IsScopeRenderActive(), TargetSVP ? 1 : 0);
			}
		}
	}
	// pip [SVP-NVG] tuning diag, edge on generation change plus a slow heartbeat while active
	{
		extern Fvector4 ps_dev_param_7;
		extern Fvector4 ps_dev_param_8;
		extern int ps_r2_nightvision;
		static float s_nvg_gen = -1.f;
		static u32 s_nvg_ms = 0;
		const float genf = floorf(ps_dev_param_8.x);
		const bool edge = _abs(ps_dev_param_8.x - s_nvg_gen) > 0.001f;
		if (ps_r__svp_diag && (edge || (genf >= 1.f && Device.dwTimeGlobal - s_nvg_ms > 2000)))
		{
			s_nvg_gen = ps_dev_param_8.x;
			s_nvg_ms = Device.dwTimeGlobal;
			const float gain_off = floorf(ps_dev_param_8.w) / 10.f;
			PipMsg("[SVP-NVG] gen=%.0f tubes=%.1f gain_cur=%.2f gain_off=%.2f tm_scale=%.1f vig=%.2f r2nv=%d scoped=%d aim=%.2f p7=%.2f/%.2f/%.2f/%.2f",
				genf, (ps_dev_param_8.x - genf) * 10.f,
				floorf(ps_dev_param_8.y) / 10.f, gain_off, 10.f * gain_off,
				floorf(ps_dev_param_8.z) / 100.f, ps_r2_nightvision,
				(int)(Device.true_pip_on && Device.m_SecondViewport.IsScopeRenderActive()),
				g_pGamePersistent ? g_pGamePersistent->m_pGShaderConstants->hud_params.x : 0.f,
				ps_dev_param_7.x, ps_dev_param_7.y, ps_dev_param_7.z, ps_dev_param_7.w);
		}
	}
	if (svp && Target != TargetMain)
		TargetMain->SetActive();
	svp_stats::section_begin(svp_stats::SEC_MAIN_GBUFFER);
	renderGBuffer(!svp);
	svp_stats::section_end(svp_stats::SEC_MAIN_GBUFFER);
	bool newTarget = false;
	bool freshCamera = false;
	if (svp && viewport.eyepiece.radius > EPS && requestedRoute == current_svp_route())
	{
		viewport.svp_disc_applied = discResolution.Lock(requestedRoute, viewport.svp_optic_epoch,
			viewport.svp_disc_epoch, viewport.svp_disc_px);
		newTarget = EnsureTargetSVP();
		freshCamera = TargetSVP && svpCamera();
	}
	if (svp && !CanReplaySvp(freshCamera, requestedRoute, current_svp_route()))
	{
		discard_svp_replay(GMBase, Details);
		svp = false;
	}
	if (svp) RememberOpticalSVP();
    update_optic_budget(svp,svp && !texture_history::aiming);
	static SvpViewportHistory viewportHistory;
	if (viewportHistory.Advance(svp, Device.dwFrame, requestedRoute, viewport.svp_optic_epoch, newTarget))
		reset_svp_history(TargetSVP);
	if (svp)
	{
		// pip CPU-side cost probe for the SVP gbuffer, throttled log while r__svp_diag is on
		CTimer svp_t; svp_t.Start();
		const u32 calls0 = RCache.stat.calls;
		const u32 verts0 = RCache.stat.verts;
		TargetSVP->SetActive();
		svp_stats::section_begin(svp_stats::SEC_SVP_GBUFFER);
        texture_history::in_optic=true;
        renderGBuffer(true);
        texture_history::in_optic=false;
		svp_stats::section_end(svp_stats::SEC_SVP_GBUFFER);
		if (ps_r__svp_diag)
		{
			static u32 s_perf_ms = 0;
			if (Device.dwTimeGlobal - s_perf_ms > 1000)
			{
				s_perf_ms = Device.dwTimeGlobal;
				PipMsg("[SVP-PERF] gbuffer %.2fms calls %u verts %uk", svp_t.GetElapsed_sec() * 1000.f,
					RCache.stat.calls - calls0, (RCache.stat.verts - verts0) / 1000);
			}
		}
		// pip stencil the dead corners outside the eyepiece disc while the svp target is still bound,
		// so the lighting and combine passes below skip them
		if (ps_r__svp_corner_mask && !RImplementation.o.dx10_msaa && TargetSVP)
			TargetSVP->stamp_svp_corner_mask();
		TargetMain->SetActive(); // shadow generation + main accumulation run on the main target

		// pip install the dual-accumulate hook, each shadow unit builds its map once on the main atlas
		// then this re-accumulates it into the SVP with no second shadow render
		Device.m_SecondViewport.dual_accum = [this](const std::function<void()>& accum)
		{
			TargetSVP->SetActive();   // SVP gbuffer + accumulator (and, for now, the SVP shadow atlas)
			share_main_smaps();       // re-point the shadow atlas at the main maps the generation built
			Device.m_SecondViewport.force_svp_sss = (ps_r__svp_sss_sun != 0); // sun keeps the SSS contact term
			svp_stats::note_svp_blend();
			svp_stats::section_begin(svp_stats::SEC_SVP_LIGHTS);
			{ PIX_EVENT(SVP_ACCUM); accum(); } // SVP marginal lighting cost: accumulate this unit into the SVP (shared maps)
			svp_stats::section_end(svp_stats::SEC_SVP_LIGHTS);
			Device.m_SecondViewport.force_svp_sss = false;
			TargetMain->SetActive();  // restore for the next unit's generation on the main atlas
		};
	}

	// single shared lighting pass, when svp the render_sun_cascades/render_lights dual-accumulate via
	// the hook and the SVP is combined + captured before the main combine composites it into the lens
	renderSceneLighting(bSUN, svp);
	Device.m_SecondViewport.dual_accum = nullptr;

	// pip close the whole-frame window then draw the stats panel over the finished image
	svp_stats::section_end(svp_stats::SEC_FRAME);
	svp_stats::frame_end(svp);
	svp_stats::draw_overlay();
}

void CRender::renderGBuffer(bool clearGraph)
{
	// label the pass so the SVP (scope) gbuffer is distinguishable from the main one in a capture
	PIX_EVENT_F("RENDER_GBUFFER[%s]", Target == TargetMain ? "MAIN" : "SVP");
	Device.dwViewport++; // pip per-viewport cache counter
	phase = PHASE_NORMAL; // Scope static capture follows the main rain shadow pass.

	// pip cull the SVP geometry to the scope cone, the captured graph is main frustum so the SVP would
	// otherwise resubmit the whole world through a cone that sees a fraction
	const bool svp_pass = (Target == TargetSVP) && Device.true_pip_on;
    const float scope_ssa_scale = svp_pass && ps_r__svp_high_detail && Device.m_SecondViewport.eyepiece.radius > EPS
        ? clampr(_sqr(Device.matrices[1].mProject._22 / Device.matrices[0].mProject._22), 1.f, 64.f)
        : 1.f;
    CFrustum scope_frustum;
    std::unique_ptr<CDSGraphManager> scope_static;
    CDSGraphManager* static_graph = &GMBase;
    if (scope_ssa_scale > 1.f && RImplementation.pLastSector)
    {
        Fmatrix scope_transform;
        scope_transform.mul(Device.matrices[1].mProject, Device.matrices[1].mView);
        scope_frustum.CreateFromCamera(scope_transform);
        auto* sector = static_cast<CSector*>(detectSector(Device.vCameraPosition));
        scope_static.reset(new CDSGraphManager(CDSGraphManager::VQ_SSA, STYPE_RENDERABLE,
            {true, false, true, true, false, false, false}));
        scope_static->i_extra_view = true;
        scope_static->i_static_ssa_scale = scope_ssa_scale;
        scope_static->traverse(sector ? sector : RImplementation.pLastSector, scope_frustum,
            Device.vCameraPosition, scope_transform);
        scope_static->r_dsgraph_capture_static();
        static_graph = scope_static.get();
    }
	const bool svp_cull = svp_pass && ps_r__svp_cull;
	const bool svp_cull_grass = svp_pass && ps_r__svp_cull_grass && !ps_r__svp_skip_grass;
	if (svp_cull || svp_cull_grass)
	{
		Fmatrix svp_full;
		svp_full.mul(Device.matrices[1].mProject, Device.matrices[1].mView);
		CDSGraphManager::svp_cull_begin(svp_full, svp_cull);
	}
	// pip SVP coverage = (mag * svp_side / main_height)^2, capped at 1: the fraction of the main view's
	// pixel area an object covers in the scope. feeds the LOD scale and the small-object cull threshold
	if (svp_pass && static_graph == &GMBase && (ps_r__svp_lod > 0.f || ps_r__svp_cull_ssa > 0.f))
	{
		extern float g_pip_scope_magnification;
		const float mh = (float)Device.dwHeight;
		const float svp_eff = sqrtf((float)TargetSVP->Width * (float)TargetSVP->Height); // geometric-mean side (== Width when square)
		float cov = (mh > 1.f) ? (g_pip_scope_magnification * svp_eff / mh) : 1.f;
		cov *= cov;
		if (cov > 1.f) cov = 1.f;
		if (ps_r__svp_lod > 0.f)
			CDSGraphManager::svp_set_lod_scale(1.f + (cov - 1.f) * ps_r__svp_lod);
		if (ps_r__svp_cull_ssa > 0.f)
			CDSGraphManager::svp_set_ssa_cull(ps_r__svp_cull_ssa, cov);
	}

	Target->phase_scene_prepare(); // clears + binds this viewport's gbuffer and depth

    if (RImplementation.o.ssfx_motionvectors)
    {
        Target->u_setrt(RenderScreenWidth(), RenderScreenHeight(), 0, 0, Target->rt_ssfx_motion_vectors->pRT, 0);

        FLOAT ColorRGBA[4] = { 0.0f, 0.0f, 0.0f, 0.0f };
        HW.pContext->ClearRenderTargetView(Target->rt_ssfx_motion_vectors->pRT, ColorRGBA);

        RCache.set_Stencil(FALSE);
        g_pGamePersistent->Environment().RenderSky(true);

        RCache.Index.Flush();
        RCache.Vertex.Flush();

        RCache.set_xform_world(Fidentity);
    }

	if (ps_r2_ls_flags.test(R2FLAG_TERRAIN_PREPASS))
	{
		Target->u_setrt(RenderScreenWidth(), RenderScreenHeight(), NULL, NULL, NULL, !RImplementation.o.dx10_msaa ? dlss::SceneDepth() : Target->rt_MSAADepth->pZRT);
	}

	//******* Main render :: PART-0	-- first
	{
		PIX_EVENT_C(DEFER_PART0_SPLIT, dx10_marker_gbuffer);
		// level, SPLIT
		Target->phase_scene_begin();
		static_graph->r_dsgraph_render_static(0, clearGraph);
		GMBase.r_dsgraph_render_dynamic(0, clearGraph);
		Target->disable_aniso();
	}

	//  Redotix99: for 3D Shader Based Scopes
	// legacy fallback, main view only, skip under true PiP where the fakescope consumer is excluded
	if (scope_3D_fake_enabled && Target == TargetMain
		&& !(Device.true_pip_on && Device.m_SecondViewport.IsScopeRenderActive()))
	{
		ID3D11Resource* zbuffer_res;
		dlss::SceneDepth()->GetResource(&zbuffer_res);
		HW.pContext->CopyResource(RImplementation.Target->rt_tempzb->pSurface, zbuffer_res);
		zbuffer_res->Release();
	}

	if (RImplementation.o.dx10_msaa)
		RCache.set_ZB(RImplementation.Target->rt_MSAADepth->pZRT);

	if (Target == TargetMain) // pip lights captured once on main, the SVP reuses them
	{
		PIX_EVENT(DEFER_TEST_LIGHT_VIS);
		//******* Occlusion testing of volume-limited light-sources
		Target->phase_occq();
		LP_normal.clear();
		LP_pending.clear();
		GMBase.r_dsgraph_capture_lights();
		if (ps_r__svp_stats)
		{
			const u32 lp_total = (u32)(LP_normal.v_point.size() + LP_normal.v_spot.size() + LP_normal.v_shadowed.size()
				+ LP_pending.v_point.size() + LP_pending.v_spot.size() + LP_pending.v_shadowed.size());
			const u32 lp_shadowed = (u32)(LP_normal.v_shadowed.size() + LP_pending.v_shadowed.size());
			svp_stats::note_main_lights(lp_total, lp_shadowed);
		}
	}

	//******* Main render :: PART-1 (second)
	{
		PIX_EVENT_C(DEFER_PART1_SPLIT, dx10_marker_gbuffer);
		// level
		Target->phase_scene_begin();
		// pip r__svp_skip_grass drops the near-grass field on the scope pass (mostly off a zoomed cone)
		if (Details && !(svp_pass && ps_r__svp_skip_grass))
		{
			// keep the grass visible set on the main drain when the SVP pass draws it second
			extern bool g_svp_defer_detail_clear;
			g_svp_defer_detail_clear = (!svp_pass && !clearGraph && !ps_r__svp_skip_grass);
			if (svp_pass)
			{
				Fmatrix scope_transform;
				scope_transform.mul(Device.matrices[1].mProject, Device.matrices[1].mView);
				Details->svp_Begin(scope_transform);
			}
			Details->Render(static_graph != &GMBase ? &scope_frustum : nullptr, scope_ssa_scale);
			if (svp_pass)
				Details->svp_End();
			g_svp_defer_detail_clear = false;
		}
        if (o.ssfx_core)
            HW.pContext->CopyResource(Target->rt_Accumulator->pSurface, Target->rt_Position->pSurface);
		if (Target == TargetMain) // pip weapon HUD only in the main view, not the scope image
		{
			GMBase.r_dsgraph_capture_hud();
            gra_probe_update(!GMBase.RGraph.mapScopeHUDSorted.empty());
			if (dlss::Configured()) GMBase.r_dsgraph_extract_native_ui();
			if (dlss::Active()) GMBase.r_dsgraph_extract_native_lasers();
			// pip snapshot HUD geometry centers before render_hud clears the lists, so the geomscan (in
			// deriveScopeLens, after the clear) can auto-derive the objective distance against the optical axis
			// pip latch the hud poses this draw uses, logic rewrites the matrices mid render and the
			// scope draws later in the frame must match the housing
			if (Device.true_pip_on)
				GMBase.svp_latch_hud_poses();
			if (scope_svp_enabled || scope_debug >= 2)
				svp_snapshot_hud_geom();
			// keep the weapon list when an SVP pass follows, the scope image drains it second
			GMBase.r_dsgraph_render_hud(clearGraph);

			// pip derive the scope lens then build the SVP camera (matrices[1]) while a PiP scope
			// is aimed, zoom-0 tube sights have no zoom fov so ADS + a captured lens also qualifies
			if (scope_svp_enabled && g_pGamePersistent &&
				(Device.true_pip_on || g_pGamePersistent->m_pGShaderConstants->hud_params.y > 0.005f
					|| (g_pGamePersistent->m_pGShaderConstants->hud_params.x > 0.05f
						&& !GMBase.RGraph.mapScopeHUDSorted.empty())))
			{
				deriveScopeLens();

			}
			// pip [3DB] for aimed sights without a captured lens, reflex and irons keep 3d
			// ballistics so the sight independent markers draw, the pip overlay owns the rest
			{
				extern int ps_r__3db_debug;
				extern void ballistics_debug_overlay();
				if (ps_r__3db_debug > 0 && scope_svp_enabled && g_pGamePersistent
					&& g_pGamePersistent->m_pGShaderConstants->hud_params.x > 0.05f
					&& !(Device.m_SecondViewport.eyepiece.radius > EPS && TargetSVP))
					ballistics_debug_overlay();
			}
		}
		else if (svp_pass) // pip the weapon renders through the scope at low mag, one unit inside and out
		{
			extern float g_pip_scope_magnification;
			auto& vp = Device.m_SecondViewport;
			// the weapon drains through the same entrance-pupil camera as the world, the near
			// plane hides everything behind the front lens
			if (scope_svp_enabled >= 2 && vp.eyepiece.radius > EPS && !thermal_display_under_nvg())
			{
				RCache.set_xform_view(Device.matrices[1].mView);
				RCache.set_xform_project(Device.matrices[1].mProject);
				GMBase.r_dsgraph_render_hud_svp();
			}
			else
				GMBase.RGraph.mapHUD.clear(); // consume the deferred main-pass clear
		}
		static_graph->r_dsgraph_render_lods(true, clearGraph);
        if (static_graph != &GMBase)
        {
            GMBase.RGraph.clear_graph<false>(GMBase.RGraph.mapStaticPasses, 0);
            GMBase.RGraph.mapLOD.clear();
        }
		Target->phase_scene_end();
	}

	if (svp_cull || svp_cull_grass)
		CDSGraphManager::svp_cull_end(); // pip end SVP cull, the shared shadow/light passes below are unaffected
	if (svp_pass)
	{
		CDSGraphManager::svp_set_lod_scale(1.f); // pip restore full LOD + no cull before the shared light passes
		CDSGraphManager::svp_set_ssa_cull(0.f, 1.f);
	}

	// Wall marks
	if (Wallmarks)
	{
		PIX_EVENT(DEFER_WALLMARKS);
		Target->phase_wallmarks();

		Wallmarks->Render(); // wallmarks has priority as normal geometry
	}

	// full screen pass to mark msaa-edge pixels in highest stencil bit
	if (RImplementation.o.dx10_msaa)
	{
		PIX_EVENT(MARK_MSAA_EDGES);
		Target->mark_msaa_edges();
	}

    if (RImplementation.o.ssfx_core)
    {
        Target->phase_ssfx_special_pos();

        if (RImplementation.o.ssfx_terrain && Target == TargetMain && UpdateSSFXTerrain_Textures && Target->s_ssfx_terrain)
        {
            UpdateSSFXTerrain_Textures = false;
            Target->phase_ssfx_build_terrain();
        }
    }

	//	TODO: DX10: Implement DX10 rain.
	if (ps_r2_ls_flags.test(R3FLAG_DYN_WET_SURF))
	{
		PIX_EVENT(DEFER_RAIN);
		render_rain();
	}

	{
		// Save previus and current matrices
		{
			static Fmatrix mm_saved_viewproj;

			if (!Device.m_SecondViewport.IsSVPFrame())
			{
				Target->Matrix_previous.mul(mm_saved_viewproj, Device.mInvView);
				Target->Matrix_current.set(Device.mProject);
				mm_saved_viewproj.set(Device.mFullTransform);
                Fmatrix prev_inv;
                prev_inv.invert(Device.dwFrame > 1 ? Device.matrices_previous[0].mView : Device.mView);
                Target->Matrix_Prev_to_Cur.mul_43(Device.mView, prev_inv);
			}
			else if (svp_pass)
			{
				// pip the scope water SSR and SSDO reproject against these, the setter blocks are main only so
				// the SVP would accumulate against stale matrices, build them from the per viewport matrices
				Fmatrix svp_prev_full, svp_inv_view, svp_prev_inv_view;
				svp_prev_full.mul(Device.matrices_previous[1].mProject, Device.matrices_previous[1].mView);
				svp_inv_view.invert(Device.matrices[1].mView);
				Target->Matrix_previous.mul(svp_prev_full, svp_inv_view);
				Target->Matrix_current.set(Device.matrices[1].mProject);
				svp_prev_inv_view.invert(Device.matrices_previous[1].mView);
				Target->Position_previous.set(svp_prev_inv_view.c);
                Target->Matrix_Prev_to_Cur.mul_43(Device.matrices[1].mView, svp_prev_inv_view);
			}
		}

		// pip the SVP skips its own SSS pass, r__svp_sss_sun computes it so the scope sun keeps the contact term
		if (RImplementation.o.ssfx_sss && (!Device.m_SecondViewport.IsSVPFrame() || (svp_pass && ps_r__svp_sss_sun)))
		{
			static bool sss_rendered, sss_extended_rendered;

			// SSS Shadows
			if (ps_ssfx_sss_quality.z > 0)
			{
				Target->phase_ssfx_sss();
				sss_rendered = true;
			}
			else
			{
				if (sss_rendered) // Clear buffer
				{
					sss_rendered = false;
					FLOAT ColorRGBA[4] = { 1,1,1,1 };
					HW.pContext->ClearRenderTargetView(Target->rt_ssfx_sss->pRT, ColorRGBA);
				}
			}

			if (ps_ssfx_sss_quality.w > 0)
			{
				// Extra lights
				Target->phase_ssfx_sss_ext(RImplementation.LP_normal);
				sss_extended_rendered = true;
			}
			else
			{
				if (sss_extended_rendered) // Clear buffer
				{
					sss_extended_rendered = false;
					FLOAT ColorRGBA[4] = { 1,1,1,1 };
					HW.pContext->ClearRenderTargetView(Target->rt_ssfx_sss_tmp->pRT, ColorRGBA);
				}
			}
		}
	}
}

// pip re-point the shadow-atlas textures at the main maps so the SVP accumulation reads the shared
// shadow maps with no second shadow render (SetActive(SVP) had pointed them at the SVP's empty atlas)
void CRender::share_main_smaps()
{
	for (auto& r : TargetMain->RenderTargetRemaps)
		if (r.target == TargetMain->rt_smap_depth ||
			(TargetMain->rt_smap_depth_minmax && r.target == TargetMain->rt_smap_depth_minmax))
			r.Apply();
	RCache.Invalidate();
}

void CRender::renderSceneLighting(BOOL bSUN, bool svp)
{
	// Directional light - fucking sun, cascades build their shadow map once on the main atlas and the
	// accumulate is replayed into the SVP by the dual_accum hook (inside render_sun_cascade + below)
	if (bSUN) //bSUN && Device.dwFrame & 1 --Delayed sun update. Worth to check it in future
	{
		PIX_EVENT_C(DEFER_SUN, dx10_marker_lights);
		svp_stats::note_sun();
		svp_stats::section_begin(svp_stats::SEC_MAIN_LIGHTS);
		RImplementation.stats.l_visible ++;
		render_sun_cascades();
		auto sun_blend = [this] { Target->increment_light_marker(); Target->accum_direct_blend(); };
		sun_blend();
		if (Device.m_SecondViewport.dual_accum)
			Device.m_SecondViewport.dual_accum(sun_blend);
		svp_stats::section_end(svp_stats::SEC_MAIN_LIGHTS);
	}

	phase = PHASE_NORMAL;

	// pip gated self-illum replay into the SVP before the main drain touches the shared list
	if (svp && ps_r__svp_emissive)
	{
		PIX_EVENT(SVP_SELF_ILLUM);
		svp_stats::section_begin(svp_stats::SEC_SVP_EMISSIVE);
		TargetSVP->SetActive();
		TargetSVP->phase_accumulator();
		RCache.set_xform_project(Device.mProject);
		RCache.set_xform_view(Device.mView);
		if (!RImplementation.o.dx10_msaa)
			RCache.set_Stencil(TRUE, D3DCMP_ALWAYS, 0x01, 0xff, 0xff, D3DSTENCILOP_KEEP, D3DSTENCILOP_REPLACE,
			                   D3DSTENCILOP_KEEP);
		else
			RCache.set_Stencil(TRUE, D3DCMP_ALWAYS, 0x01, 0xff, 0x7f, D3DSTENCILOP_KEEP, D3DSTENCILOP_REPLACE,
			                   D3DSTENCILOP_KEEP);
		RCache.set_CullMode(CULL_CCW);
		RCache.set_ColorWriteEnable();
		// the shared list is main frustum wide, reject static items outside the scope cone
		if (ps_r__svp_cull)
		{
			Fmatrix svp_full;
			svp_full.mul(Device.matrices[1].mProject, Device.matrices[1].mView);
			CDSGraphManager::svp_cull_begin(svp_full, true);
		}
		GMBase.r_dsgraph_render_emissive(false, false, !thermal_display_under_nvg());
		// the cone must not leak into the main emissive drain below
		CDSGraphManager::svp_cull_end();
		TargetMain->SetActive();
		svp_stats::section_end(svp_stats::SEC_SVP_EMISSIVE);
	}

	// emissive runs on the main viewport only (active here), the SVP skips self-illum (minor) so it does
	// not re-render + clear the shared GMBase emissive list that the main pass still needs
	{
		PIX_EVENT_C(DEFER_SELF_ILLUM, dx10_marker_lights);
		Target->phase_accumulator();
		// Render emissive geometry, stencil - write 0x0 at pixel pos
		RCache.set_xform_project(Device.mProject);
		RCache.set_xform_view(Device.mView);
		// Stencil - write 0x1 at pixel pos -
		if (!RImplementation.o.dx10_msaa)
			RCache.set_Stencil(TRUE, D3DCMP_ALWAYS, 0x01, 0xff, 0xff, D3DSTENCILOP_KEEP, D3DSTENCILOP_REPLACE,
			                   D3DSTENCILOP_KEEP);
		else
			RCache.set_Stencil(TRUE, D3DCMP_ALWAYS, 0x01, 0xff, 0x7f, D3DSTENCILOP_KEEP, D3DSTENCILOP_REPLACE,
			                   D3DSTENCILOP_KEEP);
		//RCache.set_Stencil				(TRUE,D3DCMP_ALWAYS,0x00,0xff,0xff,D3DSTENCILOP_KEEP,D3DSTENCILOP_REPLACE,D3DSTENCILOP_KEEP);
		RCache.set_CullMode(CULL_CCW);
		RCache.set_ColorWriteEnable();
		// Emissive overlays are depth-tested against the jittered scene depth: they need the same raster offset.
		gra_temporal::SetSceneGeometry(true);
		GMBase.r_dsgraph_render_emissive(RImplementation.o.ssfx_bloom ? false : true);
		gra_temporal::SetSceneGeometry(false);
	}

	if (RImplementation.o.ssfx_bloom)
	{
		// Render Emissive on `rt_ssfx_bloom_emissive`
		FLOAT ColorRGBA[4] = { 0,0,0,0 };
		HW.pContext->ClearRenderTargetView(Target->rt_ssfx_bloom_emissive->pRT, ColorRGBA);
		Target->u_setrt(Target->rt_ssfx_bloom_emissive, NULL, NULL, !RImplementation.o.dx10_msaa ? dlss::SceneDepth() : Target->rt_MSAADepth->pZRT);
		// Keep regular HUD geometry out of the emissive target. It is already
		// present in the scene texture sampled by the bloom build pass; drawing it
		// here again treats every strict-sorted HUD surface as an emissive source.
		gra_temporal::SetSceneGeometry(true);
		GMBase.r_dsgraph_render_emissive(true, false);
		gra_temporal::SetSceneGeometry(false);
	}

	// Lighting, shadow maps build once on the main atlas, render_lights accumulates per viewport
	// (it replays the accumulate into the SVP via dual_accum, sharing the maps), non dependant on OCCQ
	svp_stats::section_begin(svp_stats::SEC_MAIN_LIGHTS); // svp mirror nests here through the hook
	{
		PIX_EVENT_C(DEFER_LIGHT_NO_OCCQ, dx10_marker_lights);
		Target->phase_accumulator();
		render_lights(LP_normal);
	}

	// Lighting, dependant on OCCQ
	{
		PIX_EVENT_C(DEFER_LIGHT_OCCQ, dx10_marker_lights);
		render_lights(LP_pending);
	}
	svp_stats::section_end(svp_stats::SEC_MAIN_LIGHTS);

	// pip volumetric blur + combine per viewport, the SVP is combined and captured first so the main
	// combine can composite the ready SVP image into the lens
	if (svp)
	{
        texture_history::in_optic=true;
		svp_stats::section_begin(svp_stats::SEC_SVP_COMBINE);
		const auto optic = ReadSvpOptics();
		const bool replayLasers = (CRenderTarget::CanUseNativeOpticalOverlay() ||
			CRenderTarget::CanReplayOpticalLasersUnderNvg()) &&
			!optic.HasElectronicImage() && !optic.IsScreen() && !GMBase.RGraph.mapScopeHUDSorted.empty();
		TargetSVP->SetActive();
		if (RImplementation.o.ssfx_volumetric)
			Target->phase_ssfx_volumetric_blur();
		phase = PHASE_NORMAL;
		{
			PIX_EVENT(COMBINE_SVP);
			Target->phase_combine();
		}

		TargetSVP->phase_svp_capture(replayLasers);
        texture_history::in_optic=false;
		auto& view = Device.m_SecondViewport;
		view.svp_image_ready = true;
		if (view.svp_sight_frame == Device.dwFrame && !view.electronic_sensor_active)
			PublishSvpShotSight({view.svp_sight_pos, view.svp_sight_dir, view.svp_sight_frame,
				view.svp_sight_session, view.svp_sight_revision, view.svp_sight_weapon});

		// pip a hybrid magnifier draws the holo dot as a collimated proxy into the captured svp image
		// so it magnifies and tracks, success gates the 1x main-view overlay suppression
		if (ps_r__svp_reflex_capture && ReadSvpOptics().CanCaptureReflex()
			&& !GMBase.RGraph.mapReflexHUDSorted.empty()
			&& !GMBase.RGraph.mapScopeHUDSorted.empty())
		{
			Device.m_SecondViewport.svp_reflex_proxy_ok = TargetSVP->draw_reflex_proxy();
		}

		TargetMain->SetActive();
		svp_stats::section_end(svp_stats::SEC_SVP_COMBINE);
	}

	{
		if (RImplementation.o.ssfx_volumetric)
			Target->phase_ssfx_volumetric_blur();
	}

	phase = PHASE_NORMAL;

	// Postprocess
	{
		PIX_EVENT_C(DEFER_LIGHT_COMBINE, dx10_marker_lights);
		svp_stats::section_begin(svp_stats::SEC_MAIN_COMBINE);
		Target->phase_combine();
		svp_stats::section_end(svp_stats::SEC_MAIN_COMBINE);
	}

	// pip r__scope_debug on-screen inspector overlay (gated + main-only inside the call)
	Target->phase_scope_debug();

	// detail-clear + HUD UI on the main viewport, the scope image has no separate HUD UI
	if (Details)
		Details->details_clear();

}
#include "../xrRender/CHudInitializer.h"

void CRender::render_forward()
{
	RImplementation.o.distortion = RImplementation.o.distortion_enabled; // enable distorion

	//******* Main render - second order geometry (the one, that doesn't support deffering)
	//.todo: should be done inside "combine" with estimation of of luminance, tone-mapping, etc.
	// combine order, main clears the shared priority-1 forward lists last (keeps smoke + blended fx)
	const bool fwd_clear = svp_clear_shared_list(true);
	if (!fwd_clear) { if (ps_r__svp_stats) ++svp_stats_fwd_keep; svp_ledger_fwd_keep = 1; } // overlay + ledger proof a forward-list keep fired
	{
		// level
		phase = PHASE_NORMAL;
		//	Igor: we don't want to render old lods on next frame.
		GMBase.r_dsgraph_render_static(1, fwd_clear); // normal level, secondary priority
		CParticlesAsync::Wait();
		GMBase.r_dsgraph_render_dynamic(1, fwd_clear);
		GMBase.fade_render(); // faded-portals
		GMBase.r_dsgraph_render_sorted(false); // strict-sorted geoms
		g_pGamePersistent->Environment().RenderLast(); // rain/thunder-bolts

		// The sensor image does not include shared first-person attachments.
		const bool thermal_sensor = Device.m_SecondViewport.m_render_pass_is_svp && thermal_display_under_nvg();
		if (g_hud && !thermal_sensor)
		{
			PROF_EVENT("render_hud");
			if (!GMBase.RGraph.hasNativeHudAttachments && g_hud->RenderActiveItemUIQuery())
				GMBase.r_dsgraph_render_hud_ui();
			if (g_hud->RenderCamAttachedUIQuery())
				GMBase.r_dsgraph_render_cam_ui();
		}

		if (!thermal_sensor)
			GMBase.r_dsgraph_render_sorted_hud();
	}

	RImplementation.o.distortion = FALSE; // disable distorion
}

// Redotix99: for 3D Shader Based Scopes
void CRender::render_Reticle()
{
	VERIFY(0 == GMBase.RGraph.mapHUDSorted.Distort.size() + GMBase.RGraph.mapStaticSorted.Distort.size() + GMBase.RGraph.mapDynamicSorted.Distort.size());
	RImplementation.o.distortion = RImplementation.o.distortion_enabled;

	GMBase.r_dsgraph_render_ScopeSorted();

	RImplementation.o.distortion = FALSE;
}

void CRender::RenderToTarget(RRT target)
{
	ref_rt* RT = nullptr;

	switch (target)
	{
	case rtPDA:
		RT = &Target->rt_ui_pda;
		break;
	case rtSVP:
		RT = &Target->rt_secondVP;
		break;
	default:
		Debug.fatal(DEBUG_INFO, "None or wrong Target specified: %i", target);
		break;
	}

	ID3DTexture2D* pBuffer = nullptr;
	HW.m_pSwapChain->GetBuffer(0, __uuidof(ID3D11Texture2D), (LPVOID*)&pBuffer);
	HW.pContext->CopyResource((*RT)->pSurface, pBuffer);
	pBuffer->Release();
}
