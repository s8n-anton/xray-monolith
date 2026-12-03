#include "stdafx.h"
#include "RenderDimensions.h"
#if defined(USE_DX11) && RENDER == R_R4
#include "FVisual.h"
#endif
#include "../../xrEngine/environment.h"

#if defined(USE_DX11)
void CRenderTarget::phase_nightvision(bool match_dlss_palette)
#else
void CRenderTarget::phase_nightvision()
#endif
{
	//Constants
	u32 Offset = 0;
	u32 C = color_rgba(0, 0, 0, 255);

	float d_Z = EPS_S;
	float d_W = 1.0f;
	float w = float(RenderScreenWidth());
	float h = float(RenderScreenHeight());

	Fvector2 p0, p1;
#if defined(USE_DX10) || defined(USE_DX11)	
	p0.set(0.0f, 0.0f);
	p1.set(1.0f, 1.0f);
#else
	p0.set(0.5f / w, 0.5f / h);
	p1.set((w + 0.5f) / w, (h + 0.5f) / h);
#endif
	
	//////////////////////////////////////////////////////////////////////////
	//Set MSAA/NonMSAA rendertarget
#if defined(USE_DX10) || defined(USE_DX11)
#if defined(USE_DX11)
    ref_rt& dest_rt = PostprocessColor();
#if RENDER == R_R4
    // Bind the output before the backend binds the scene SRV.
    RCache.Invalidate();
    HW.pContext->OMSetRenderTargets(1, &dest_rt->pRT, nullptr);
#endif
#else
	ref_rt& dest_rt = RImplementation.o.dx10_msaa ? rt_Generic : rt_Color;
#endif
	u_setrt(dest_rt, nullptr, nullptr, nullptr);
#else
	u_setrt(rt_Generic_0, nullptr, nullptr, nullptr);
#endif		

	RCache.set_CullMode(CULL_NONE);
	RCache.set_Stencil(FALSE);

	//Fill vertex buffer
	FVF::TL* pv = (FVF::TL*)RCache.Vertex.Lock(4, g_combine->vb_stride, Offset);
	pv->set(0, float(h), d_Z, d_W, C, p0.x, p1.y); pv++;
	pv->set(0, 0, d_Z, d_W, C, p0.x, p0.y); pv++;
	pv->set(float(w), float(h), d_Z, d_W, C, p1.x, p1.y); pv++;
	pv->set(float(w), 0, d_Z, d_W, C, p1.x, p0.y); pv++;
	RCache.Vertex.Unlock(4, g_combine->vb_stride);

	//Set pass
	RCache.set_Element(s_nightvision->E[ps_r2_nightvision]);
#if defined(USE_DX11)
	RCache.set_c("gra_nvg_dlss_palette", match_dlss_palette ? 1.f : 0.f);
	RCache.set_c("gra_nvg_has_laser_buffer", rt_gra_nvg_laser ? 1.f : 0.f);
	RCache.set_c("gra_nvg_has_scope_mark", nvg_scope_mark_ready ? 1.f : 0.f);
#if RENDER == R_R4
	RCache.set_c("gra_thermal_ready", thermal_overlay_ready ? 1.f : 0.f);
#endif
#endif

	//Set geometry
	RCache.set_Geometry(g_combine);
	RCache.Render(D3DPT_TRIANGLELIST, Offset, 0, 4, 0, 2);
	
#if defined(USE_DX10) || defined(USE_DX11)
#if defined(USE_DX11)
    HW.pContext->CopyResource(PostprocessSource()->pSurface, dest_rt->pSurface);
#else
	HW.pContext->CopyResource(rt_Generic_0->pTexture->surface_get(), dest_rt->pTexture->surface_get());
#endif
#endif
};


//crookr
void CRenderTarget::phase_fakescope()
{
	//Constants
	u32 Offset = 0;
	u32 C = color_rgba(0, 0, 0, 255);

	float d_Z = EPS_S;
	float d_W = 1.0f;
	float w = float(RenderScreenWidth());
	float h = float(RenderScreenHeight());

	Fvector2 p0, p1;
#if defined(USE_DX10) || defined(USE_DX11)	
	p0.set(0.0f, 0.0f);
	p1.set(1.0f, 1.0f);
#else
	p0.set(0.5f / w, 0.5f / h);
	p1.set((w + 0.5f) / w, (h + 0.5f) / h);
#endif

	//////////////////////////////////////////////////////////////////////////
	//Set MSAA/NonMSAA rendertarget
#if defined(USE_DX10) || defined(USE_DX11)
#if defined(USE_DX11)
    ref_rt& dest_rt = PostprocessColor();
#else
	ref_rt& dest_rt = RImplementation.o.dx10_msaa ? rt_Generic : rt_Color;
#endif
	u_setrt(dest_rt, nullptr, nullptr, nullptr);

	RCache.set_CullMode(CULL_NONE);
	RCache.set_Stencil(FALSE);

	//Fill vertex buffer
	FVF::TL* pv = (FVF::TL*)RCache.Vertex.Lock(4, g_combine->vb_stride, Offset);
	pv->set(0, float(h), d_Z, d_W, C, p0.x, p1.y); pv++;
	pv->set(0, 0, d_Z, d_W, C, p0.x, p0.y); pv++;
	pv->set(float(w), float(h), d_Z, d_W, C, p1.x, p1.y); pv++;
	pv->set(float(w), 0, d_Z, d_W, C, p1.x, p0.y); pv++;
	RCache.Vertex.Unlock(4, g_combine->vb_stride);

	//Set pass
	RCache.set_Element(s_fakescope->E[ps_r2_nightvision]);

	//Set geometry
	RCache.set_Geometry(g_combine);
	RCache.Render(D3DPT_TRIANGLELIST, Offset, 0, 4, 0, 2);

#if defined(USE_DX11)
    HW.pContext->CopyResource(PostprocessSource()->pSurface, dest_rt->pSurface);
#else
	HW.pContext->CopyResource(rt_Generic_0->pTexture->surface_get(), dest_rt->pTexture->surface_get());
#endif
#else
	//Main pass (we avoid write-read from the same buffer)
	u_setrt(rt_Generic_PingPong, nullptr, nullptr, nullptr);

	RCache.set_CullMode(CULL_NONE);
	RCache.set_Stencil(FALSE);

	//Fill vertex buffer
	FVF::TL* pv = (FVF::TL*)RCache.Vertex.Lock(4, g_combine->vb_stride, Offset);
	pv->set(0, float(h), d_Z, d_W, C, p0.x, p1.y); pv++;
	pv->set(0, 0, d_Z, d_W, C, p0.x, p0.y); pv++;
	pv->set(float(w), float(h), d_Z, d_W, C, p1.x, p1.y); pv++;
	pv->set(float(w), 0, d_Z, d_W, C, p1.x, p0.y); pv++;
	RCache.Vertex.Unlock(4, g_combine->vb_stride);

	//Set pass
	RCache.set_Element(s_fakescope->E[0]);

	//Set geometry
	RCache.set_Geometry(g_combine);
	RCache.Render(D3DPT_TRIANGLELIST, Offset, 0, 4, 0, 2);

	//Draw to rt_Generic_0
	u_setrt(rt_Generic_0, nullptr, nullptr, nullptr);

	RCache.set_CullMode(CULL_NONE);
	RCache.set_Stencil(FALSE);

	//Fill vertex buffer
	pv = (FVF::TL*)RCache.Vertex.Lock(4, g_combine->vb_stride, Offset);
	pv->set(0, float(h), d_Z, d_W, C, p0.x, p1.y); pv++;
	pv->set(0, 0, d_Z, d_W, C, p0.x, p0.y); pv++;
	pv->set(float(w), float(h), d_Z, d_W, C, p1.x, p1.y); pv++;
	pv->set(float(w), 0, d_Z, d_W, C, p1.x, p0.y); pv++;
	RCache.Vertex.Unlock(4, g_combine->vb_stride);

	//Set pass
	RCache.set_Element(s_fakescope->E[1]);

	//Set geometry
	RCache.set_Geometry(g_combine);
	RCache.Render(D3DPT_TRIANGLELIST, Offset, 0, 4, 0, 2);
#endif
};

//--DSR-- HeatVision_start
void CRenderTarget::phase_heatvision()
{
	//Constants
	u32 Offset = 0;
	u32 C = color_rgba(0, 0, 0, 255);

	float d_Z = EPS_S;
	float d_W = 1.0f;
	float w = float(RenderScreenWidth());
	float h = float(RenderScreenHeight());

	Fvector2 p0, p1;
#if defined(USE_DX10) || defined(USE_DX11)	
	p0.set(0.0f, 0.0f);
	p1.set(1.0f, 1.0f);
#else
	p0.set(0.5f / w, 0.5f / h);
	p1.set((w + 0.5f) / w, (h + 0.5f) / h);
#endif

	//////////////////////////////////////////////////////////////////////////
	//Set MSAA/NonMSAA rendertarget
#if defined(USE_DX10) || defined(USE_DX11)
#if defined(USE_DX11)
    ref_rt& dest_rt = PostprocessColor();
#else
	ref_rt& dest_rt = RImplementation.o.dx10_msaa ? rt_Generic : rt_Color;
#endif
	u_setrt(dest_rt, nullptr, nullptr, nullptr);
#if defined(USE_DX11) && RENDER == R_R4
	// Release the source scene from the output merger before applying SRVs.
	if (dlss::Configured())
		HW.pContext->OMSetRenderTargets(1, &dest_rt->pRT, nullptr);
#endif
#else
	u_setrt(rt_Generic_0, nullptr, nullptr, nullptr);
#endif		

	RCache.set_CullMode(CULL_NONE);
	RCache.set_Stencil(FALSE);

	//Fill vertex buffer
	FVF::TL* pv = (FVF::TL*)RCache.Vertex.Lock(4, g_combine->vb_stride, Offset);
	pv->set(0, float(h), d_Z, d_W, C, p0.x, p1.y); pv++;
	pv->set(0, 0, d_Z, d_W, C, p0.x, p0.y); pv++;
	pv->set(float(w), float(h), d_Z, d_W, C, p1.x, p1.y); pv++;
	pv->set(float(w), 0, d_Z, d_W, C, p1.x, p0.y); pv++;
	RCache.Vertex.Unlock(4, g_combine->vb_stride);

	//Set pass
	RCache.set_Element(s_heatvision->E[ps_r2_heatvision]);

	//Set geometry
	RCache.set_Geometry(g_combine);
	RCache.Render(D3DPT_TRIANGLELIST, Offset, 0, 4, 0, 2);

#if defined(USE_DX10) || defined(USE_DX11)
#if defined(USE_DX11)
#if RENDER == R_R4
	auto& graph = RImplementation.GMBase.RGraph;
	if (this == RImplementation.TargetMain && s_heatvision->E[2] && s_heatvision->E[3]
		&& (!graph.mapScopeHUDSorted.empty() || !graph.mapHeatReflexLenses.empty()))
	{
		const Fmatrix previousTransform = Device.mFullTransform;
		Device.mFullTransform = Device.mFullTransformHud;
		RCache.set_xform_project(Device.mProjectHud);
		RImplementation.rmNear();

		const auto drawLenses = [&](const auto& lenses, ref_selement& element)
		{
			RCache.set_Element(element);
			RCache.set_CullMode(CULL_NONE);
			RCache.set_Stencil(FALSE);
			RCache.set_ColorWriteEnable();
			for (const auto& lens : lenses)
			{
				if (!lens.pVisual || !lens.pMatrix)
					continue;
				RCache.set_xform_world(*RImplementation.GMBase.svp_pose_of(lens.pMatrix));
				lens.pVisual->Render(0);
			}
		};

		// 3DSS can write custom DOF depth into the scope disc. Its glass
		// is already composited at this footprint, so use the same coverage.
		drawLenses(graph.mapScopeHUDSorted, s_heatvision->E[2]);
		if (!graph.mapHeatReflexLenses.empty())
		{
			auto* depth = RImplementation.o.dx10_msaa ? rt_MSAADepth->pZRT : HW.pBaseZB;
			u_setrt(dest_rt, nullptr, nullptr, depth);
			drawLenses(graph.mapHeatReflexLenses, s_heatvision->E[3]);
		}
		Device.mFullTransform = previousTransform;
		RCache.set_xform_project(Device.mProject);
		RImplementation.rmNormal();
	}
	if (this == RImplementation.TargetMain)
		graph.mapHeatReflexLenses.clear();
#endif
    HW.pContext->CopyResource(PostprocessSource()->pSurface, dest_rt->pSurface);
#else
	HW.pContext->CopyResource(rt_Generic_0->pTexture->surface_get(), dest_rt->pTexture->surface_get());
#endif
#endif
};
//--DSR-- HeatVision_start
