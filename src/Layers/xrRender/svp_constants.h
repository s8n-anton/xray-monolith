#ifndef svp_constantsH
#define svp_constantsH
#pragma once

#include "../../xrEngine/svp_optic_profile.h"

class CBlender_Compile;

struct SvpOpticInputs
{
	Fvector4 param1;
	Fvector4 param2;
	Fvector4 param3;
	Fvector4 param4;
	Fvector4 mark_color;
	Fvector4 objective_offset;
	float objective_mm;
	int mark;
	int mark_count;
	bool authored_optics;
    SvpOpticProfile profile;

    bool HasElectronicImage() const { return param3.x >= 0.5f; }
    bool HasThermalImage() const { return param3.x >= 1.5f; }
    bool IsThermalDisplayOn() const { return HasThermalImage() && mark < 2; }
    bool IsElectronicDisplayOn() const
    {
        return HasThermalImage() ? IsThermalDisplayOn() : HasElectronicImage() && mark == 0;
    }
    bool CanCaptureReflex() const { return profile.reflex_in_capture || int(param3.y) == int(SvpReticleType::Magnifier); }
    bool IsFlatScreen() const { return int(param3.y) == int(SvpReticleType::FlatScreen); }
    bool IsScreen() const { return IsFlatScreen() || int(param3.y) == int(SvpReticleType::Screen); }
};

SvpOpticInputs ReadSvpOptics();

class SvpOpticFrame
{
public:
	explicit SvpOpticFrame(bool active);
	~SvpOpticFrame();
	SvpOpticFrame(const SvpOpticFrame&) = delete;
	SvpOpticFrame& operator=(const SvpOpticFrame&) = delete;

private:
	SvpOpticInputs values{};
	const SvpOpticInputs* previous;
};

// registers every PiP auto-bound shader constant with its binder, called once from
// CBlender_Compile::SetMapping, a name registered without its binder never binds
void RegisterSvpConstants(CBlender_Compile& dst);

// startup guard, logs the svp binder table health once and flags any null or duplicate
void ValidateSvpConstants();

#endif
