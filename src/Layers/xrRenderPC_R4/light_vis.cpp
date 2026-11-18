#include "StdAfx.h"
#include "../xrRender/RenderDimensions.h"
#include "../xrRender/light.h"
#include "../../xrEngine/cl_intersect.h"

const u32 delay_small_min = 1;
const u32 delay_small_max = 3;
const u32 delay_large_min = 10;
const u32 delay_large_max = 20;
const u32 cullfragments = 4;

#if defined(USE_DX11) && RENDER == R_R4
bool light::vis_query_current() const
{
    if (!vis.query_view_valid ||
        memcmp(&vis.query_world, &m_xform, sizeof(Fmatrix)) ||
        _abs(vis.query_parameters.x - Device.mProject._11) >= .001f ||
        _abs(vis.query_parameters.y - Device.mProject._22) >= .001f ||
        vis.query_parameters.z != float(RenderScreenWidth()) ||
        vis.query_parameters.w != float(RenderScreenHeight()) ||
        vis.query_svp != Device.m_SecondViewport.IsSVPFrame())
        return false;

    const float* old_view = &vis.query_view._11;
    const float* view = &Device.mView._11;
    for (int i = 0; i < 16; ++i)
        if (_abs(old_view[i] - view[i]) > (i >= 12 && i < 15 ? 1e-3f : 1e-4f))
            return false;
    return true;
}
#endif

void light::vis_prepare()
{
	if (int(indirect_photons) != ps_r2_GI_photons) gi_generate();

	//	. test is sheduled for future	= keep old result
	//	. test time comes :)
	//		. camera inside light volume	= visible,	shedule for 'small' interval
	//		. perform testing				= ???,		pending

	u32 frame = Device.dwFrame;
#if defined(USE_DX11) && RENDER == R_R4
    if (!vis.visible && !vis_query_current())
    {
        vis.visible = true;
        vis.frame2test = frame;
    }
#endif
	if (frame < vis.frame2test) return;

	float safe_area = VIEWPORT_NEAR;
	{
		float a0 = deg2rad(Device.fFOV * Device.fASPECT / 2.f);
		float a1 = deg2rad(Device.fFOV / 2.f);
		float x0 = VIEWPORT_NEAR / _cos(a0);
		float x1 = VIEWPORT_NEAR / _cos(a1);
		float c = _sqrt(x0 * x0 + x1 * x1);
		safe_area = _max(_max(VIEWPORT_NEAR, _max(x0, x1)), c);
	}

	//Msg	("sc[%f,%f,%f]/c[%f,%f,%f] - sr[%f]/r[%f]",VPUSH(spatial.center),VPUSH(position),spatial.radius,range);
	//Msg	("dist:%f, sa:%f",Device.vCameraPosition.distance_to(spatial.center),safe_area);
	bool skiptest = false;
	if (ps_r2_ls_flags.test(R2FLAG_EXP_DONT_TEST_UNSHADOWED) && !flags.bShadow) skiptest = true;
	if (ps_r2_ls_flags.test(R2FLAG_EXP_DONT_TEST_SHADOWED) && flags.bShadow) skiptest = true;
	//if (ps_ssfx_volumetric.x > 0 && flags.bShadow) skiptest = true; // Temp Fix

	vis.distance = Device.vCameraPosition.distance_to(spatial.sphere.P);

	if (skiptest || vis.distance <= (spatial.sphere.R * 1.01f + safe_area))
	{
		// small error
		vis.visible = true;
		vis.pending = false;
		vis.frame2test = frame + ::Random.randI(delay_small_min, delay_small_max);
		return;
	}

	// testing
	vis.pending = true;
	xform_calc();
#if defined(USE_DX11) && RENDER == R_R4
    vis.query_view = Device.mView;
    vis.query_world = m_xform;
    vis.query_parameters.set(Device.mProject._11, Device.mProject._22,
        float(RenderScreenWidth()), float(RenderScreenHeight()));
    vis.query_svp = Device.m_SecondViewport.IsSVPFrame();
    vis.query_view_valid = true;
#endif
	RCache.set_xform_world(m_xform);
    if (dlss::TemporalScene())
    {
        Fmatrix projection = RCache.xforms.m_wvp;
        gra_temporal::Projection(projection, false);
        RCache.set_c("m_WVP", projection);
    }
	vis.query_order = RImplementation.occq_begin(vis.query_id);
	//	Hack: Igor. Light is visible if it's frutum is visible. (Only for volumetric)
	//	Hope it won't slow down too much since there's not too much volumetric lights
	//	TODO: sort for performance improvement if this technique hurts
	if ((flags.type == IRender_Light::SPOT) && flags.bShadow && flags.bVolumetric)
		RCache.set_Stencil(FALSE);
	else
		RCache.set_Stencil(TRUE, D3DCMP_LESSEQUAL, 0x01, 0xff, 0x00);
	RImplementation.Target->draw_volume(this);
	RImplementation.occq_end(vis.query_id);
}

void light::vis_update()
{
	//	. not pending	->>> return (early out)
	//	. test-result:	visible:
	//		. shedule for 'large' interval
	//	. test-result:	invisible:
	//		. shedule for 'next-frame' interval

	if (!vis.pending) return;

	u32 frame = Device.dwFrame;
	u64 fragments = RImplementation.occq_get(vis.query_id);

#if defined(USE_DX11) && RENDER == R_R4
    if (!vis_query_current())
    {
        vis.visible = true;
        vis.pending = false;
        vis.frame2test = frame + 1;
        return;
    }
#endif
	vis.visible = (fragments > cullfragments);
	vis.pending = false;
	if (vis.visible)
	{
		vis.frame2test = frame + ::Random.randI(delay_large_min, delay_large_max);
	}
	else
	{
		vis.frame2test = frame + 1;
	}
}
