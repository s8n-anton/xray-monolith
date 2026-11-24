#include "stdafx.h"
#include "FHierrarhyVisual.h"
#include "r__sector.h"

#if (RENDER==R_R4)
#include "r4.h"
#elif (RENDER==R_R3)
#include "r3.h"
#elif (RENDER==R_R2)
#include "r2.h"
#elif (RENDER==R_R1)
#include "FStaticRender.h"
#endif

int CRender::translateSector(IRender_Sector* pSector)
{
	if (!pSector)
		return -1;

	for (u32 i = 0; i < Sectors.size(); ++i)
	{
		if (Sectors[i] == pSector)
			return i;
	}

	FATAL("Sector was not found!");
	NODEFAULT;

#ifdef DEBUG
	return			(-1);
#endif // #ifdef DEBUG
}

IRender_Sector* CRender::detectSector(const Fvector& P)
{
	IRender_Sector* S = NULL;
	Fvector dir;

	dir.set(0, -1, 0);
	S = detectSector(P, dir);
	if (NULL == S)
	{
		dir.set(0, 1, 0);
		S = detectSector(P, dir);
	}
	return S;
}

thread_local xrXRC sectors_detect_xrc;
IRender_Sector* CRender::detectLastSector(const Fvector& P)
{
	if (SectorsCount() == 1)
		return pOutdoorSector;

	static auto detectSector = [](const Fvector& P, Fvector& dir) -> IRender_Sector*
		{
			sectors_detect_xrc.ray_options(CDB::OPT_ONLYNEAREST);
			// Portals model
			if (RImplementation.rmPortals)
			{
				sectors_detect_xrc.ray_query(RImplementation.rmPortals, P, dir, 1000.f);
				if (sectors_detect_xrc.r_count()) {
					CDB::RESULT* RP = sectors_detect_xrc.r_begin();
					CDB::TRI* pTri = RImplementation.rmPortals->get_tris() + RP->id;
					CPortal* pPortal = (CPortal*)RImplementation.Portals[pTri->dummy];
					CSector* S = pPortal->getSectorFacing(P);
					FHierrarhyVisual* pV = (FHierrarhyVisual*)S->root();
					if (pV)
					{
						if (pV->vis.box.contains(P))
							return S;
					}
				}
			}

			// Geometry model
			sectors_detect_xrc.ray_query(g_pGameLevel->ObjectSpace.GetStaticModel(), P, dir, 1000.f);
			if (sectors_detect_xrc.r_count()) {
				CDB::RESULT* RP = sectors_detect_xrc.r_begin();
				return RImplementation.getSector(RP->sector);
			}

			return nullptr;
		};

	IRender_Sector* S = nullptr;
	Fvector			dir;

	dir.set(0, -1, 0);
	S = detectSector(P, dir);
	if (nullptr == S)
	{
		dir.set(0, 1, 0);
		S = detectSector(P, dir);
	}
	return S;

}

IRender_Sector* CRender::detectSector(const Fvector& P, Fvector& dir)
{
	if (SectorsCount() == 1)
		return pOutdoorSector;

	sectors_detect_xrc.ray_options(CDB::OPT_ONLYNEAREST);
	// Portals model
	CPortal* portal = nullptr;
	float portal_range = 500.f;
	if (rmPortals)
	{
		sectors_detect_xrc.ray_query(rmPortals, P, dir, portal_range);
		if (sectors_detect_xrc.r_count())
		{
			const auto& hit = *sectors_detect_xrc.r_begin();
			if (hit.id >= 0 && hit.id < rmPortals->get_tris_count())
			{
				const u32 index = rmPortals->get_tris()[hit.id].dummy;
				if (index < Portals.size())
				{
					portal = static_cast<CPortal*>(Portals[index]);
					if (portal)
						portal_range = hit.range;
				}
			}
		}
	}

	// Geometry and portal hit IDs refer to different models.
	const auto* geometry = g_pGameLevel->ObjectSpace.GetStaticModel();
	sectors_detect_xrc.ray_query(geometry, P, dir, portal_range);
	if (sectors_detect_xrc.r_count())
	{
		const auto& hit = *sectors_detect_xrc.r_begin();
		if ((!portal || hit.range + EPS < portal_range) && hit.id >= 0 && hit.id < geometry->get_tris_count())
		{
			const u32 sector = geometry->get_tris()[hit.id].sector;
			if (sector < Sectors.size())
				return getSector(sector);
		}
	}

	return portal ? portal->getSectorFacing(P) : nullptr;
}

void CRender::detectSectors_sphere(CSector* sector, FixedSet<IRender_Sector*>& m_sectors, const Fvector& b_center, const Fvector& b_dim)
{
	m_sectors.clear();
	m_sectors.insert(sector);
	if (rmPortals)
	{
		sectors_detect_xrc.box_options(CDB::OPT_FULL_TEST);
		sectors_detect_xrc.box_query(rmPortals, b_center, b_dim);
		for (int K = 0; K < sectors_detect_xrc.r_count(); K++)
		{
			CPortal* pPortal = (CPortal*)Portals[rmPortals->get_tris()[sectors_detect_xrc.r_begin()[K].id].dummy];

			if (!pPortal)
				continue;

			CSector* pFront = pPortal->Front();
			CSector* pBack = pPortal->Back();

			if (pFront)
				m_sectors.insert(pFront);

			if (pBack)
				m_sectors.insert(pBack);
		}
	}
}

void CRender::detectSectors_frustum(CSector* sector, FixedSet<IRender_Sector*>& m_sectors, CFrustum* _frustum)
{
	m_sectors.clear();
	m_sectors.insert(sector);
	if (rmPortals)
	{
		sectors_detect_xrc.frustum_options(CDB::OPT_FULL_TEST);
		sectors_detect_xrc.frustum_query(rmPortals, *_frustum);
		for (int K = 0; K < sectors_detect_xrc.r_count(); K++)
		{
			CPortal* pPortal = (CPortal*)Portals[rmPortals->get_tris()[sectors_detect_xrc.r_begin()[K].id].dummy];

			if (!pPortal)
				continue;

			CSector* pFront = pPortal->Front();
			CSector* pBack = pPortal->Back();

			if (pFront)
				m_sectors.insert(pFront);

			if (pBack)
				m_sectors.insert(pBack);
		}
	}
}
