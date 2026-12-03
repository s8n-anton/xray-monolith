#include "stdafx.h"

#include "blender_nightvision.h"

CBlender_nightvision::CBlender_nightvision() { description.CLS = 0; }
CBlender_fakescope::CBlender_fakescope() { description.CLS = 0; } //crookr
CBlender_heatvision::CBlender_heatvision() { description.CLS = 0;  } //--DSR-- Heatvision

CBlender_nightvision::~CBlender_nightvision()
{
}

CBlender_fakescope::~CBlender_fakescope() //crookr
{
}

//--DSR-- HeatVision_start
CBlender_heatvision::~CBlender_heatvision()
{
}
//--DSR-- HeatVision_end

void CBlender_nightvision::Compile(CBlender_Compile& C)
{
	IBlender::Compile(C);
	switch (C.iElement)
	{
	case 0: //Dummy shader - because IDK what gonna happen when r2_nightvision will be 0
		C.r_Pass("stub_screen_space", "copy_nomsaa", FALSE, FALSE, FALSE);
		C.r_dx10Texture("s_generic", dlss::Configured() ? "$user$dlss_post_source" : r2_RT_generic0);

		C.r_dx10Sampler("smp_base");
		C.r_dx10Sampler("smp_nofilter");
		C.r_dx10Sampler("smp_rtlinear");
		C.r_End();
		break;
	case 1:	
		C.r_Pass("stub_screen_space", "nightvision_gen_1", FALSE, FALSE, FALSE);
		C.r_dx10Texture("gra_thermal_screen", "$user$gra_thermal_overlay");
		C.r_dx10Texture("s_nvg_laser", "$user$gra_nvg_laser");
		C.r_dx10Texture("s_nvg_scope_mark", "$user$gra_nvg_scope_mark");
		C.r_dx10Texture("s_position", r2_RT_P);	
		C.r_dx10Texture("s_image", dlss::Configured() ? "$user$dlss_post_source" : r2_RT_generic0);
		C.r_dx10Texture("s_bloom_new", r2_RT_pp_bloom);	
		C.r_dx10Texture("s_blur_2", r2_RT_blur_2);
		C.r_dx10Texture("s_blur_4", r2_RT_blur_4);
		C.r_dx10Texture("s_blur_8", r2_RT_blur_8);		

		C.r_dx10Texture("s_heat", r2_RT_heat); //--DSR-- HeatVision

			
		C.r_dx10Sampler("smp_base");
		C.r_dx10Sampler("smp_nofilter");
		C.r_dx10Sampler("smp_rtlinear");
		C.r_End();
		break;	
	case 2:	
		C.r_Pass("stub_screen_space", "nightvision_gen_2", FALSE, FALSE, FALSE);
		C.r_dx10Texture("gra_thermal_screen", "$user$gra_thermal_overlay");
		C.r_dx10Texture("s_nvg_laser", "$user$gra_nvg_laser");
		C.r_dx10Texture("s_nvg_scope_mark", "$user$gra_nvg_scope_mark");
		C.r_dx10Texture("s_position", r2_RT_P);	
		C.r_dx10Texture("s_image", dlss::Configured() ? "$user$dlss_post_source" : r2_RT_generic0);
		C.r_dx10Texture("s_bloom_new", r2_RT_pp_bloom);	
		C.r_dx10Texture("s_blur_2", r2_RT_blur_2);
		C.r_dx10Texture("s_blur_4", r2_RT_blur_4);
		C.r_dx10Texture("s_blur_8", r2_RT_blur_8);		
		
		C.r_dx10Texture("s_heat", r2_RT_heat); //--DSR-- HeatVision

		C.r_dx10Sampler("smp_base");
		C.r_dx10Sampler("smp_nofilter");
		C.r_dx10Sampler("smp_rtlinear");
		C.r_End();
		break;	
	case 3:	
		C.r_Pass("stub_screen_space", "nightvision_gen_3", FALSE, FALSE, FALSE);
		C.r_dx10Texture("gra_thermal_screen", "$user$gra_thermal_overlay");
		C.r_dx10Texture("s_nvg_laser", "$user$gra_nvg_laser");
		C.r_dx10Texture("s_nvg_scope_mark", "$user$gra_nvg_scope_mark");
		C.r_dx10Texture("s_position", r2_RT_P);	
		C.r_dx10Texture("s_image", dlss::Configured() ? "$user$dlss_post_source" : r2_RT_generic0);
		C.r_dx10Texture("s_bloom_new", r2_RT_pp_bloom);	
		C.r_dx10Texture("s_blur_2", r2_RT_blur_2);
		C.r_dx10Texture("s_blur_4", r2_RT_blur_4);
		C.r_dx10Texture("s_blur_8", r2_RT_blur_8);		
		
		C.r_dx10Texture("s_heat", r2_RT_heat); //--DSR-- HeatVision

		C.r_dx10Sampler("smp_base");
		C.r_dx10Sampler("smp_nofilter");
		C.r_dx10Sampler("smp_rtlinear");
		C.r_End();
		break;		
	}
}

void CBlender_fakescope::Compile(CBlender_Compile& C) //crookr
{
	IBlender::Compile(C);

	C.r_Pass("stub_screen_space", "fakescope", FALSE, FALSE, FALSE);
	C.r_dx10Texture("s_position", r2_RT_P);
	C.r_dx10Texture("s_image", dlss::Configured() ? "$user$dlss_post_source" : r2_RT_generic0);
	C.r_dx10Texture("s_bloom_new", r2_RT_pp_bloom);
	C.r_dx10Texture("s_blur_2", r2_RT_blur_2);
	C.r_dx10Texture("s_blur_4", r2_RT_blur_4);
	C.r_dx10Texture("s_blur_8", r2_RT_blur_8);
	//C.r_dx10Texture("s_scope", "wpn\\wpn_crosshair_pso1");
	//C.r_dx10Texture("s_scope", scope_fake_texture);
	C.r_dx10Texture("s_scope", r2_RT_scopert);


	C.r_dx10Sampler("smp_base");
	C.r_dx10Sampler("smp_nofilter");
	C.r_dx10Sampler("smp_rtlinear");
	C.r_End();

}

//--DSR-- HeatVision_start
void CBlender_heatvision::Compile(CBlender_Compile& C) 
{
	IBlender::Compile(C);

	switch (C.iElement)
	{
	case 0: //Dummy shader - because IDK what gonna happen when r2_nightvision will be 0
		C.r_Pass("stub_screen_space", "copy_nomsaa", FALSE, FALSE, FALSE);
		C.r_dx10Texture("s_generic", dlss::Configured() ? "$user$dlss_post_source" : r2_RT_generic0);

		C.r_dx10Sampler("smp_base");
		C.r_dx10Sampler("smp_nofilter");
		C.r_dx10Sampler("smp_rtlinear");
		C.r_End();
		break;
	case 1:
		C.r_Pass("stub_screen_space", "heatvision", FALSE, FALSE, FALSE);
		C.r_dx10Texture("s_position", r2_RT_P);
		C.r_dx10Texture("s_image", dlss::Configured() ? "$user$dlss_post_source" : r2_RT_generic0);
		C.r_dx10Texture("s_bloom_new", r2_RT_pp_bloom);
		C.r_dx10Texture("s_blur_2", r2_RT_blur_2);
		C.r_dx10Texture("s_blur_4", r2_RT_blur_4);
		C.r_dx10Texture("s_blur_8", r2_RT_blur_8);

		C.r_dx10Texture("s_heat", r2_RT_heat); //--DSR-- HeatVision


		C.r_dx10Sampler("smp_base");
		C.r_dx10Sampler("smp_nofilter");
		C.r_dx10Sampler("smp_rtlinear");
		C.r_End();
		break;
	case 2:
	case 3:
	{
		string_path resolved;
		if (!FS.exist(resolved, "$game_shaders$", "r3\\gra_heat_lens.vs") ||
			!FS.exist(resolved, "$game_shaders$", "r3\\gra_heat_lens.ps"))
			break;
		C.r_Pass("gra_heat_lens", "null", "gra_heat_lens", false, C.iElement == 3, FALSE);
		C.r_End();
		break;
	}
	case 4:
	{
		string_path resolved;
		if (!dlss::Configured() || RImplementation.o.dx11_hdr10 ||
			!FS.exist(resolved, "$game_shaders$", "r3\\gra_heat_grade.ps") ||
			!FS.exist(resolved, "$game_shaders$", "r3\\img_corrections.h") ||
			!FS.exist(resolved, "$game_shaders$", "r3\\check_screenspace_LUT.h") ||
			!FS.exist(resolved, "$game_shaders$", "r3\\screenspace_lut.h"))
			break;
		C.r_Pass("gra_screen", "null", "gra_heat_grade", false, FALSE, FALSE);
		C.r_dx10Texture("gra_heat_image", "$user$dlss_post_source");
		C.r_dx10Texture("s_lut_atlas", "shaders\\lut_atlas");
		C.r_dx10Sampler("smp_linear");
		C.r_End();
		break;
	}
	}
}
//--DSR-- HeatVision_end
