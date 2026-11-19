#include "stdafx.h"
#include "../../xrEngine/customhud.h"

float g_fSCREEN;

extern float r_dtex_range;
extern float r_ssaDISCARD;
extern float r_ssaDONTSORT;
extern float r_ssaLOD_A;
extern float r_ssaLOD_B;
extern float r_ssaHZBvsTEX;
extern float r_ssaGLOD_start, r_ssaGLOD_end;

void CRender::Calculate()
{
	// Publish renderer capability even at hip so the camera can choose the
	// correct path before Calculate runs on the first frame entering ADS.
#if defined(USE_DX11) && RENDER == R_R4
	static const bool hasScopeShaders = FS.exist("$game_shaders$", "r3\\scope_common.h")
		&& FS.exist("$game_shaders$", "r3\\scope_3dss_common.h")
		&& FS.exist("$game_shaders$", "r3\\scope_color_write.ps");
	Device.true_pip_supported = hasScopeShaders && !o.dx10_msaa;
	if (scope_svp_enabled && !hasScopeShaders)
	{
		static const bool logged = []()
		{
			Msg("! [GRA PiP] Missing 3DSS lens shaders, using stock scopes");
			return true;
		}();
		(void)logged;
	}
    auto& sensor = Device.m_SecondViewport;
    sensor.electronic_sensor_active = ps_r__svp_electronic_live && Device.true_pip_supported &&
        scope_svp_enabled && !sensor.IsSVPActive() && sensor.electronic_sensor_requested && sensor.electronic_sensor_visible &&
        Device.dwFrame - sensor.electronic_sensor_frame < 2;
	Device.true_pip_on = Device.true_pip_supported && scope_svp_enabled && sensor.IsScopeRenderActive();
#else
	Device.m_SecondViewport.electronic_sensor_active = false;
	Device.true_pip_supported = false;
	Device.true_pip_on = false;
#endif

	// Transfer to global space to avoid deep pointer access
	IRender_Target* T = getTarget();
	float fov_factor = _sqr(90.f / Device.fFOV);
	g_fSCREEN = float(T->get_width() * T->get_height()) * fov_factor * (EPS_S + ps_r__LOD);
	r_ssaDISCARD = _sqr(ps_r__ssaDISCARD) / g_fSCREEN;
	r_ssaDONTSORT = _sqr(ps_r__ssaDONTSORT / 3) / g_fSCREEN;
	r_ssaLOD_A = _sqr(ps_r2_ssaLOD_A / 3) / g_fSCREEN;
	r_ssaLOD_B = _sqr(ps_r2_ssaLOD_B / 3) / g_fSCREEN;
	r_ssaGLOD_start = _sqr(ps_r__GLOD_ssa_start / 3) / g_fSCREEN;
	r_ssaGLOD_end = _sqr(ps_r__GLOD_ssa_end / 3) / g_fSCREEN;
	r_ssaHZBvsTEX = _sqr(ps_r__ssaHZBvsTEX / 3) / g_fSCREEN;
	r_dtex_range = ps_r2_df_parallax_range * g_fSCREEN / (1024.f * 768.f);

	// Detect camera-sector
	if (!vLastCameraPos.similar(Device.vCameraPosition, EPS_S))
	{
		CSector* pSector = (CSector*)detectLastSector(Device.vCameraPosition);
		if (pSector && (pSector != pLastSector))
			g_pGamePersistent->OnSectorChanged(translateSector(pSector));

		if (0 == pSector) pSector = pLastSector;
		pLastSector = pSector;
		vLastCameraPos.set(Device.vCameraPosition);
	}

	Lights.Update();
}
