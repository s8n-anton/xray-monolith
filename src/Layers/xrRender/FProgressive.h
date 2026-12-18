// FProgressive.h: interface for the FProgressive class.
//
//////////////////////////////////////////////////////////////////////

#ifndef FProgressiveH
#define FProgressiveH
#pragma once

#include "FVisual.h"
struct FSlideWindowItem;

class FProgressive : public Fvisual
{
protected:
	FSlideWindowItem nSWI;
	FSlideWindowItem* xSWI;
	u32 last_lod;
public:
#if defined(USE_DX11) && RENDER == R_R4
    // The probe draws one complete LOD without modifying the main view's last_lod.
    const FSlideWindow* probe_window() const { return nSWI.count ? nSWI.sw : nullptr; }
#endif
    FProgressive();
	virtual ~FProgressive();
	virtual void Render(float LOD); // LOD - Level Of Detail  [0.0f - min, 1.0f - max], -1 = Ignored
	virtual void Load(const char* N, IReader* data, u32 dwFlags);
	virtual void Copy(dxRender_Visual* pFrom);
	virtual void Release();
private:
	FProgressive(const FProgressive& other);
	void operator=(const FProgressive& other);
};

#endif
