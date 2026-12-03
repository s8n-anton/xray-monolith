#include "stdafx.h"

#include "blender_dof.h"

CBlender_dof::CBlender_dof() { description.CLS = 0; }

CBlender_dof::~CBlender_dof()
{
}

void CBlender_dof::Compile(CBlender_Compile& C)
{
	IBlender::Compile(C);

	switch (C.iElement)
	{
	case 0:
		C.r_Pass("stub_screen_space", "depth_of_field", FALSE, FALSE, FALSE);
		C.r_dx10Texture("s_position", r2_RT_P);
		C.r_dx10Texture("s_image", r2_RT_generic0);
		C.r_dx10Texture("s_blur_2", r2_RT_blur_2);		
	
		C.r_dx10Sampler("smp_base");
		C.r_dx10Sampler("smp_nofilter");
		C.r_dx10Sampler("smp_rtlinear");
		C.r_End();
		break;
	case 1:
		C.r_Pass("stub_screen_space", "post_processing", FALSE, FALSE, FALSE);
		C.r_dx10Texture("samplero_pepero", r2_RT_dof);
	
		C.r_dx10Sampler("smp_base");
		C.r_dx10Sampler("smp_nofilter");
		C.r_dx10Sampler("smp_rtlinear");
		C.r_End();
		break;
	case 2:
	{
		string_path path;
		strconcat(sizeof(path), path, ::Render->getShaderPath(), "gra_laser_dof.ps");
		if (!FS.exist("$game_shaders$", path))
			break;
		C.r_Pass("gra_screen", "gra_laser_dof", FALSE, FALSE, FALSE, TRUE, D3DBLEND_ONE, D3DBLEND_ONE);
		C.r_dx10Texture("gra_laser", "$user$dlss_post_color");
		C.r_dx10Texture("gra_position", "$user$gra_post_position");
		const u32 sampler = C.r_dx10Sampler("gra_sampler");
		C.i_dx10Address(sampler, D3DTADDRESS_CLAMP);
		C.i_dx10Filter(sampler, D3DTEXF_LINEAR, D3DTEXF_NONE, D3DTEXF_LINEAR);
		C.r_End();
		break;
	}
	}
}
