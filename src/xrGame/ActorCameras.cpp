#include "stdafx.h"
#include "Actor.h"
#include "../xrEngine/CameraBase.h"
#ifdef DEBUG
#include "PHDebug.h"
#endif
#include "hit.h"
#include "PHDestroyable.h"
#include "Car.h"

#include "Weapon.h"
#include "Inventory.h"

//#include "SleepEffector.h"
#include "ActorEffector.h"
#include "level.h"
#include "../xrEngine/cl_intersect.h"

//#include "elevatorstate.h"
#include "CharacterPhysicsSupport.h"
#include "EffectorShot.h"

#include "PHMovementControl.h"
#include "../xrphysics/ielevatorstate.h"
#include "../xrphysics/actorcameracollision.h"
#include "IKLimbsController.h"
#include "GamePersistent.h"
#include "player_hud.h"
#include "Missile.h"

#include "EffectorBobbing.h"
class CFPCamEffector;

ENGINE_API extern float psHUD_FOV;
ENGINE_API extern float psHUD_FOV_def;
BOOL g_freelook_while_reloading = 1;
int g_bodycam_classic = 0;
int g_bodycam_classic_weapon_only = 1;
float g_bodycam_classic_deadzone = 0.f;
float g_bodycam_classic_max_lag = 12.f;
float g_bodycam_classic_sway = 1.f;
float g_bodycam_classic_aim_sensitivity = 1.f;
float g_bodycam_classic_ads_yaw = 0.f;
float g_bodycam_classic_ads_pitch = 0.f;
int g_bodycam_classic_footstep = 0;
float g_bodycam_classic_footstep_strength = 0.65f;
float g_bodycam_classic_footstep_ads = 0.35f;
int g_bodycam_classic_sprint = 0;
float g_bodycam_classic_sprint_lower = 1.f;
float g_bodycam_classic_sprint_bob = 0.65f;

void CActor::cam_Set(EActorCameras style)
{
	m_bodycam_svp_elapsed = 0.f;
	m_first_person_snapshot.aimFrame = m_first_person_snapshot.cameraFrame =
		m_first_person_snapshot.hudFrame = Device.dwFrame - 2;
	m_first_person_snapshot.hudUpdatedFrame = Device.dwFrame - 2;
	CCameraBase* old_cam = cam_Active();
	cam_active = style;
	old_cam->OnDeactivate();
	cam_Active()->OnActivate(old_cam);
}

float CActor::f_Ladder_cam_limit = 1.f;
float f_Freelook_cam_limit = PI_DIV_2; // 1.45f;
float f_Freelook_cam_limit_p = .75f;

void CActor::cam_SetLadder()
{
	CCameraBase* C = cameras[eacFirstEye];
	g_LadderOrient();
	float yaw = (-XFORM().k.getH());
	float& cam_yaw = C->yaw;
	float delta_yaw = angle_difference_signed(yaw, cam_yaw);

	if (-f_Ladder_cam_limit < delta_yaw && f_Ladder_cam_limit > delta_yaw)
	{
		yaw = cam_yaw + delta_yaw;
		float lo = (yaw - f_Ladder_cam_limit);
		float hi = (yaw + f_Ladder_cam_limit);
		C->lim_yaw.set(lo, hi);
		C->bClampYaw = true;
	}
}

void CActor::camUpdateLadder(float dt)
{
	if (!character_physics_support()->movement()->ElevatorState())
		return;

	CCameraBase* C = cameras[eacFirstEye];

	if (C->bClampYaw) return;
	float yaw = (-XFORM().k.getH());

	float& cam_yaw = C->yaw;
	float delta = angle_difference_signed(yaw, cam_yaw);

	if (-0.05f < delta && 0.05f > delta)
	{
		yaw = cam_yaw + delta;
		float lo = (yaw - f_Ladder_cam_limit);
		float hi = (yaw + f_Ladder_cam_limit);
		C->lim_yaw.set(lo, hi);
		C->bClampYaw = true;
	}
	else
	{
		cam_yaw += delta * _min(dt * 10.f, 1.f);
	}

	IElevatorState* es = character_physics_support()->movement()->ElevatorState();
	if (es && es->State() == clbClimbingDown)
	{
		float& cam_pitch = C->pitch;
		const float ldown_pitch = C->lim_pitch.y;
		float delta = angle_difference_signed(ldown_pitch, cam_pitch);
		if (delta > 0.f)
			cam_pitch += delta * _min(dt * 10.f, 1.f);
	}
}

void CActor::cam_UnsetLadder()
{
	CCameraBase* C = cameras[eacFirstEye];
	C->lim_yaw.set(0, 0);
	C->bClampYaw = false;
}

void CActor::cam_SetFreelook()
{
	cam_freelook = eflEnabling;
}

void CActor::camUpdateFreelook(float dt)
{
	CCameraBase* C = cameras[eacFirstEye];

	switch (cam_freelook)
	{
	case eflEnabled:
	case eflDisabled:
	{
		return;
	}
	break;
	case eflEnabling:
	{
		if (!C->bClampYaw)
		{
			float& cam_yaw = C->yaw;
			old_torso_yaw = -r_torso.yaw;
			float lo = (cam_yaw - f_Freelook_cam_limit);
			float hi = (cam_yaw + f_Freelook_cam_limit);
			C->lim_yaw.set(lo, hi);
			C->bClampYaw = true;
		}

		if (C->lim_pitch.similar({ -1.5, 1.5 }))
		{
			float& cam_pitch = C->pitch;

			// Fix camera jump if freelook key is pressed right after loading a save.
			if (abs(cam_pitch) > 1.5f)
			{
				while (cam_pitch < C->lim_pitch[0])
					cam_pitch += PI_MUL_2;
				while (cam_pitch > C->lim_pitch[1])
					cam_pitch -= PI_MUL_2;
			}

			if (cam_pitch < -f_Freelook_cam_limit_p)
			{
				float diff_p = angle_difference(cam_pitch, -f_Freelook_cam_limit_p + .05f);
				if (diff_p < .025)
					cam_pitch = -f_Freelook_cam_limit_p + .005f;
				else
					cam_pitch += diff_p * _min(dt * 10.f, .5f);
				clamp(cam_pitch, C->lim_pitch.x, -f_Freelook_cam_limit_p);
			}
			else if (cam_pitch > f_Freelook_cam_limit_p)
			{
				float diff_p = angle_difference(cam_pitch, f_Freelook_cam_limit_p - .05f);
				if (diff_p < .025)
					cam_pitch = f_Freelook_cam_limit_p - .005f;
				else
					cam_pitch -= diff_p * _min(dt * 10.f, .5f);
				clamp(cam_pitch, f_Freelook_cam_limit_p, C->lim_pitch.y);
			}
			else
			{
				C->lim_pitch.set(-f_Freelook_cam_limit_p, f_Freelook_cam_limit_p);
				cam_freelook = eflEnabled;
			}
		}
	}
	break;
	case eflDisabling:
	{

		if (C->bClampYaw)
		{
			float& cam_yaw = C->yaw;
			float delta = angle_difference_signed(old_torso_yaw, cam_yaw);

			if (abs(delta) < 0.05f)
			{
				C->lim_yaw.set(0, 0);
				C->bClampYaw = false;
			}
			else
			{
				cam_yaw += delta * _min(dt * 10.f, 1.f);
			}
		}

		if (!C->lim_pitch.similar({ -1.5, 1.5 }))
		{
			float& cam_pitch = C->pitch;
			float delta = angle_difference_signed(0.f, cam_pitch);

			if (abs(delta) < 0.05f)
			{
				C->lim_pitch = { -1.5, 1.5 };
			}
			else
			{
				cam_pitch += delta * _min(dt * 10.f, 1.f);
			}
		}

		if (!C->bClampYaw && C->lim_pitch.similar({ -1.5, 1.5 }))
		{
			cam_freelook = eflDisabled;
		}
	}
	break;
	}
}

void CActor::cam_UnsetFreelook()
{
	cam_freelook = eflDisabling;
}

bool CActor::CanUseFreelook()
{
	if (cam_active != eacFirstEye)
		return false;

	if (g_player_hud->script_anim_part == 2)
		return false;

	Estate state = character_physics_support()->movement()->ElevatorState()->State();
	if ((state != clbNoLadder && state != clbNone && state != clbNoState) || m_holder)
		return false;

	if (inventory().ActiveItem())
	{
		CWeapon* wep = inventory().ActiveItem()->cast_weapon();
		CMissile* msl = inventory().ActiveItem()->cast_missile();
		if (msl && msl->GetState() > CHudItem::eLastBaseState)
			return false;
		else if (wep)
		{
			if (wep->IsZoomed())
				return false;

			u32 state = wep->GetState();

			switch (state)
			{
				case CWeapon::eFire:
				case CWeapon::eFire2:
				case CWeapon::eSwitch:
				case CWeapon::eSwitchMode: return false;
				case CWeapon::eReload: return g_freelook_while_reloading;
				default: return true; // If it's none of the states mentioned above it would return true on line 278 anyways.
			}
		}
	}

	return true;
}

float cammera_into_collision_shift = 0.05f;

float CActor::CameraHeight()
{
	Fvector R;
	character_physics_support()->movement()->Box().getsize(R);
	return m_fCamHeightFactor * (R.y - cammera_into_collision_shift);
}

IC float viewport_near(float& w, float& h)
{
	w = 2.f * VIEWPORT_NEAR * tan(deg2rad(Device.fFOV) / 2.f);
	h = w * Device.fASPECT;
	float c = _sqrt(w * w + h * h);
	return _max(_max(VIEWPORT_NEAR, _max(w, h)), c);
}

ICF void calc_point(Fvector& pt, float radius, float depth, float alpha)
{
	pt.x = radius * _sin(alpha);
	pt.y = radius + radius * _cos(alpha);
	pt.z = depth;
}

ICF void calc_gl_point(Fvector& pt, const Fmatrix& xform, float radius, float angle)
{
	calc_point(pt, radius,VIEWPORT_NEAR / 2, angle);
	xform.transform_tiny(pt);
}

ICF BOOL test_point(const Fvector& pt, xrXRC& xrc, const Fmatrix33& mat, const Fvector& ext)
{
	CDB::RESULT* it = xrc.r_begin();
	CDB::RESULT* end = xrc.r_end();
	for (; it != end; it++)
	{
		CDB::RESULT& O = *it;
		if (GMLib.GetMaterialByIdx(O.material)->Flags.is(SGameMtl::flPassable))
			continue;
		if (CDB::TestBBoxTri(mat, pt, ext, O.verts,FALSE))
			return TRUE;
	}
	return FALSE;
}


IC bool test_point(const Fvector& pt, const Fmatrix33& mat, const Fvector& ext, CActor* actor)
{
	Fmatrix fmat = Fidentity;
	fmat.i.set(mat.i);
	fmat.j.set(mat.j);
	fmat.k.set(mat.k);
	fmat.c.set(pt);
	//IPhysicsShellHolder * ve = smart_cast<IPhysicsShellHolder*> ( Level().CurrentEntity() ) ;
	VERIFY(actor);
	return test_camera_box(ext, fmat, actor);
}

#ifdef	DEBUG
template<typename T>
void	dbg_draw_viewport( const T &cam_info, float _viewport_near )
{
	
	VERIFY( _viewport_near > 0.f );
	const Fvector near_plane_center = Fvector().mad( cam_info.Position(), cam_info.Direction(), _viewport_near );
	float h_w, h_h;
	viewport_size ( _viewport_near, cam_info, h_w, h_h );
	const Fvector right	= Fvector().mul( cam_info.Right(), h_w );
	const Fvector up	= Fvector().mul( cam_info.Up(), h_h );

	
	const Fvector	top_left = Fvector().sub( near_plane_center,  right ).add( up );
	const Fvector	top_right = Fvector().add( near_plane_center,  right ).add( up );
	const Fvector	bottom_left = Fvector().sub( near_plane_center,  right ).sub( up );
	const Fvector	bottom_right = Fvector().add( near_plane_center,  right ).sub( up );
	
	DBG_DrawLine( cam_info.Position(), top_left, D3DCOLOR_XRGB(255, 0, 0 ) );
	DBG_DrawLine( cam_info.Position(), top_right, D3DCOLOR_XRGB(255, 0, 0 ) );
	DBG_DrawLine( cam_info.Position(), bottom_left, D3DCOLOR_XRGB(255, 0, 0 ) );
	DBG_DrawLine( cam_info.Position(), bottom_right, D3DCOLOR_XRGB(255, 0, 0 ) );

	DBG_DrawLine( top_right, top_left, D3DCOLOR_XRGB(255, 0, 0 ) );
	DBG_DrawLine( bottom_right, top_right, D3DCOLOR_XRGB(255, 0, 0 ) );
	DBG_DrawLine( top_left, bottom_left, D3DCOLOR_XRGB(255, 0, 0 ) );
	DBG_DrawLine( bottom_left, bottom_right, D3DCOLOR_XRGB(255, 0, 0 ) );

}
#endif
IC void get_box_mat(Fmatrix33& mat, float alpha, const SRotation& r_torso)
{
	float dZ = ((PI_DIV_2 - ((PI + alpha) / 2)));
	Fmatrix xformR;
	xformR.setXYZ(-r_torso.pitch, r_torso.yaw, -dZ);
	mat.i = xformR.i;
	mat.j = xformR.j;
	mat.k = xformR.k;
}

IC void get_q_box(Fbox& xf, float c, float alpha, float radius)
{
	Fvector src_pt, tgt_pt;
	calc_point(tgt_pt, radius, 0, alpha);
	src_pt.set(0, tgt_pt.y, 0);
	xf.invalidate();
	xf.modify(src_pt);
	xf.modify(tgt_pt);
	xf.grow(c);
}

IC void get_cam_oob(Fvector& bc, Fvector& bd, Fmatrix33& mat, const Fmatrix& xform, const SRotation& r_torso,
                    float alpha, float radius, float c)
{
	get_box_mat(mat, alpha, r_torso);
	Fbox xf;
	get_q_box(xf, c, alpha, radius);
	xf.xform(Fbox().set(xf), xform);
	// query
	xf.get_CD(bc, bd);
}

IC void get_cam_oob(Fvector& bd, Fmatrix& mat, const Fmatrix& xform, const SRotation& r_torso, float alpha,
                    float radius, float c)
{
	Fmatrix33 mat3;
	Fvector bc;
	get_cam_oob(bc, bd, mat3, xform, r_torso, alpha, radius, c);
	mat.set(Fidentity);
	mat.i.set(mat3.i);
	mat.j.set(mat3.j);
	mat.k.set(mat3.k);
	mat.c.set(bc);
}

void CActor::cam_Lookout(const Fmatrix& xform, float camera_height)
{
	if (!fis_zero(r_torso_tgt_roll))
	{
		float w, h;
		float c = viewport_near(w, h);
		w /= 2.f;
		h /= 2.f;
		float alpha = r_torso_tgt_roll / 2.f;
		float radius = camera_height * 0.5f;
		// init valid angle
		float valid_angle = alpha;
		Fvector bc, bd;
		Fmatrix33 mat;
		get_cam_oob(bc, bd, mat, xform, r_torso, alpha, radius, c);

		/*
		xrXRC				xrc			;
		xrc.box_options		(0)			;
		xrc.box_query		(Level().ObjectSpace.GetStaticModel(), bc, bd)		;
		u32 tri_count		= xrc.r_count();

		*/
		//if (tri_count)		
		{
			float da = 0.f;
			BOOL bIntersect = FALSE;
			Fvector ext = {w, h,VIEWPORT_NEAR / 2};
			Fvector pt;
			calc_gl_point(pt, xform, radius, alpha);
			if (test_point(pt, mat, ext, this))
			{
				da = PI / 1000.f;
				if (!fis_zero(r_torso.roll))
					da *= r_torso.roll / _abs(r_torso.roll);
				float angle = 0.f;
				for (; _abs(angle) < _abs(alpha); angle += da)
				{
					Fvector pt;
					calc_gl_point(pt, xform, radius, angle);
					if (test_point(pt, mat, ext, this))
					{
						bIntersect = TRUE;
						break;
					}
				}
				valid_angle = bIntersect ? angle : alpha;
			}
		}
		r_torso.roll = valid_angle * 2.f;
		r_torso_tgt_roll = r_torso.roll;
	}
	else
	{
		r_torso_tgt_roll = 0.f;
		r_torso.roll = 0.f;
	}
}
#ifdef	DEBUG
BOOL ik_cam_shift = true;
float ik_cam_shift_tolerance = 0.2f;
float ik_cam_shift_speed = 0.01f;
#else
static const BOOL ik_cam_shift = true;
static const float ik_cam_shift_tolerance = 0.2f;
static const float ik_cam_shift_speed = 0.01f;
#endif

BOOL firstPersonDeath = TRUE;
float offsetH = 0;
float offsetP = 0;
float offsetB = 0;
float offsetX = 0;
float offsetY = 0;
float offsetZ = 0;
float viewportNearOffset = 0;
float firstPersonDeathHeadScale = 3.f;

namespace
{
	float underFireWorldTarget = 0.f;
	float underFireHudTarget = 0.f;
	float underFireWorld = 0.f;
	float underFireHud = 0.f;
	u32 underFireLastUpdate = 0;

	float approach_under_fire_lens(float current, float target, float dt, float response)
	{
		return current + (target - current) * (1.f - std::exp(-dt / response));
	}
}

void set_under_fire_lens(float world, float hands)
{
	underFireWorldTarget = std::isfinite(world) ? std::clamp(world, 0.f, 0.20f) : 0.f;
	underFireHudTarget = std::isfinite(hands) ? std::clamp(hands, 0.f, 0.12f) : 0.f;
	underFireLastUpdate = Device.dwTimeGlobal;
}

void CActor::cam_Update(float dt, float fFOV)
{
	m_bodycam_footstep_offset.set(0.f, 0.f, 0.f);
	if (m_holder) return;

	// HUD FOV Update
	if (this == Level().CurrentControlEntity())
	{
		if (eacFirstEye == cam_active)
		{
			CHudItem* pItem = smart_cast<CHudItem*>(inventory().ActiveItem());
			CHudItem* pDevice = smart_cast<CHudItem*>(inventory().ItemFromSlot(DETECTOR_SLOT));

			if (pItem && pItem->IsAttachedToHUD() && pDevice && pDevice->IsAttachedToHUD())
				psHUD_FOV = fminf(pItem->GetHudFov(), pDevice->GetHudFov());
			else if (pItem && pItem->IsAttachedToHUD())
				psHUD_FOV = pItem->GetHudFov();
			else if (pDevice && pDevice->IsAttachedToHUD())
				psHUD_FOV = pDevice->GetHudFov();
			else
				psHUD_FOV = psHUD_FOV_def;

			const bool fresh = g_Alive() && Device.dwTimeGlobal - underFireLastUpdate < 300;
			const float worldTarget = fresh ? underFireWorldTarget : 0.f;
			const float hudTarget = fresh ? underFireHudTarget : 0.f;
			underFireWorld = approach_under_fire_lens(underFireWorld, worldTarget, dt,
				worldTarget > underFireWorld ? 0.10f : 0.17f);
			underFireHud = approach_under_fire_lens(underFireHud, hudTarget, dt,
				hudTarget > underFireHud ? 0.12f : 0.18f);
			if (g_Alive() && !IsZoomAimingMode())
			{
				fFOV *= 1.f - underFireWorld;
				psHUD_FOV *= 1.f - underFireHud;
			}
		}
		else
		{
			psHUD_FOV = psHUD_FOV_def;
			underFireWorld = underFireHud = 0.f;
		}
	}

	if (cam_freelook != eflDisabled && cam_active != eacFreeLook)
		camUpdateFreelook(dt);

	if ((mstate_real & mcClimb) && (cam_active != eacFreeLook))
	{
		if (cam_freelook != eflDisabled)
			cam_UnsetFreelook();
		camUpdateLadder(dt);
	}
		
	on_weapon_shot_update();
	float y_shift = 0;

	if (GamePersistent().GameType() != eGameIDSingle && ik_cam_shift && character_physics_support() &&
		character_physics_support()->ik_controller())
	{
		y_shift = character_physics_support()->ik_controller()->Shift();
		float cam_smooth_k = 1.f;
		if (_abs(y_shift - current_ik_cam_shift) > ik_cam_shift_tolerance)
		{
			cam_smooth_k = 1.f - ik_cam_shift_speed * dt / 0.01f;
		}

		if (_abs(y_shift) < ik_cam_shift_tolerance / 2.f)
			cam_smooth_k = 1.f - ik_cam_shift_speed * 1.f / 0.01f * dt;
		clamp(cam_smooth_k, 0.f, 1.f);
		current_ik_cam_shift = cam_smooth_k * current_ik_cam_shift + y_shift * (1.f - cam_smooth_k);
	}
	else
		current_ik_cam_shift = 0;

	// Alex ADD: smooth crouch fix
	float HeightInterpolationSpeed = 4.f;

	if (CurrentHeight < 0.0f)
		CurrentHeight = CameraHeight();

	if (CurrentHeight != CameraHeight())
	{
		CurrentHeight = (CurrentHeight * (1.0f - HeightInterpolationSpeed * dt)) + (CameraHeight() *
			HeightInterpolationSpeed * dt);
	}

	Fvector point = {0, CurrentHeight + current_ik_cam_shift, 0};
	Fvector dangle = {0, 0, 0};
	Fmatrix xform;
	xform.setXYZ(0, r_torso.yaw, 0);
	xform.translate_over(XFORM().c);

	// lookout
	if (this == Level().CurrentControlEntity())
		cam_Lookout(xform, point.y);


	if (!fis_zero(r_torso.roll))
	{
		float radius = point.y * 0.5f;
		float valid_angle = r_torso.roll / 2.f;
		calc_point(point, radius, 0, valid_angle);
		dangle.z = (PI_DIV_2 - ((PI + valid_angle) / 2));
	}

	float flCurrentPlayerY = xform.c.y;

	// Smooth out stair step ups
	if ((character_physics_support()->movement()->Environment() == CPHMovementControl::peOnGround) && (flCurrentPlayerY
		- fPrevCamPos > 0))
	{
		fPrevCamPos += dt * 1.5f;
		if (fPrevCamPos > flCurrentPlayerY)
			fPrevCamPos = flCurrentPlayerY;
		if (flCurrentPlayerY - fPrevCamPos > 0.2f)
			fPrevCamPos = flCurrentPlayerY - 0.2f;
		point.y += fPrevCamPos - flCurrentPlayerY;
	}
	else
	{
		fPrevCamPos = flCurrentPlayerY;
	}

	float _viewport_near = VIEWPORT_NEAR;
	// calc point
	xform.transform_tiny(point);

	CCameraBase* C = cam_Active();

	C->Update(point, dangle);
	C->f_fov = fFOV;

	if (eacFirstEye != cam_active)
	{
		cameras[eacFirstEye]->Update(point, dangle);
		cameras[eacFirstEye]->f_fov = fFOV;
	}
	if (Level().CurrentEntity() == this)
	{
		collide_camera(*cameras[eacFirstEye], _viewport_near, this);
	}

    static bool firstPersonDeathDied = false;
	if (cam_active == eacFirstEye) {
        bool firstPersonDeathDiedNow = firstPersonDeath && !g_Alive() && m_FPCam;
		if (firstPersonDeathDiedNow) {
            if (firstPersonDeathDied != firstPersonDeathDiedNow)
            {
                if (m_pPhysicsShell)
                {
                    auto head = m_pPhysicsShell->get_Element("bip01_head");
                    if (head)
                        head->SetScale(firstPersonDeathHeadScale);
                }
            }
			IKinematics* k = Visual()->dcast_PKinematics();

			// Get eye bone position
			CBoneInstance& eyeBone = k->LL_GetBoneInstance(m_eye_right);
			Fmatrix matrix = Fidentity;
			matrix.mul_43(XFORM(), eyeBone.mTransform);
			Fvector camPos = (matrix.c);

			// Get head bone direction, works better for first person death
			CBoneInstance& headBone = k->LL_GetBoneInstance(m_head);
			Fmatrix matrixDir = Fidentity;
			Fvector camDir;
			matrixDir.mul_43(XFORM(), headBone.mTransform);
			matrixDir.getHPB(camDir);

			// Adjust camera direction
			Fvector adjustedCamDir;
			adjustedCamDir.set(camDir).setHP(
				camDir.x + deg2rad(8.f) + deg2rad(offsetH),
				camDir.y - deg2rad(20.f) + deg2rad(offsetP)
			);
			camDir.set(
				adjustedCamDir.getH(),
				adjustedCamDir.getP(),
				camDir.z + deg2rad(90.f) + deg2rad(offsetB)
			);
			if (camDir.x < 0) {
				camDir.x = PI_MUL_2 + camDir.x;
			}

			Fvector dir, dirUp, dirRight;
			dir.setHP(camDir.x, camDir.y);
			Fvector::generate_orthonormal_basis_normalized(dir, dirUp, dirRight);

			camPos.mad(dir, -0.04 + offsetZ);
			camPos.mad(dirUp, offsetY);
			camPos.mad(dirRight, -0.01 + offsetX);

			m_FPCam->m_HPB.set(camDir);
			m_FPCam->m_Position.set(camPos);
			_viewport_near = VIEWPORT_NEAR - 0.08 + viewportNearOffset;
			//Cameras().ApplyDevice(_viewport_near);
		}
        firstPersonDeathDied = firstPersonDeathDiedNow;
	}

	//Alundaio -psp always
	//if( psActorFlags.test(AF_PSP) )
	//{
	Cameras().UpdateFromCamera(C);
	//}else
	//{
	//	Cameras().UpdateFromCamera			(cameras[eacFirstEye]);
	//}
	//-Alundaio

	fCurAVelocity = vPrevCamDir.sub(cameras[eacFirstEye]->vDirection).magnitude() / Device.fTimeDelta;
	vPrevCamDir = cameras[eacFirstEye]->vDirection;

	// Высчитываем разницу между предыдущим и текущим Yaw \ Pitch от 1-го лица //--#SM+ Begin#--
	float& cam_yaw_cur = cameras[eacFirstEye]->yaw;
	float& cam_pitch_cur = cameras[eacFirstEye]->pitch;

	static bool freelook_last_frame;
	static float cam_yaw_prev = cam_yaw_cur;
	static float cam_pitch_prev = cam_pitch_cur;

	fFPCamYawMagnitude = freelook_last_frame ? 0.f : (1.f - freelook_cam_control) * (angle_difference_signed(cam_yaw_prev, cam_yaw_cur) / Device.fTimeDelta); // L+ / R-
	fFPCamPitchMagnitude = freelook_last_frame ? 0.f : (1.f - freelook_cam_control) * (angle_difference_signed(cam_pitch_prev, cam_pitch_cur) / Device.fTimeDelta); //U+ / D-

	freelook_last_frame = cam_freelook == eflDisabling;
	cam_yaw_prev = cam_yaw_cur;
	cam_pitch_prev = cam_pitch_cur;
	//--#SM+ End#--

#ifdef DEBUG
	if( dbg_draw_camera_collision )
	{
		dbg_draw_viewport( *cameras[eacFirstEye], _viewport_near );
		dbg_draw_viewport( Cameras(), _viewport_near );
	}
#endif

	if (Level().CurrentEntity() == this)
	{
		Level().Cameras().UpdateFromCamera(C);
		if (eacFirstEye != cam_active || Level().Cameras().GetCamEffector(cefDemo))
			return;
		auto& snapshot = m_first_person_snapshot;
		snapshot.aimFrame = Device.dwFrame;
		snapshot.aim.set(C->Right(), C->vNormal, C->vDirection, C->vPosition);
		const bool scope_active = Device.m_SecondViewport.IsSVPActive();
		const bool pip_ads = Device.IsTruePipAdsActive();
		const bool legacy_scope = scope_active && !pip_ads;
		extern int g_svp_world_cam_fx;
		if (!scope_active || (legacy_scope && g_bodycam_classic) || (pip_ads && g_svp_world_cam_fx))
		{
			Cameras().ApplyDevice(_viewport_near);
			if (legacy_scope && Device.m_SecondViewport.IsSVPFrame())
			{
				m_bodycam_svp_elapsed += dt;
				return;
			}
			snapshot.cameraFrame = Device.dwFrame;
			snapshot.base.set(Device.mInvView);
			if (g_bodycam_classic)
				UpdateClassicBodycam(*C, dt + m_bodycam_svp_elapsed);
			m_bodycam_svp_elapsed = 0.f;
			snapshot.visual.set(Device.mInvView);
		}
		else
		{
			m_bodycam_svp_elapsed = 0.f;
			if (pip_ads)
				Cameras().ApplyPP();
		}
	}
}

bool CActor::ClassicBodycamAdsAim(Fvector& direction) const
{
	if (!g_bodycam_classic || !m_classic_bodycam_ads || cam_active != eacFirstEye ||
		Device.dwFrame - m_classic_bodycam_frame > (m_bodycam_svp_elapsed > 0.f ? 2u : 1u))
		return false;
	direction = m_classic_bodycam_ads_direction;
	return true;
}

namespace
{
	bool ClassicFreeAimAllowed(CWeapon* weapon)
	{
		return !g_bodycam_classic_weapon_only || (weapon && weapon->IsAttachedToHUD()
			&& !weapon->cast_weapon_binoculars() && xr_strcmp(weapon->cNameSect().c_str(), "rw_emptyhands") != 0);
	}

	// Input outside the window keeps its usual gain, including the remainder of a step that exits it.
	float ScaleFreeAimTravel(float travel, float enter, float exit, float gain)
	{
		enter = _max(0.f, enter);
		if (exit <= enter || travel <= enter)
			return travel;
		const float input_inside = _min(travel - enter, (exit - enter) / gain);
		return travel + (gain - 1.f) * input_inside;
	}

	float ScaleFreeAimAxis(float motion, float offset, float limit, float gain)
	{
		if (limit <= EPS_S || motion == 0.f)
			return motion;
		const float along_motion = motion > 0.f ? offset : -offset;
		const float travel = ScaleFreeAimTravel(_abs(motion), -limit - along_motion, limit - along_motion, gain);
		return std::copysign(travel, motion);
	}

	float FreeAimSweepStep(float half_width, float dt)
	{
		constexpr float crossing_seconds = 0.20f;
		const float speed = _max(deg2rad(20.f), 2.f * half_width / crossing_seconds);
		return speed * g_bodycam_classic_aim_sensitivity * dt;
	}

    float AdsAlignmentWeight(float entry_zoom, float zoom)
    {
        if (zoom >= 1.f)
            return 0.f;
        const float span = 1.f - entry_zoom;
        if (span <= EPS_S)
            return 0.f;
        const float t = std::clamp((zoom - entry_zoom) / span, 0.f, 1.f);
        return 1.f - t * t * (3.f - 2.f * t);
    }

	float AdvanceAdsFreeAimLag(float current, float wanted, float limit, float dt)
	{
		current = std::clamp(current, -limit, limit);
		const float step = FreeAimSweepStep(limit, dt);
		return current + std::clamp(wanted - current, -step, step);
	}
}

void CActor::ScaleClassicBodycamInput(const CCameraBase& camera, float& yaw, float& pitch) const
{
	const float gain = g_bodycam_classic_aim_sensitivity;
	if (!g_bodycam_classic || gain == 1.f || cam_active != eacFirstEye || cam_freelook != eflDisabled ||
		!g_Alive() || (mstate_real & mcClimb) || Device.Paused() ||
		Device.dwFrame - m_classic_bodycam_frame > (m_bodycam_svp_elapsed > 0.f ? 2u : 1u) || camera.m_Flags.test(CCameraBase::flRelativeLink))
		return;

	auto* weapon = smart_cast<CWeapon*>(inventory().ActiveItem());
	if (!weapon || !weapon->IsAttachedToHUD() || !ClassicFreeAimAllowed(weapon))
		return;
	const bool aiming = weapon->IsZoomed() || weapon->GetZRotatingFactor() > EPS_S;
	if (aiming != m_classic_bodycam_ads)
		return;

	const float x = angle_difference_signed(camera.yaw, m_classic_bodycam_input_center.x);
	const float y = camera.pitch - m_classic_bodycam_input_center.y;
	if (aiming)
	{
		yaw = ScaleFreeAimAxis(yaw, x, m_classic_bodycam_ads_limits.x, gain);
		pitch = ScaleFreeAimAxis(pitch, y, m_classic_bodycam_ads_limits.y, gain);
		return;
	}

	const float radius = deg2rad(_min(g_bodycam_classic_deadzone, g_bodycam_classic_max_lag));
	const float travel = std::hypot(yaw, pitch);
	if (radius <= EPS_S || travel <= EPS_S)
		return;

	// Intersect this mouse step with the circular hip-fire dead zone.
	const float ux = yaw / travel, uy = pitch / travel;
	const float perpendicular = x * uy - y * ux;
	const float chord = radius * radius - perpendicular * perpendicular;
	if (chord <= 0.f)
		return;
	const float center = -(x * ux + y * uy);
	const float half_chord = _sqrt(chord);
	const float scale = ScaleFreeAimTravel(travel, center - half_chord, center + half_chord, gain) / travel;
	yaw *= scale;
	pitch *= scale;
}

void CActor::UpdateClassicBodycam(const CCameraBase& camera, float dt)
{
	const bool was_ads = m_classic_bodycam_ads;
    const bool was_aligning = m_classic_bodycam_ads_aligning;
    m_classic_bodycam_ads_aligning = false;
	m_classic_bodycam_ads = false;
	auto* weapon = smart_cast<CWeapon*>(inventory().ActiveItem());
	const bool free_aim = ClassicFreeAimAllowed(weapon);
	const float zoom = weapon ? weapon->GetZRotatingFactor() : 0.f;
	const bool aiming = free_aim && weapon && (weapon->IsZoomed() || zoom > EPS_S);
	const bool ads_enabled = aiming && (g_bodycam_classic_ads_yaw > 0.f || g_bodycam_classic_ads_pitch > 0.f)
		&& weapon->IsAttachedToHUD() && !weapon->ZoomTexture();
	if (!g_Alive() || cam_freelook != eflDisabled || (mstate_real & mcClimb) || Device.Paused())
	{
		m_classic_bodycam.Reset();
		m_bodycam_footstep.Reset();
		return;
	}

	float yaw, pitch;
	camera.vDirection.getHP(yaw, pitch);
	const u32 frameGap = Device.dwFrame - m_classic_bodycam_frame;
	const bool consecutive = frameGap == 1 || (frameGap == 2 && m_bodycam_svp_elapsed > 0.f);
	if (!consecutive || dt <= 0.f || dt > BodycamReference::kClassicMaxFrameSeconds)
	{
		m_classic_bodycam.Reset();
		m_bodycam_footstep.Reset();
		m_classic_bodycam_target.set(yaw, pitch);
		m_classic_bodycam_lag.set(0.f, 0.f);
	}
	m_classic_bodycam_frame = Device.dwFrame;

	// A zero lag limit keeps camera roll active without separating the view from the aim.
	const float max_lag = free_aim ? deg2rad(g_bodycam_classic_max_lag) : 0.f;
	float display_roll;
    if (aiming && !ads_enabled && weapon->IsZoomed())
    {
        // Enter from the displayed pose. Lowering returns to hip follow from that same pose.
        if (!was_aligning || !consecutive || dt <= 0.f || dt > BodycamReference::kClassicMaxFrameSeconds)
        {
            m_classic_bodycam_ads_entry_lag = m_classic_bodycam_lag;
            m_classic_bodycam_ads_entry_zoom = std::clamp(zoom, 0.f, 1.f);
            m_classic_bodycam_ads_entry_roll = float(m_classic_bodycam.State().displayRoll);
        }
        const float weight = AdsAlignmentWeight(m_classic_bodycam_ads_entry_zoom, zoom);
        m_classic_bodycam_lag.set(m_classic_bodycam_ads_entry_lag.x * weight,
            m_classic_bodycam_ads_entry_lag.y * weight);
        m_classic_bodycam_target.set(yaw, pitch);
        display_roll = m_classic_bodycam_ads_entry_roll * weight;
        m_classic_bodycam_ads_aligning = true;
    }
    else if (ads_enabled)
    {
		if (!was_ads)
			m_classic_bodycam_target.set(yaw + m_classic_bodycam_lag.x, pitch + m_classic_bodycam_lag.y);

		// Keep the view inside the shrinking ADS window throughout the raise animation.
		const float blend = weapon->IsZoomed() ? std::clamp(zoom, 0.f, 1.f) : 1.f;
		const float yaw_limit = _lerp(max_lag, deg2rad(g_bodycam_classic_ads_yaw), blend);
		const float pitch_limit = _lerp(max_lag, deg2rad(g_bodycam_classic_ads_pitch), blend);
		m_classic_bodycam_ads_limits.set(yaw_limit, pitch_limit);
		const float wanted_yaw = std::clamp(angle_difference_signed(m_classic_bodycam_target.x, yaw), -yaw_limit, yaw_limit);
		const float wanted_pitch = std::clamp(m_classic_bodycam_target.y - pitch, -pitch_limit, pitch_limit);
		m_classic_bodycam_target.set(yaw + wanted_yaw, pitch + wanted_pitch);

		// Keep the input window anchored independently of the displayed HUD sweep.
		m_classic_bodycam_lag.set(
			AdvanceAdsFreeAimLag(m_classic_bodycam_lag.x, wanted_yaw, yaw_limit, dt),
			AdvanceAdsFreeAimLag(m_classic_bodycam_lag.y, wanted_pitch, pitch_limit, dt));
		display_roll = float(m_classic_bodycam.State().displayRoll) * (1.f - blend);
		m_classic_bodycam_ads_direction = Device.vCameraDirection;
		m_classic_bodycam_ads = true;
	}
	else
	{
		if ((was_ads || was_aligning) && consecutive)
		{
			m_classic_bodycam_target.set(yaw, pitch);
			m_classic_bodycam.Seed(yaw, pitch, yaw + m_classic_bodycam_lag.x, pitch + m_classic_bodycam_lag.y);
		}
		const Fvector2 previous_lag = m_classic_bodycam_lag;
		UpdateClassicBodycamHip(yaw, pitch, dt, max_lag);
		if (!free_aim)
		{
			// Keep the displayed view continuous when the weapon leaves the HUD.
			const float retention = expf(-6.f * dt);
			m_classic_bodycam_lag.set(previous_lag.x * retention, previous_lag.y * retention);
			m_classic_bodycam_target.set(yaw, pitch);
			m_classic_bodycam.Seed(yaw, pitch, yaw + m_classic_bodycam_lag.x, pitch + m_classic_bodycam_lag.y);
		}
		display_roll = float(m_classic_bodycam.State().displayRoll);
	}

	// Mouse commands use the opposite angular sign from the first-eye world direction.
	m_classic_bodycam_input_center.set(camera.yaw + angle_difference_signed(yaw, m_classic_bodycam_target.x),
		camera.pitch + pitch - m_classic_bodycam_target.y);

	// Compose over the native effectors. The actor and HUD retain the raw aim.
	Fvector zero{}, direction, up, right;
	Fmatrix raw, visual, effectors, inverse, delta, view, roll;
	direction.setHP(yaw, pitch);
	Fvector::generate_orthonormal_basis_normalized(direction, up, right);
	raw.set(right, up, direction, zero);
	direction.setHP(yaw + m_classic_bodycam_lag.x, pitch + m_classic_bodycam_lag.y);
	Fvector::generate_orthonormal_basis_normalized(direction, up, right);
	visual.set(right, up, direction, zero);
	inverse.invert(raw);
	delta.mul_43(inverse, visual);
	Cameras().camera_Matrix(effectors);
	view.mul_43(effectors, delta);
	roll.rotateZ(deg2rad(display_roll * g_bodycam_classic_sway));
	view.mulB_43(roll);

	UpdateBodycamFootstep(yaw, dt, zoom);
	Device.vCameraPosition.add(m_bodycam_footstep_offset);
	Device.vCameraRight.set(view.i);
	Device.vCameraTop.set(view.j);
	Device.vCameraDirection.set(view.k);
	Device.mView.build_camera_dir(Device.vCameraPosition, Device.vCameraDirection, Device.vCameraTop);
	Device.mInvView.invert(Device.mView);
}

void CActor::UpdateBodycamFootstep(float yaw, float dt, float adsBlend)
{
	if (!g_bodycam_classic_footstep || g_bodycam_classic_footstep_strength <= 0.f || dt <= 0.f)
	{
		m_bodycam_footstep.Reset();
		return;
	}

	const auto& velocity = character_physics_support()->movement()->GetVelocity();
	Fvector forward, right;
	forward.setHP(yaw, 0.f);
	right.set(forward.z, 0.f, -forward.x);

	BodycamReference::FootstepCameraInput step;
	step.dt = dt;
	step.speed = std::hypot(velocity.x, velocity.z);
	step.forward = velocity.dotproduct(forward);
	step.right = velocity.dotproduct(right);
	step.sprinting = (mstate_real & mcSprint) != 0;
	step.grounded = is_on_ground();
	float phase, stride;
	if ((mstate_real & mcAnyMove) && get_stride_phase(phase, stride))
		step.footPhase = phase;
	const float scale = g_bodycam_classic_footstep_strength *
		_lerp(1.f, g_bodycam_classic_footstep_ads, std::clamp(adsBlend, 0.f, 1.f));
	step.bobScale = step.postureScale = step.lungeScale = scale;
	const auto& offset = m_bodycam_footstep.Update(step).offset;
	m_bodycam_footstep_offset.mad(right, float(offset[0]));
	m_bodycam_footstep_offset.y += float(offset[1]);
	m_bodycam_footstep_offset.mad(forward, float(offset[2]));

	const float length = m_bodycam_footstep_offset.magnitude();
	if (length > EPS_S)
	{
		Fvector direction;
		direction.div(m_bodycam_footstep_offset, length);
		collide::rq_result hit;
		constexpr float clearance = 0.02f;
		if (Level().ObjectSpace.RayPick(Device.vCameraPosition, direction, length + clearance,
			collide::rqtStatic, hit, this))
			m_bodycam_footstep_offset.mul(std::clamp((hit.range - clearance) / length, 0.f, 1.f));
	}
}

void CActor::UpdateBodycamSprint(float dt)
{
	auto* weapon = smart_cast<CWeapon*>(inventory().ActiveItem());
	if (!g_bodycam_classic || !g_bodycam_classic_sprint || !g_Alive() || m_holder ||
		cam_active != eacFirstEye || cam_freelook != eflDisabled || Device.Paused() ||
		(mstate_real & mcClimb) || !weapon || !weapon->IsAttachedToHUD() ||
		weapon->cast_weapon_binoculars() || xr_strcmp(weapon->cNameSect().c_str(), "rw_emptyhands") == 0 ||
		weapon->IsZoomed() || weapon->GetZRotatingFactor() > EPS_S || weapon->IsPending() ||
		weapon->GetState() != CWeapon::eIdle || is_safemode() || g_player_hud->script_anim_part != u8(-1))
	{
		m_bodycam_sprint_weapon = u16(-1);
		m_bodycam_sprint_progress = m_bodycam_sprint_lowering = 0.f;
		m_bodycam_sprint_bob.Reset();
		return;
	}
	if (m_bodycam_sprint_weapon != weapon->ID() || Device.dwFrame - m_bodycam_sprint_frame > 1)
	{
		m_bodycam_sprint_progress = 0.f;
		m_bodycam_sprint_bob.Reset();
	}
	m_bodycam_sprint_weapon = weapon->ID();
	m_bodycam_sprint_frame = Device.dwFrame;

	const bool sprinting = (mstate_real & mcSprint) && is_on_ground();
	const float step = std::clamp(dt, 0.f, 0.1f) / (sprinting ? 0.26f : 0.18f);
	m_bodycam_sprint_progress = std::clamp(m_bodycam_sprint_progress + (sprinting ? step : -step), 0.f, 1.f);
	const float progress = m_bodycam_sprint_progress;
	m_bodycam_sprint_lowering = g_bodycam_classic_sprint_lower * progress * progress * (3.f - 2.f * progress);

	BodycamReference::SprintBobInput bob;
	bob.frame = Device.dwFrame;
	bob.dt = dt;
	bob.starting = sprinting && progress < 1.f && g_bodycam_classic_sprint_bob > 0.f;
	bob.scale = g_bodycam_classic_sprint_bob;
	const auto& velocity = character_physics_support()->movement()->GetVelocity();
	bob.speed = std::hypot(velocity.x, velocity.z);
	float phase, stride;
	if ((mstate_real & mcAnyMove) && get_stride_phase(phase, stride))
	{
		bob.footPhase = phase;
		bob.strideSeconds = stride;
	}
	m_bodycam_sprint_bob.Update(bob);
}

bool CActor::GetBodycamSprintOffset(u16 weapon, Fvector& position, Fvector& rotation) const
{
	if (weapon == u16(-1) || m_bodycam_sprint_weapon != weapon || m_bodycam_sprint_frame != Device.dwFrame)
		return false;

	const auto& bob = m_bodycam_sprint_bob.Output();
	if (m_bodycam_sprint_lowering <= 0.f && !bob.active)
		return false;
	position.mul(m_bodycam_sprint_lowering);
	rotation.mul(m_bodycam_sprint_lowering);
	position.add(Fvector().set(float(bob.offset[0]), float(bob.offset[1]), float(bob.offset[2])));
	rotation.add(Fvector().set(deg2rad(float(bob.rotation[0])), deg2rad(float(bob.rotation[1])),
		deg2rad(float(bob.rotation[2]))));
	return true;
}

void CActor::UpdateClassicBodycamHip(float yaw, float pitch, float dt, float max_lag)
{
	const float deadzone = _min(deg2rad(g_bodycam_classic_deadzone), max_lag);
	const float target_yaw_delta = angle_difference_signed(yaw, m_classic_bodycam_target.x);
	const float target_pitch_delta = pitch - m_classic_bodycam_target.y;
	const float target_delta = std::hypot(target_yaw_delta, target_pitch_delta);
	if (target_delta > deadzone)
	{
		const float blend = deadzone / target_delta;
		m_classic_bodycam_target.set(yaw - target_yaw_delta * blend, pitch - target_pitch_delta * blend);
	}

	BodycamReference::ClassicFollowInput input;
	input.yaw = m_classic_bodycam_target.x;
	input.pitch = m_classic_bodycam_target.y;
	input.dt = dt;
	input.enabled = true;
	input.strafe = ((mstate_real & mcRStrafe) != 0) - ((mstate_real & mcLStrafe) != 0);
	input.leaningPressed = (mstate_real & mcLookout) != 0;
	const auto& velocity = character_physics_support()->movement()->GetVelocity();
	input.speedMetres = std::hypot(velocity.x, velocity.z);
	const auto follow = m_classic_bodycam.Update(input);
	if (!follow.ownsFollow)
	{
		m_classic_bodycam_lag.set(0.f, 0.f);
		return;
	}

	const float lag_yaw = angle_difference_signed(float(follow.cameraYaw), yaw);
	const float lag_pitch = float(follow.cameraPitch) - pitch;
	const float lag = std::hypot(lag_yaw, lag_pitch);
	const float lag_scale = lag > max_lag ? max_lag / lag : 1.f;
	const float wanted_yaw = lag_yaw * lag_scale;
	const float wanted_pitch = lag_pitch * lag_scale;
	if (deadzone > EPS_S)
	{
		// Limit how fast the HUD can cross the free zone while the camera catches up.
		const float max_step = FreeAimSweepStep(deadzone, dt);
		const float delta_yaw = wanted_yaw - m_classic_bodycam_lag.x;
		const float delta_pitch = wanted_pitch - m_classic_bodycam_lag.y;
		const float delta = std::hypot(delta_yaw, delta_pitch);
		const float step = delta > max_step ? max_step / delta : 1.f;
		m_classic_bodycam_lag.x += delta_yaw * step;
		m_classic_bodycam_lag.y += delta_pitch * step;

		// A change to the console limit still applies on the next frame.
		const float applied_lag = std::hypot(m_classic_bodycam_lag.x, m_classic_bodycam_lag.y);
		if (applied_lag > max_lag)
			m_classic_bodycam_lag.mul(max_lag / applied_lag);
	}
	else
		m_classic_bodycam_lag.set(wanted_yaw, wanted_pitch);
}

// shot effector stuff
void CActor::update_camera(CCameraShotEffector* effector)
{
	if (!effector) return;
	//	if (Level().CurrentViewEntity() != this) return;

	CCameraBase* pACam = cam_Active();
	if (!pACam) return;

	if (pACam->bClampPitch)
	{
		while (pACam->pitch < pACam->lim_pitch[0])
			pACam->pitch += PI_MUL_2;
		while (pACam->pitch > pACam->lim_pitch[1])
			pACam->pitch -= PI_MUL_2;
	}

	effector->ChangeHP(&(pACam->pitch), &(pACam->yaw));

	if (pACam->bClampYaw) clamp(pACam->yaw, pACam->lim_yaw[0], pACam->lim_yaw[1]);
	if (pACam->bClampPitch) clamp(pACam->pitch, pACam->lim_pitch[0], pACam->lim_pitch[1]);

	if (effector && !effector->IsActive())
	{
		Cameras().RemoveCamEffector(eCEShot);
	}
}


#ifdef DEBUG
void dbg_draw_frustum (float FOV, float _FAR, float A, Fvector &P, Fvector &D, Fvector &U);
extern	Flags32	dbg_net_Draw_Flags;
extern	BOOL g_bDrawBulletHit;

void CActor::OnRender	()
{
#ifdef DEBUG
	if (inventory().ActiveItem())
		inventory().ActiveItem()->OnRender();
#endif
	if (!bDebug)				return;

	if ((dbg_net_Draw_Flags.is_any(dbg_draw_actor_phys)))
		character_physics_support()->movement()->dbg_Draw	();

	

	OnRender_Network();

	inherited::OnRender();
}
#endif

// Publish final item transforms after the HUD has applied animations and near-wall offsets.
void CActor::CaptureFirstPersonHud()
{
	auto& snapshot = m_first_person_snapshot;
	if (snapshot.hudUpdatedFrame != Device.dwFrame || cam_active != eacFirstEye || !g_Alive())
		return;
	snapshot.hudFrame = Device.dwFrame;
	snapshot.hudHandsVisible = g_player_hud->HasRenderableHands();
	for (u16 hand = 0; hand < 2; ++hand)
		snapshot.hudRoot[hand].set(g_player_hud->HudRenderRoot(hand));
	for (u16 slot = 0; slot < 3; ++slot)
	{
		const auto* item = g_player_hud->attached_item(slot);
		snapshot.hudAttachment[slot] = item;
		snapshot.hudOwner[slot] = item ? item->m_parent_hud_item : nullptr;
		if (snapshot.hudOwner[slot])
			snapshot.hudItem[slot].set(g_player_hud->HudRenderItem(slot));
	}
}

bool CActor::GetFirstPersonPose(LPCSTR source, int slot, Fmatrix& transform, u32& frame) const
{
	const auto& snapshot = m_first_person_snapshot;
	if (slot == -1)
	{
		if (!xr_strcmp(source, "camera_aim"))
		{
			if (Device.dwFrame - snapshot.aimFrame > 1)
				return false;
			transform.set(snapshot.aim);
			frame = snapshot.aimFrame;
			return true;
		}
		if (snapshot.cameraFrame != Device.dwFrame)
			return false;
		if (!xr_strcmp(source, "camera_base"))
			transform.set(snapshot.base);
		else if (!xr_strcmp(source, "camera_visual"))
			transform.set(snapshot.visual);
		else
			return false;
		frame = snapshot.cameraFrame;
		return true;
	}
	if (slot < 0 || slot >= 3 || snapshot.hudFrame != Device.dwFrame || !g_player_hud)
		return false;

	if (slot < 2 && !xr_strcmp(source, "hud_root") && snapshot.hudHandsVisible)
		transform.set(snapshot.hudRoot[slot]);
	else if (!xr_strcmp(source, "hud_item"))
	{
		const auto* item = g_player_hud->attached_item(u16(slot));
		if (!item || item != snapshot.hudAttachment[slot] || !snapshot.hudOwner[slot] ||
			item->m_parent_hud_item != snapshot.hudOwner[slot])
			return false;
		transform.set(snapshot.hudItem[slot]);
	}
	else
		return false;
	frame = snapshot.hudFrame;
	return true;
}
