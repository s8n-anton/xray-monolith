#include "stdafx.h"
#include "../xrRender/svp_constants.h"
#include "r4.h"
#include "svp_target.h"
#include "../xrRender/svp_console.h"

bool svp_has_optical_scene()
{
	const auto optic = ReadSvpOptics();
	return Device.true_pip_on && !optic.HasElectronicImage() && !optic.IsScreen();
}

static float optical_capture_scale(bool optical)
{
	if (!optical || !RImplementation.TargetMain)
		return 1.f;

	// Old shader packs still sample the whole image, so keep their original projection.
	const auto& shader = RImplementation.TargetMain->s_scope_color_write;
	const auto element = shader ? shader->E[0] : nullptr;
	if (!element || element->passes.empty() || !element->passes[0]->constants ||
		!element->passes[0]->constants->get("svp_capture_scale"))
		return 1.f;

	return 1.4f;
}

// Apply the optical render scale independently of the main-view upscaler.
float svp_capture_scale()
{
	return optical_capture_scale(svp_has_optical_scene());
}

static u32 scaled_extent(u32 base)
{
	float ss = ps_r__svp_supersample;
	clamp(ss, 1.f, 2.f);
	const float scale = std::clamp(ps_r__svp_render_scale, 0.5f, 1.f);
	if (base == Device.svp_height() && ss == 1.f && scale == 1.f)
		return base;
	return _max(2u, u32(base * ss * scale) & ~1u);
}

u32 svp_render_extent()
{
	// base SVP square = full display-derived svp_height, or (adaptive) just past the on-screen eyepiece
	// disc so we never rasterise pixels the lens cannot show. supersample then scales the chosen base up
	u32 base = Device.svp_height();
	const float disc = Device.m_SecondViewport.svp_disc_applied;
	extern int ps_r__svp_flat_window;
	extern float ps_r__svp_adaptive_res;
	if (ps_r__svp_flat_window && ReadSvpOptics().IsFlatScreen() && disc > 1.0f)
	{
		// a flat panel (binocular) fills far more screen than a round ocular disc, size the square SVP
		// up to the panel extent so the wide window is not upscaled, capped at the main height for cost
		u32 want = u32(disc) & ~1u;
		const u32 cap = Device.dwHeight & ~1u;
		if (want > cap) want = cap;
		if (want > base) base = want;
	}
	else if (ps_r__svp_adaptive_res > 0.f)
	{
		if (disc > 1.0f)
		{
			u32 want = u32(disc * ps_r__svp_adaptive_res) & ~1u; // disc * margin, even side
			if (want < 256) want = 256;                       // floor: never degenerate on a tiny/far ocular
			extern int ps_r__svp_adaptive_grow;
			if (ps_r__svp_adaptive_grow)
			{
				// the disc is the requirement in both directions, a big ocular renders 1:1
				// instead of upscaling soft, capped at the display height for cost
				const u32 cap = Device.dwHeight & ~1u;
				base = (want > cap) ? cap : want;
			}
			else if (want < base)
				base = want;                                  // legacy shrink-only under the half-height base
		}
	}
	return scaled_extent(base);
}

// pip round a target side UP to a 32px step so a few-px disc wobble reuses the target instead of
// reallocating the whole SVP rt chain on every ADS, quality only rounds up never below the ask
static inline u32 svp_quant32(u32 v) { return (v + 31u) & ~31u; }

// pip the SVP target extent, one policy for the allocation and the camera projection. a flat panel
// shapes the square down to the lens aspect (aspect is major/minor so always >= 1), else square
void svp_target_wh(u32& svp_w, u32& svp_h)
{
	u32 svp_side = svp_quant32(u32(ceilf(float(svp_render_extent()) * svp_capture_scale())));
	if (svp_side < 64)
		svp_side = 64;
	svp_w = svp_h = svp_side;
	extern int ps_r__svp_flat_window;
	const float pa = Device.m_SecondViewport.svp_panel_aspect;
	if (ps_r__svp_flat_window && ReadSvpOptics().IsFlatScreen() && pa > 1.01f)
	{
		svp_h = svp_quant32(u32(svp_side / pa));
		if (svp_h < 64)
			svp_h = 64;
	}
}

static bool svp_memory(DXGI_QUERY_VIDEO_MEMORY_INFO& info)
{
	IDXGIAdapter3* adapter = nullptr;
	if (!HW.m_pAdapter || FAILED(HW.m_pAdapter->QueryInterface(__uuidof(IDXGIAdapter3),
		reinterpret_cast<void**>(&adapter))))
		return false;
	const auto hr = adapter->QueryVideoMemoryInfo(0, DXGI_MEMORY_SEGMENT_GROUP_LOCAL, &info);
	adapter->Release();
	return SUCCEEDED(hr);
}

namespace
{
	struct OpticalSize
	{
		u32 width, height, side;
		float scale, supersample, adaptive;
		int grow;
	};
	OpticalSize lastOptical{};
	bool opticalDirty = false;

	OpticalSize optical_settings(u32 side)
	{
		return {Device.dwWidth, Device.dwHeight, side, ps_r__svp_render_scale,
			ps_r__svp_supersample, ps_r__svp_adaptive_res, ps_r__svp_adaptive_grow};
	}

	u32 previous_side()
	{
		string_path path;
		FS.update_path(path, "$app_data_root$", "cache\\svp_optical_v1.bin");
		if (FS.file_length(path) != sizeof(OpticalSize)) return 0;
		auto* file = FS.r_open(path);
		if (!file) return 0;
		OpticalSize saved{};
		if (file->length() == sizeof(saved)) file->r(&saved, sizeof(saved));
		FS.r_close(file);
		const auto expected = optical_settings(saved.side);
		if (saved.side < 64 || saved.side > 4096 || saved.side % 32 ||
			std::memcmp(&saved, &expected, sizeof(saved))) return 0;
		return saved.side;
	}
}

void CRender::RememberOpticalSVP()
{
	if (TargetSVP && TargetSVP->Width == TargetSVP->Height && svp_has_optical_scene())
	{
		const auto current = optical_settings(TargetSVP->Width);
		if (std::memcmp(&current, &lastOptical, sizeof(current)))
		{
			lastOptical = current;
			opticalDirty = true;
		}
	}
}

void CRender::SaveOpticalSVP()
{
	if (!opticalDirty) return;
	string_path path, tmp;
	FS.update_path(path, "$app_data_root$", "cache\\svp_optical_v1.bin");
	xr_sprintf(tmp, "%s.tmp", path);
	if (auto* writer = FS.w_open_ex(tmp))
	{
		writer->w(&lastOptical, sizeof(lastOptical));
		FS.w_close(writer);
		FS.file_rename(tmp, path);
		opticalDirty = false;
	}
}

void CRender::CheckWarmSVP()
{
	if (!svpWarmPending || !TargetSVP || Target != TargetMain || Device.true_pip_on) return;
	if (svpBudgetPoll && s32(Device.dwTimeGlobal - svpBudgetPoll) < 0) return;
	svpBudgetPoll = Device.dwTimeGlobal + 1000;
	DXGI_QUERY_VIDEO_MEMORY_INFO info{};
	if (svp_memory(info) && info.Budget > info.CurrentUsage &&
		info.Budget - info.CurrentUsage >= 384ull * 1024 * 1024) return;
	xr_delete(TargetSVP);
	svpWarmPending = false;
}

bool CRender::EnsureTargetSVP(bool precache)
{
	DXGI_QUERY_VIDEO_MEMORY_INFO before{};
	u32 predicted = 0;
	if (precache)
	{
		if (TargetSVP || !TargetMain) return false;
		predicted = previous_side();
		const u32 side = predicted ? predicted : _max(64u, svp_quant32(u32(ceilf(scaled_extent(Device.svp_height()) * 1.4f))));
		const u64 mib = 1024ull * 1024;
		// Conservative estimate, including the main-view copy and fixed-size surfaces.
		const u64 estimate = 128 * mib + 256ull * side * side + 16ull * Device.dwWidth * Device.dwHeight;
		if (!svp_memory(before) || before.Budget <= before.CurrentUsage ||
			before.Budget - before.CurrentUsage < 384 * mib + estimate)
		{
			return false;
		}
	}
	if (TargetMain)
		TargetMain->EnsureScopeShaders(); // pip load the lens glue shaders on first aim (idempotent)
	u32 svp_w, svp_h;
	if (precache)
		svp_w = svp_h = predicted ? predicted : _max(64u, svp_quant32(u32(ceilf(scaled_extent(Device.svp_height()) * optical_capture_scale(true)))));
	else
		svp_target_wh(svp_w, svp_h);
	if (TargetSVP)
	{
		const bool size_ok = TargetSVP->Width == svp_w && TargetSVP->Height == svp_h;
		svpWarmPending = false;
		if (size_ok)
			return false;
	}
	if (TargetSVP) xr_delete(TargetSVP);
	TargetSVP = xr_new<CRenderTarget>("svp", svp_w, svp_h);
	// CHK_DX is a no-op so a VRAM-exhausted creation fails silently, never keep a half-built target
	const bool svp_rt_ok = !TargetSVP->m_svp_allocation_failed && TargetSVP->rt_secondVP && TargetSVP->rt_secondVP->pSurface
		&& TargetSVP->rt_baseRT && TargetSVP->rt_baseRT->pRT
		&& TargetSVP->rt_baseZB && TargetSVP->rt_baseZB->pZRT
		&& TargetSVP->rt_Color && TargetSVP->rt_Color->pRT
		&& TargetSVP->rt_Position && TargetSVP->rt_Position->pRT;
	if (!svp_rt_ok)
	{
		Msg("! [SVP-ALLOC] SVP target creation FAILED (out of VRAM?), scope pass disabled");
		xr_delete(TargetSVP);
		return false;
	}
	if (precache)
	{
		svpWarmPending = true;
		svpBudgetPoll = 0;
		CheckWarmSVP();
		if (!TargetSVP) return false;
	}
	extern int ps_r__svp_diag; extern float ps_r__svp_supersample;
	if (ps_r__svp_diag)
		PipMsg("[SVP-ALLOC] svp=%ux%u (svp_height=%u aspect=%.2f supersample=%.2f)",
			svp_w, svp_h, Device.svp_height(), Device.m_SecondViewport.svp_panel_aspect, ps_r__svp_supersample);
	return true;
}
