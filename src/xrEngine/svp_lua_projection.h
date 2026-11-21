#pragma once

// Geometry of the rendered aperture in normalized main-screen coordinates.
struct SvpLensProjection
{
	Fvector2 center{};
	Fvector2 radius{};
	Fvector2 scale{};
	bool rectangular = false;
};

ENGINE_API void PublishSvpLensProjection(const SvpLensProjection& lens, u32 frame);
ENGINE_API bool ReadSvpLensProjection(SvpLensProjection& lens, u32 frame);
