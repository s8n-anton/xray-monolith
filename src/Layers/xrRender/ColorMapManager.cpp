#include "stdafx.h"
#include "ColorMapManager.h"

#include "dxRenderDeviceRender.h"


ColorMapManager::ColorMapManager()
{
	m_CMap[0] = dxRenderDeviceRender::Instance().Resources->_CreateTexture("$user$cmap0");
	m_CMap[1] = dxRenderDeviceRender::Instance().Resources->_CreateTexture("$user$cmap1");
}

ColorMapManager::~ColorMapManager()
{
	if (m_TexCache.empty())
		return;

	auto& resources = *dxRenderDeviceRender::Instance().Resources;
	xrCriticalSectionGuard guard(resources.creationGuard);
	for (const auto& entry : m_TexCache)
		--entry.second->m_colorMapCacheRefs;
}

void ColorMapManager::SetTextures(const shared_str& tex0, const shared_str& tex1)
{
	UpdateTexture(tex0, 0);
	UpdateTexture(tex1, 1);
}


void ColorMapManager::UpdateTexture(const shared_str& strTexName, int iTex)
{
	if (strTexName == m_strCMap[iTex]) return;

	m_strCMap[iTex] = strTexName;

	if (strTexName.size())
	{
		auto cached = m_TexCache.find(strTexName);
		if (cached == m_TexCache.end())
		{
			auto& resources = *dxRenderDeviceRender::Instance().Resources;
			// Register the cache owner before an eviction pass can see the texture.
			xrCriticalSectionGuard guard(resources.creationGuard);
			ref_texture texture;
			texture.create(strTexName.c_str());
			cached = m_TexCache.emplace(strTexName, texture).first;
			++cached->second->m_colorMapCacheRefs;
		}

		ID3DBaseTexture* surface = cached->second->surface_get();
		m_CMap[iTex]->surface_set(surface);
		_RELEASE(surface);
	}
	else
	{
		m_CMap[iTex]->surface_set(0);
	}
}
