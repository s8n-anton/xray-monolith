#include "stdafx.h"
#include "Weapon.h"
#include "WeaponMagazinedWGrenade.h"
#include "../xrEngine/svp_optic_profile.h"
#include "actor.h"
#include "actoreffector.h"
#include "../xrEngine/CameraBase.h"
#include "../xrEngine/CameraManager.h"
#include "level.h"
#include "player_hud.h"
#include "svp_mags.h"
#include "../Layers/xrRender/svp_lens_detect.h"

// pip weapon raise settled threshold, GetZRotatingFactor at or above this reads as fully aimed
static const float SVP_SETTLED_ROT = 0.999f;

// pip hosts the swing envelope that drives the scope shadow crescent
void CWeapon::ApplySvpSightAnchor(CActor* pActor, Fmatrix& trans)
{
	auto& vp = Device.m_SecondViewport;
	// the aim reference axis for the swing envelope
	{
		const Fvector cr = pActor->cam_FirstEye()->vDirection;
		// swing envelope for the shadow, aim axis angular acceleration reads recoil kicks and
		// hard swings, smooth tracking holds near zero so calm aim never charges it
		{
			static Fvector s_env_dir = {0.f, 0.f, 1.f};
			static float s_env_w = 0.f;
			static float s_env_accel = 0.f;
			const float dt = _max(Device.fTimeDelta, 0.001f);
			// cross magnitude keeps the tiny frame angles numerically clean, a short smooth
			// window drops the single frame spikes that flickered the crescent at rest
			Fvector cx;
			cx.crossproduct(s_env_dir, cr);
			float sind = cx.magnitude();
			clamp(sind, 0.f, 1.f);
			const float w = asinf(sind) / dt;
			s_env_accel += (_abs(w - s_env_w) / dt - s_env_accel) * (1.f - expf(-dt / 0.04f));
			// the smoothed lateral rate picks the crescent side, the direction latches so the
			// fading crescent keeps its side instead of recentering into a ring
			{
				static Fvector2 s_env_swing = {0.f, 0.f};
				Fvector dm;
				dm.sub(cr, s_env_dir);
				Fvector up;
				up.set(pActor->cam_FirstEye()->vNormal);
				Fvector rt;
				rt.crossproduct(up, cr);
				rt.normalize_safe();
				const float ks = 1.f - expf(-dt / 0.12f);
				s_env_swing.x += (dm.dotproduct(rt) / dt - s_env_swing.x) * ks;
				s_env_swing.y += (dm.dotproduct(up) / dt - s_env_swing.y) * ks;
				const float sm = _sqrt(s_env_swing.x * s_env_swing.x + s_env_swing.y * s_env_swing.y);
				if (sm > 0.05f)
				{
					vp.svp_swing_x = s_env_swing.x / sm;
					vp.svp_swing_y = s_env_swing.y / sm;
				}
			}
			s_env_dir.set(cr);
			s_env_w = w;
			// charges only at settled aim so the raise and zoom rotate never draw the tunnel
			static int s_prev_ammo = -1;
			const int ammo = GetAmmoElapsed();
			const bool shot = (s_prev_ammo != -1 && ammo < s_prev_ammo);
			s_prev_ammo = ammo;
			extern int g_svp_crescent;
			if (g_svp_crescent && vp.IsSVPActive() && GetZRotatingFactor() > 0.999f)
			{
				// every shot kicks the crescent in, swings must clear a gate the walk bob cannot
				const float dz = _max(24.f / _max(vp.svp_mag, 1.f), 12.f);
				float sw = (s_env_accel - dz) / (0.5f * dz);
				clamp(sw, 0.f, 1.f);
				if (shot)
				{
					vp.svp_shadow_gain += 0.45f;
					clamp(vp.svp_shadow_gain, 0.f, 1.f);
				}
				else if (sw > vp.svp_shadow_gain)
					vp.svp_shadow_gain += (sw - vp.svp_shadow_gain) * (1.f - expf(-dt / 0.06f));
				// tuning numbers for the feel report, quiet at true rest
				if (s_env_accel > 2.f || vp.svp_shadow_gain > 0.05f)
				{
					static u32 s_sw_ms = 0;
					if (Device.dwTimeGlobal - s_sw_ms > 1000)
					{
						s_sw_ms = Device.dwTimeGlobal;
						PipMsg("[SVP-SWING] accel %.1f dz %.1f gain %.2f mag %.1f",
							s_env_accel, dz, vp.svp_shadow_gain, vp.svp_mag);
					}
				}
			}
		}
	}
}

static SvpOpticProfile LoadSvpOpticProfile(const shared_str& scope, const shared_str& weapon, LPCSTR legacy_scope)
{
    const auto named_profile = [](LPCSTR section) -> LPCSTR
    {
        if (!section || !pSettings->line_exist(section, "svp_profile"))
            return nullptr;
        const auto profile = pSettings->r_string(section, "svp_profile");
        return profile && pSettings->section_exist(profile) ? profile : nullptr;
    };
    const LPCSTR sections[] = {
        *scope, named_profile(*scope), *weapon, named_profile(*weapon),
        legacy_scope, named_profile(legacy_scope)
    };
    const auto section_for = [&](LPCSTR key) -> LPCSTR
    {
        for (const auto section : sections)
            if (section && pSettings->line_exist(section, key))
                return section;
        return nullptr;
    };
    const auto number = [&](LPCSTR key, float fallback, float lo, float hi)
    {
        const auto section = section_for(key);
        const float value = section ? pSettings->r_float(section, key) : fallback;
        return std::isfinite(value) ? std::clamp(value, lo, hi) : fallback;
    };

    SvpOpticProfile profile;
    if (const auto section = section_for("scope_objective_lens_offset"))
        profile.objective_offset = pSettings->r_fvector4(section, "scope_objective_lens_offset");
    profile.objective_mm = number("s3ds_objective_mm", 0.f, 0.f, 200.f);
    if (!section_for("s3ds_objective_mm"))
    {
        string_path path;
        if (FS.exist(path, "$game_config$", "pip_objective_mm.ltx"))
        {
            const CInifile legacy(path, TRUE, TRUE, FALSE);
            for (LPCSTR section : {*scope, *weapon, legacy_scope})
                if (section && legacy.line_exist(section, "s3ds_objective_mm"))
                {
                    const float value = legacy.r_float(section, "s3ds_objective_mm");
                    if (std::isfinite(value))
                        profile.objective_mm = std::clamp(value, 0.f, 200.f);
                    break;
                }
        }
    }
    profile.middle_grey = number("s3ds_middle_grey", 0.f, 0.f, 2.f);
    profile.adapt_speed = number("s3ds_adapt_speed", 0.f, 0.f, 20.f);
    profile.zero_m = number("scope_zero_m", -1.f, -1.f, 1000.f);
    profile.reflections = number("svp_glass_reflections", profile.reflections, 0.f, 1.f);
    profile.distortion = number("svp_glass_distortion", profile.distortion, 0.f, 1.f);
    profile.curvature = number("svp_glass_curvature", profile.curvature, 0.25f, 4.f);
    profile.wear = number("svp_glass_wear", profile.wear, 0.f, 1.f);
    profile.switch_time = number("svp_switch_time", profile.switch_time, 0.f, 3.f);
    if (const auto section = section_for("svp_reflex_in_capture"))
        profile.reflex_in_capture = pSettings->r_bool(section, "svp_reflex_in_capture");
    if (const auto section = section_for("svp_reticle_daylight"))
        profile.reticle_uses_sun = !xr_strcmp(pSettings->r_string(section, "svp_reticle_daylight"), "sun");
    return profile;
}

static float SvpZeroLimit()
{
    extern float g_svp_zero;
    SvpOpticProfile profile;
    if (ReadSvpOpticProfile(profile, Device.dwFrame) && profile.zero_m >= 0.f)
        return profile.zero_m;
    return g_svp_zero;
}

void CWeapon::UpdateSecondVP()
{
	if (!(ParentIsActor() && (m_pInventory != NULL) && (m_pInventory->ActiveItem() == this)))
		return;

	CActor* pActor = smart_cast<CActor*>(H_Parent());
    const auto launcher = cast_weapon_magazined_w_grenade();
    const bool grenade_mode = launcher && launcher->GetGrenadeLauncherMode();
    const bool true_pip = Device.true_pip_supported && scope_svp_enabled;
    const bool use_profile = true_pip && !grenade_mode;
    const shared_str weapon = use_profile ? cNameSect() : shared_str();
    const shared_str scope = use_profile && ScopeAttachable() && IsScopeAttached()
        ? GetScopeName() : shared_str();
    static shared_str previous_scope, previous_weapon;
    static SvpOpticProfile profile;
    if (scope != previous_scope || weapon != previous_weapon)
    {
        const auto legacy = scope.size() || !weapon.size() ? nullptr : svp_legacy_scope_section(*weapon);
        // A legacy weapon variant may override individual keys of its inherited optic.
        profile = LoadSvpOpticProfile(scope, weapon, legacy);
        previous_scope = scope;
        previous_weapon = weapon;
    }
    auto& sensor = Device.m_SecondViewport;
    static shared_str last_weapon, last_scope;
    static int last_zoom_type = -1;
    static bool last_grenade_mode = false;
    const bool lens_setup_changed = sensor.svp_weapon_id != ID() || last_weapon != weapon ||
        last_scope != scope || last_grenade_mode != grenade_mode;
    if (lens_setup_changed)
    {
        ++sensor.svp_lens_revision;
        sensor.svp_weapon_id = ID();
        last_weapon = weapon;
        last_scope = scope;
        last_grenade_mode = grenade_mode;
    }
    if (lens_setup_changed || last_zoom_type != m_zoomtype)
    {
        ++sensor.svp_weapon_revision;
        last_zoom_type = m_zoomtype;
    }
    auto live_profile = profile;
    extern bool svp_detect_active(SLensDetection&);
    SLensDetection measured;
    if (use_profile && IsZoomed() && profile.objective_offset.z <= EPS && svp_detect_active(measured))
    {
        live_profile.objective_offset = measured.offset;
        if (live_profile.objective_mm <= EPS)
            live_profile.objective_mm = measured.mm;
    }
    if (true_pip)
        PublishSvpOpticProfile(live_profile, Device.dwFrame);
    extern Fvector4 ps_s3ds_param_3;
    extern int ps_markswitch_current;
    const int image = int(ps_s3ds_param_3.x), panel = int(ps_s3ds_param_3.y);
    const bool screen_on = image == 1 ? ps_markswitch_current == 0 : image >= 2 && ps_markswitch_current < 2;
    const bool live_sensor_pose = IsZoomed() ? (image >= 2 && m_zoomtype != 0) : ps_r__svp_electronic_live != 0;
    sensor.svp_alt_sight = m_zoomtype != 0 && IsZoomed();
    sensor.electronic_sensor_frame = Device.dwFrame;
    sensor.electronic_sensor_reference_ready = GetState() == eIdle || GetState() == eFire || GetState() == eFire2;
    sensor.electronic_sensor_requested = !grenade_mode && live_sensor_pose && scope_svp_enabled &&
        Device.true_pip_supported && (panel == int(SvpReticleType::Screen) || panel == int(SvpReticleType::FlatScreen)) && screen_on &&
        pActor->cam_Active() == pActor->cam_FirstEye() && GetState() != eHidden;
	if (!true_pip)
	{
		// legacy fake-SVP, stock activation condition unchanged
		Device.m_SecondViewport.SetSVPActive(m_zoomtype == 0 && pActor->cam_Active() == pActor->cam_FirstEye() && IsSecondVPZoomPresent() && m_zoom_params.m_fZoomRotationFactor > 0.05f);
		return;
	}

	// pip true SVP, the scope_debug force-path still needs IsZoomed so a debug cvar can't drive it off-ADS
	const bool svp_act = !grenade_mode && ((scope_debug && IsSecondVPZoomPresent() && IsZoomed())
		|| (m_zoomtype == 0 && pActor->cam_Active() == pActor->cam_FirstEye() && IsSecondVPZoomPresent() && IsZoomed()));
	// pip activation edge diag, every flip logs every term
	{
		auto& vp = Device.m_SecondViewport;
		static bool s_prev_act = false;
		if (svp_act != s_prev_act)
		{
			s_prev_act = svp_act;
			PipMsg("[SVP-ACT] %d zt=%d cam=%d zoomed=%d ok=%d lens_r=%.3f stale=%u zf=%.1f sec=%s",
				(int)svp_act, m_zoomtype,
				(int)(pActor->cam_Active() == pActor->cam_FirstEye()), (int)IsZoomed(),
				(int)vp.svp_sight_ok, vp.svp_lens_r,
				Device.dwFrame - vp.svp_sight_frame, GetZoomFactor(), cNameSect().c_str());
		}
	}
	Device.m_SecondViewport.SetSVPActive(svp_act);
	// the shadow swing envelope drains steadily, the charge site outruns it on real kicks
	Device.m_SecondViewport.svp_shadow_gain += (0.f - Device.m_SecondViewport.svp_shadow_gain)
		* (1.f - expf(-Device.fTimeDelta / 0.7f));
	// the lever throw holds the envelope up for the real throw time, the drain takes the tail
	{
		const float switch_time = profile.switch_time;
		auto& vp = Device.m_SecondViewport;
		if (vp.svp_lever_ms)
		{
			const float t = (Device.dwTimeGlobal - vp.svp_lever_ms) / 1000.f;
			if (t >= 0.f && t < switch_time)
				vp.svp_shadow_gain = _max(vp.svp_shadow_gain, 1.f - t / switch_time);
			else
				vp.svp_lever_ms = 0;
		}
	}
	// authored recoil relax time publish, the recoil settle window derives from it
	Device.m_SecondViewport.svp_recoil_relax_s = (zoom_cam_recoil.RelaxSpeed > EPS)
		? zoom_cam_recoil.Dispersion / zoom_cam_recoil.RelaxSpeed : 0.f;

	// pip publish a raise transient free zoom for the svp camera, the raise holds the dialed
	// magnification and hands off to the live target after settle
	{
		extern int g_svp_zoom_sync;
		extern float scope_radius;
		auto& vp = Device.m_SecondViewport;
		// a selector, not an integrator, the raise publishes the steady dialed magnification and the
		// settled aim publishes the weapon's own glided factor so one integrator drives image + reticle
		float pub;
		if (!g_svp_zoom_sync || !vp.IsSVPActive() || !IsZoomed())
			pub = GetZoomFactor(); // fallback publishes current, the >1 guard falls back to hud_params.y when unset
		else if (GetZRotatingFactor() > SVP_SETTLED_ROT)
			pub = GetZoomFactor(); // settled, the weapon glide is the single integrator
		else
			pub = m_zoom_params.m_bUseDynamicZoom
				? (scope_radius > 0.0 ? m_fRTZoomFactor / scope_scrollpower : m_fRTZoomFactor)
				: CurrentZoomFactor(); // raise, hold the steady dialed magnification, no easing needed
        if (sensor.electronic_sensor_requested)
            pub = GetElectronicSensorZoom();
		vp.svp_zoom_pub = pub;
		// config factors ride the 75 base and rescale to the live fov downstream, script
		// authored factors already carry the user fov and pass through
		extern float g_fov;
		vp.svp_fov_scale = m_zoom_params.m_bScriptedZoom ? 1.f : (g_fov / SVP_ZOOM_BASE_FOV);
		// the main view stays wide at g_fov through a pip scope, publish it as the punch free mag
		// reference so a recoil fov effector never reaches scope_magnification
		vp.svp_aim_fov = g_fov;
		// authored mag flat optics keep the clean optical mag, the panel subtense override stays off
		vp.svp_authored_mag = m_zoom_params.m_bSvpAuthoredMin;
		// authored mins and detent base mins are 75 base, the legacy optical model min rides g_fov
		vp.svp_min_75base = m_zoom_params.m_bSvpAuthoredMin || SvpDetentBase();
	}

	// pip mirror the live ballistic ray + muzzle point for the [3DB] overlay, and range the zero:
	// the shot converges where the sight line meets the aimed surface, capped at g_svp_zero
	{
		const float g_svp_zero = SvpZeroLimit();
		auto& vp = Device.m_SecondViewport;
		// the pick remaps through the actor's real eye under demo_record (CHudItem::Ray)
		const SPickParam& pp = GetPick();
		vp.fire_ray_pos.set(pp.defs.start);
		vp.fire_ray_dir.set(pp.defs.dir);
		vp.muzzle_pos.set(get_LastFP());
		// the actor's true eye, immune to the demo camera, the overlay's crosshair ray
		vp.eye_ray_pos.set(pActor->cam_FirstEye()->vPosition);
		vp.eye_ray_dir.set(pActor->cam_FirstEye()->vDirection);
		float zero_eff = g_svp_zero;
		SvpShotSight sight;
		if (g_svp_zero > 0.f && vp.IsSVPActive() &&
			ReadSvpShotSight(sight, Device.dwFrame, vp.GetSvpAdsSession(), vp.svp_weapon_revision, ID()))
		{
			collide::rq_result hit;
			if (Level().ObjectSpace.RayPick(sight.position, sight.direction, g_svp_zero, collide::rqtBoth, hit, H_Parent()))
				zero_eff = _max(hit.range, 2.f);
		}
		vp.fire_ray_zero = zero_eff;
		vp.fire_ray_frame = Device.dwFrame;
	}
}

// Activation needs recent lens presence. Rendering and zeroing validate the new pose separately.
bool CWeapon::GetSVPCameraMatrix()
{
	auto& vp = Device.m_SecondViewport;
	return vp.svp_sight_ok && vp.svp_sight_weapon == ID() && vp.svp_sight_lens_revision == vp.svp_lens_revision &&
		vp.svp_lens_r > EPS && Device.dwFrame - vp.svp_sight_frame < 8;
}

// pip zeroing, the shot converges onto the sight line at the ranged zero, then the tracer
// ring records the final departure ray, called from CActor::g_fireParams
void svp_apply_zero_and_trace(CWeapon* weapon, const SPickParam& pp, Fvector& fire_pos, Fvector& fire_dir)
{
	// pip zeroing, the shot converges onto the sight line at the ranged zero (0 disables)
	const float g_svp_zero = SvpZeroLimit();
	auto& vp = Device.m_SecondViewport;
	SvpShotSight sight;
	if (weapon && !pp.barrel_blocked && g_svp_zero > 0.f && Device.true_pip_on && vp.IsSVPActive() &&
		ReadSvpShotSight(sight, Device.dwFrame, vp.GetSvpAdsSession(), vp.svp_weapon_revision, weapon->ID()))
	{
		float zero_m = g_svp_zero;
		collide::rq_result hit;
		if (Level().ObjectSpace.RayPick(sight.position, sight.direction, zero_m, collide::rqtBoth, hit, weapon->H_Parent()))
			zero_m = _max(hit.range, 2.f);
		const auto& muzzle = weapon->get_LastFP();
		if (muzzle.square_magnitude() > EPS)
			fire_pos.set(muzzle);
		Fvector zero_pt;
		zero_pt.mad(sight.position, sight.direction, zero_m);
		Fvector d;
		d.sub(zero_pt, fire_pos);
		if (d.magnitude() > 1.f)
		{
			d.normalize();
			fire_dir.set(d);
		}
	}

	// pip [3DB] tracer ring, records the final departure ray of every shot for the fading overlay
	{
		auto& tr = vp.fire_traces[vp.fire_trace_head % 16];
		tr.pos.set(fire_pos);
		tr.dir.set(fire_dir);
		tr.time_ms = Device.dwTimeGlobal;
		vp.fire_trace_head++;
	}
}
