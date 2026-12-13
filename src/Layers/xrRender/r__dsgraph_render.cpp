#include "stdafx.h"
#include "svp_constants.h"

#include "../../xrEngine/render.h"
#include "../../xrEngine/irenderable.h"
#include "../../xrEngine/igame_persistent.h"
#include "../../xrEngine/environment.h"
#include "../../xrEngine/CustomHUD.h"

#include "FBasicVisual.h"
#include "FVisual.h"
#include "FTreeVisual.h"
#if defined(USE_DX11) && RENDER == R_R4
#include "StaticDrawPacketPolicy.h"
#include "../xrRenderPC_R4/ShadowItemDedup.h"
extern bool IsNativeShadowMatrix(R_constant*);
#include "../xrRenderPC_R4/gra_tree_instances.h"
#endif
#include "CHudInitializer.h"

#include "fhierrarhyvisual.h"
#include "SkeletonCustom.h"
#include "SkeletonX.h"
#include "../../xrEngine/fmesh.h"
#include "flod.h"

#include "../../xrEngine/xr_object.h"
#if RENDER == R_R4
#include "../xrRenderPC_R4/Dlss/DlssNativeUi.h"
#endif

using namespace R_dsgraph;

extern float r_ssaDISCARD;
extern float r_ssaDONTSORT;
extern float r_ssaHZBvsTEX;
extern float r_ssaGLOD_start, r_ssaGLOD_end;

ICF bool R4FullDetailRejectSpatial(ISpatial* spatial, bool normalPhase)
{
#if RENDER == R_R4
	if (ps_r4_full_detail_distance_scale >= 1.f || !normalPhase || !spatial || !g_pGamePersistent ||
		!g_pGamePersistent->Environment().CurrentEnv)
		return false;

	const float farPlane = g_pGamePersistent->Environment().CurrentEnv->far_plane;
	const float fullDetailDistance = std::max(100.f, farPlane * ps_r4_full_detail_distance_scale);
	if (Device.vCameraPosition.distance_to_sqr(spatial->spatial.sphere.P) <=
		_sqr(fullDetailDistance + spatial->spatial.sphere.R))
		return false;

	if (spatial->spatial.type & STYPE_LIGHTSOURCE)
	{
		light* L = (light*)spatial->dcast_Light();
		if (L && L->flags.bHudMode)
			return false;
	}

	return true;
#else
	return false;
#endif
}

// pip svp stats overlay, tallies the cull skips only while the overlay is on
extern int ps_r__svp_stats;
extern u32 svp_stats_ssa_culled;
extern u32 svp_stats_cull_reject;
extern u32 svp_stats_lod_scale;
extern u32 svp_ledger_ssa_culled;
extern u32 svp_ledger_lod_scale;

ICF float calcLOD(float ssa/*fDistSq*/, float R)
{
	return _sqrt(clampr((ssa - r_ssaGLOD_end) / (r_ssaGLOD_start - r_ssaGLOD_end), 0.f, 1.f));
}

// pip SVP LOD, scales the captured main-frustum ssa to the SVP's true pixel coverage,
// armed only for the SVP gbuffer pass
static float s_svp_ssa_scale = 1.f;
static bool s_svp_lod_on = false;
ICF float svp_ssa(float ssa) { return s_svp_lod_on ? ssa * s_svp_ssa_scale : ssa; }

// pip SVP small-object cull, skips items below an ssa threshold pre-scaled for the SVP
// coverage, 0 = off, armed only for the SVP gbuffer pass
static float s_svp_ssa_cull = 0.f;

template <typename Item>
static bool svp_ssa_reject(const Item& item)
{
	if (s_svp_ssa_cull <= 0.f || item.pMatrix || !(item.ssa < s_svp_ssa_cull)
		|| (item.pSE && item.pSE->flags.keepInScope))
		return false;

	if (ps_r__svp_stats)
		++svp_stats_ssa_culled;
	svp_ledger_ssa_culled = 1;
	return true;
}

// pip lod for the SVP weapon drain, the inline lod helpers stay reachable from the drain's own TU
float CDSGraphManager::svp_drain_lod(float ssa, float R) { return calcLOD(svp_ssa(ssa), R); }

void CDSGraphManager::svp_set_lod_scale(float s)
{
	s_svp_ssa_scale = s;
	s_svp_lod_on = (s < 0.999f); // active only when it actually lowers detail
	if (s_svp_lod_on && ps_r__svp_stats) ++svp_stats_lod_scale; // overlay proof the lod scale armed this frame
	if (s_svp_lod_on) svp_ledger_lod_scale = 1; // ledger ever-armed latch
}

// strength scales the LOD-out ssa, cov divides it back to a main-frustum ssa so the loop can test item.ssa
// directly. higher strength culls bigger items, lower cov (low mag) culls more (objects are tiny in the scope)
void CDSGraphManager::svp_set_ssa_cull(float strength, float cov)
{
	s_svp_ssa_cull = (strength > 0.f && cov > 1e-4f) ? (r_ssaGLOD_end * strength / cov) : 0.f;
}

#if defined(USE_DX11) && RENDER == R_R4
static bool is_laser_effect(const ShaderElement& element)
{
    for (const auto& pass : element.passes)
    {
        if (!pass->ps)
            continue;
        const std::string_view shader = pass->ps->cName.c_str();
        if (shader.substr(0, sizeof("models_laserbeam") - 1) == "models_laserbeam")
            return true;
        if (shader != "base_lplanes" || !pass->T)
            continue;
        for (const auto& texture : *pass->T)
        {
            if (!texture.second)
                continue;
            const std::string_view name = texture.second->cName.c_str();
            const auto leaf = name.substr(name.find_last_of("\\/") + 1);
            if (leaf.substr(0, sizeof("wpn_pfx_laser_beam") - 1) == "wpn_pfx_laser_beam" ||
                leaf.substr(0, sizeof("laserbeam") - 1) == "laserbeam" ||
                leaf.substr(0, sizeof("laserdot") - 1) == "laserdot")
                return true;
        }
    }
    return false;
}
#endif

template<typename T, bool Reverse>
void CDSGraphManager::r_dsgraph_render_graph_sorted(R_dsgraph::mapDSGraphItems<T, Reverse>& graph, bool _clear,
	const Fvector4* scope_hud_params, bool (*accept)(const ShaderElement&), u32 rejectStencil)
{
#if defined(USE_DX11) && RENDER == R_R4
    gra_temporal::SetIdentity(nullptr, nullptr);
#endif
    if (graph.empty())
        return;

    std::sort(graph.begin(), graph.end());
#if defined(USE_DX11) && RENDER == R_R4
    const bool thermalViewport = Device.m_SecondViewport.m_render_pass_is_svp && ReadSvpOptics().HasThermalImage();
#endif

	for (auto& item : graph)
	{
#if defined(USE_DX11) && RENDER == R_R4
        if (thermalViewport && item.pSE && is_laser_effect(*item.pSE))
            continue;
#endif
		if (accept && (!item.pSE || !accept(*item.pSE)))
			continue;
		if (svp_cull_reject(item.pVisual, item.pMatrix)) { if (ps_r__svp_stats) ++svp_stats_cull_reject; continue; } // pip skip off-cone SVP geometry
		if (svp_ssa_reject(item))
			continue;
		dxRender_Visual* V = item.pVisual;
		VERIFY(V && V->shader._get());
		RCache.set_Element(item.pSE);
#if defined(USE_DX11) && RENDER == R_R4
		if (rejectStencil)
			RCache.set_Stencil(is_laser_effect(*item.pSE), D3DCMP_EQUAL, 0, rejectStencil, 0);
#endif
		if (scope_hud_params)
			RCache.set_c("m_hud_params", *scope_hud_params);
		// hud matrices resolve through the pose latch, everything else passes through untouched
		RCache.set_xform_world(*svp_pose_of(item.pMatrix));
		RImplementation.apply_object(item.pObject);
		RImplementation.apply_lmaterial();
		//if (item.b_hud_mode)
		//{
		//	//new feature
		//}
#if defined(USE_DX11) && RENDER == R_R4
        gra_temporal::SetIdentity(V, item.pObject, item.b_hud_mode);
#endif
#if defined(USE_DX11) && RENDER == R_R4
		SvpHudBoneDraw snapshot(Device.true_pip_on && item.b_hud_mode);
#endif
		V->Render(calcLOD(svp_ssa(item.ssa), V->vis.sphere.R));
	}

	if (_clear)
		graph.clear();

#if defined(USE_DX11) && RENDER == R_R4
    gra_temporal::SetIdentity(nullptr, nullptr);
#endif
	RCache.set_xform_world(Fidentity);
}

#if defined(USE_DX11) && RENDER == R_R4
void CDSGraphManager::SetPreparedWorld(const Fmatrix* world)
{
    const Fmatrix& view = RCache.get_xform_view();
    const Fmatrix& projection = RCache.get_xform_project();
    if (prepared_frame != Device.dwFrame || memcmp(&prepared_view, &view, sizeof(Fmatrix)) ||
        memcmp(&prepared_projection, &projection, sizeof(Fmatrix)))
    {
        prepared_worlds.clear();
        prepared_frame = Device.dwFrame;
        prepared_view = view;
        prepared_projection = projection;
    }
    auto found = prepared_worlds.find(world);
    if (found == prepared_worlds.end() || memcmp(&found->second.world, world, sizeof(Fmatrix)))
    {
        PROF_EVENT("Render.Graph.PrepareWorldMatrix");
        // Bound retained scratch; a very large scene retains the native path.
        if (prepared_worlds.size() >= 8192)
        {
            RCache.set_xform_world(*world);
            return;
        }
        auto& result = prepared_worlds[world];
        result.world = *world;
        result.view.mul_43(view, result.world);
        result.projection.mul(projection, result.view);
        found = prepared_worlds.find(world);
    }
    const auto& result = found->second;
    RCache.xforms.set_W_prepared(result.world, result.view, result.projection);
}
#endif

#if defined(USE_DX11) && RENDER == R_R4
static bool tree_instance_candidate(const RenderPacket& packet)
{
    const auto* pass = packet.source_pass;
    const auto* v = packet.item.pVisual;
    if (!v || (v->Type != MT_TREE_ST && v->Type != MT_TREE_PM) || !pass ||
        packet.item.pMatrix || packet.item.pObject || packet.static_batch ||
        !v->shader || !Fvisual::StaticPassSafe(*pass)) return false;

    // The compressed pipeline key can collide. Require the exact deferred pass
    // and its live bindings; reject multipass, custom and blended materials.
    if (pass->vs._get() != packet.pVS || pass->ps->ps != packet.pPS ||
        pass->constants._get() != packet.pCS || pass->state->state != packet.pState ||
        pass->T._get() != packet.pTextures || packet.pGS || packet.pHS || packet.pDS) return false;
    const char* name = packet.pVS->cName.c_str();
    if (!name || strncmp(name, "deffer_tree", 11) != 0) return false;
    for (const auto id : {SE_R2_NORMAL_HQ, SE_R2_NORMAL_LQ})
    {
        const auto& element = v->shader->E[id];
        if (!element || element->passes.size() != 1 || element->passes[0]._get() != pass) continue;
        const auto& flags = element->flags;
        return !flags.bStrictB2F && !flags.bDistort && !flags.bEmissive && !flags.bWmark &&
            !flags.isWater && !flags.iScopeLense;
    }
    return false;
}

static bool sun_tree_candidate(const RenderPacket& packet)
{
    const auto* tree = static_cast<FTreeVisual*>(packet.item.pVisual);
    const auto* pass = packet.source_pass;
    if (!pass || !pass->vs || !pass->ps || !pass->state || !pass->state->state || !tree->shader ||
        !tree->rm_geom || !tree->dwPrimitives || tree->HasShadowBatch() || packet.item.pObject ||
        packet.item.pMatrix || packet.static_batch || packet.pGS || packet.pHS || packet.pDS ||
        !pass->vs->tree_shadow_inputs || !pass->ps->static_draw_safe || pass->vs._get() != packet.pVS ||
        pass->ps->ps != packet.pPS || pass->constants._get() != packet.pCS ||
        pass->state->state != packet.pState || pass->T._get() != packet.pTextures) return false;
    const auto& element = tree->shader->E[SE_R2_SHADOW];
    if (!element || element->passes.size() != 1 || element->passes[0]._get() != pass) return false;
    const auto& flags = element->flags;
    return !flags.bStrictB2F && !flags.bDistort && !flags.bEmissive && !flags.bWmark &&
        !flags.isWater && !flags.iScopeLense;
}

// Only group visible, opaque ST trees within one uninterrupted material run.
// The queue is shared with other views. Never reorder it in place.
struct TreeRun
{
    struct Item
    {
        gra_trees::key key;
        FTreeVisual* tree;
        float lod;
        unsigned order;
    };
    static constexpr unsigned limit = 1024;
    Item items[limit];
    const SPass* pass = nullptr;
    unsigned size = 0;
    bool compatible = false, sun = false;

    bool accepts(const RenderPacket& packet)
    {
        if (packet.item.pVisual->Type != MT_TREE_ST || !packet.pCS ||
            !(sun ? sun_tree_candidate(packet) : tree_instance_candidate(packet)))
            return false;
        if (pass != packet.source_pass)
        {
            flush();
            pass = packet.source_pass;
            compatible = true;
            for (const char* name : {"m_xform", "m_xform_v", "c_scale", "c_bias", "c_sun"})
            {
                auto* constant = packet.pCS->get(name);
                if (constant && (constant->destination & RC_dest_pixel)) compatible = false;
            }
        }
        return compatible;
    }

    void push(FTreeVisual* tree, float lod)
    {
        if (size == limit) flush();
        const auto& g = tree->rm_geom;
        // Match R_LOD::set_LOD exactly when the material actually consumes triLOD.
        const unsigned level = RCache.LOD.c_LOD ?
            unsigned(clampr<float>(ceil(lod * lod * lod * lod * lod * 8.f), 1, 7)) : 0;
        using gra_trees::id;
        items[size] = {{level, id(g->vb), id(g->ib), id(g->dcl._get()), g->vb_stride, tree->vBase, tree->vCount,
                        tree->iBase, tree->dwPrimitives, 0}, tree, lod, size};
        ++size;
    }

    void flush()
    {
        if (!size) return;
        if ((sun && (!RCache.matches_shadow_batch_pass(*pass) || !StateManager.SunTreeStateSafe())) ||
            !gra_temporal::CanDrawTrees(pass->vs->vs))
        {
            // Unsupported VS or history contract. Keep the original draw order.
            for (unsigned i = 0; i < size; ++i)
            {
                RCache.LOD.set_LOD(items[i].lod);
                items[i].tree->Render(items[i].lod);
            }
            size = 0;
            return;
        }
        std::sort(items, items + size, [](const Item& a, const Item& b)
        {
            if (a.key.fields() != b.key.fields()) return a.key.fields() < b.key.fields();
            return a.order < b.order;
        });
        FTreeVisual* members[gra_temporal::tree_limit];
        for (unsigned first = 0; first < size;)
        {
            unsigned n = 0;
            while (n < gra_temporal::tree_limit && first + n < size &&
                   items[first].key.fields() == items[first + n].key.fields())
            {
                members[n] = items[first + n].tree;
                ++n;
            }
            const bool drawn = n > 1 && gra_temporal::DrawTrees(pass->vs->vs, members, n, items[first].lod);
            if (!drawn)
                for (unsigned i = 0; i < n; ++i)
                {
                    const auto& item = items[first + i];
                    RCache.LOD.set_LOD(item.lod);
                    item.tree->Render(item.lod);
                }
            first += n;
        }
        size = 0;
    }
};
#endif

void CDSGraphManager::r_dsgraph_render_graph(RenderQueueArray& queues, u32 _priority, bool _clear, bool static_geometry)
{
	RCache.set_xform_world(Fidentity);

	for (u32 iPass = 0; iPass < SHADER_PASSES_MAX; ++iPass)
	{
		auto& queue = queues[_priority][iPass];
		if (queue.empty())
			continue;

		// Exact pipelines retain their key ordering; immutable members order by shared IB range.
#if defined(USE_DX11) && RENDER == R_R4
        const auto compare = [](const RenderPacket& a, const RenderPacket& b)
        {
            if (!(a.sortKey == b.sortKey)) return a.sortKey < b.sortKey;
            if (a.static_batch != b.static_batch) return std::less<const void*>()(a.static_batch, b.static_batch);
            return a.static_first_index < b.static_first_index;
        };
#else
        const auto compare = [](const RenderPacket& a, const RenderPacket& b) { return a < b; };
#endif
		if (queue.size() < 4096)
            std::sort(queue.begin(), queue.end(), compare);
		else
            xr_parallel_sort(queue.begin(), queue.end(), compare);

#if defined(USE_DX11) && RENDER == R_R4
        if (static_geometry && _priority == 0 && RImplementation.phase == CRender::PHASE_SMAP && !RImplementation.o.Tshadows)
        {
            PROF_EVENT("Render.Shadow.SelectStaticGroups");
            static u32 serial = 0;
            for (size_t first = 0; first < queue.size();)
            {
                const auto* pass = queue[first].source_pass;
                const u32 type = queue[first].item.pVisual->Type;
                size_t end = first;
                while (end < queue.size() && queue[end].source_pass == pass && queue[end].item.pVisual->Type == type && (type == MT_NORMAL || type == MT_TREE_ST)) ++end;
                if (end - first > 1 && pass && (type == MT_TREE_ST || Fvisual::ShadowBatchPassSafe(*pass)))
                {
                    if (!++serial) ++serial;
                    for (size_t i = first; i < end; ++i)
                    {
                        if (type == MT_TREE_ST)
                        {
                            static_cast<FTreeVisual*>(queue[i].item.pVisual)->SelectShadowBatch(serial);
                            queue[i].shadow_ticket = serial;
                            continue;
                        }
                        auto& mesh = *static_cast<Fvisual*>(queue[i].item.pVisual);
                        if (!mesh.shadow_batch || !mesh.ShadowBatchMemberValid()) continue;
                        auto& batch = *mesh.shadow_batch;
                        if (batch.selection.begin(Device.dwFrame, serial))
                            batch.binding_valid = batch.pass._get() == pass && batch.vertex_revision == pass->vs->shadow_shader_revision &&
                                batch.pixel_revision == pass->ps->shadow_shader_revision;
                        if (batch.binding_valid)
                        {
                            batch.selection.add(mesh.shadow_batch_member, u32(batch.members.size()));
                            queue[i].shadow_ticket = serial;
                        }
                    }
                }
                first = end > first ? end : first + 1;
            }
        }
#endif
		// 2. Render
		vs_type pVS = nullptr;

#if defined(USE_DX10) || defined(USE_DX11)
		gs_type pGS = nullptr;
#endif

		ps_type pPS = nullptr;

#ifdef USE_DX11
		hs_type pHS = nullptr;
		ds_type pDS = nullptr;
#endif
		
		R_constant_table* pCS = nullptr;
		ID3DState* pState = nullptr;
		STextureList* pTextures = nullptr;

        u64 high = 0;

        #if defined(USE_DX11) && RENDER == R_R4
        std::shared_ptr<Fvisual::StaticBatch> batch;
        const bool sun = gra_trees::drawing_sun &&
            RImplementation.phase == CRender::PHASE_SMAP;
        const bool instance = static_geometry && _priority == 0 && !iPass &&
            (sun || RImplementation.phase == CRender::PHASE_NORMAL) && !RImplementation.o.dx10_msaa;
        // Like RCache, scratch belongs to the single immediate-context render owner.
        static TreeRun run;
        run.pass = nullptr;
        run.sun = sun;
        // A queue position is unique only within this shadow projection.
        const bool item_view = gra_item::target < 4 && !static_geometry && !_priority && !iPass &&
            RImplementation.phase == CRender::PHASE_SMAP && i_mask[fl_shmap] && !i_mask[fl_normal] &&
            !Device.m_SecondViewport.IsSVPFrame() && !RImplementation.o.dx10_msaa;
        const bool dedup = item_view && gra_item::enabled;
        if (dedup) gra_item::draws.begin();
        const SPass* batch_pass = nullptr;
        u32 batch_first = 0, batch_count = 0, batch_vertices = 0, combined_draws = 0, combined_members = 0;
        float batch_lod = 0.f;
        auto flush_static = [&]()
        {
            if (!batch) return;
            RCache.LOD.set_LOD(batch_lod);
            RCache.set_Geometry(batch->geometry);
            RCache.Render(D3DPT_TRIANGLELIST, batch->base_vertex, 0, batch->vertex_count, batch_first, batch_count / 3);
            RCache.stat.r.s_static.add(batch_vertices);
            batch.reset();
            batch_count = batch_vertices = 0;
            ++combined_draws;
        };
#endif
        for (auto& packet : queue)
        {
            if (svp_cull_reject(packet.item.pVisual, packet.item.pMatrix)) { if (ps_r__svp_stats) ++svp_stats_cull_reject; continue; } // pip skip off-cone SVP geometry
            if (svp_ssa_reject(packet.item))
                continue;
            #if defined(USE_DX11) && RENDER == R_R4
            const float packet_lod = calcLOD(packet.item.ssa, packet.item.pVisual->vis.sphere.R);
            auto* mesh = packet.item.pVisual->Type == MT_NORMAL ? static_cast<Fvisual*>(packet.item.pVisual) : nullptr;
            const auto* pass = packet.source_pass;
            const bool eligible = static_geometry && RImplementation.phase == CRender::PHASE_NORMAL && _priority == 0 && mesh &&
                mesh->StaticBatchValid() && mesh->static_batch.get() == packet.static_batch &&
                mesh->static_batch_first_index == packet.static_first_index && pass && Fvisual::StaticPassSafe(*pass) &&
                pass->vs._get() == packet.pVS && pass->ps->ps == packet.pPS && pass->constants._get() == packet.pCS &&
                pass->state->state == packet.pState && pass->T._get() == packet.pTextures;
            if (batch && (!eligible || batch != mesh->static_batch || batch_pass != pass || batch_lod != packet_lod ||
                !gra_render::adjacent_static_range(batch_first, batch_count, mesh->static_batch_first_index))) flush_static();
            const bool collect = instance && run.accepts(packet);
            if (instance && !collect) run.flush();
#endif
            auto& currentKey = packet.sortKey;
            if (currentKey.high != high)
            {
                high = currentKey.high;

                if (packet.pState != pState)
                {
                    pState = packet.pState;
                    RCache.set_States(pState);
                }

#if defined(USE_DX10) || defined(USE_DX11)
                if (packet.pGS != pGS)
                {
                    pGS = packet.pGS;
                    RCache.set_GS(pGS);
                }
#endif

#ifdef USE_DX11
                if (packet.pHS != pHS)
                {
                    pHS = packet.pHS;
                    RCache.set_HS(pHS);
                }
                if (packet.pDS != pDS)
                {
                    pDS = packet.pDS;
                    RCache.set_DS(pDS);
                }
#endif
            }

            // Compare low key stuff regardless, too high collision probability
            if (packet.pVS != pVS)
            {
                pVS = packet.pVS;
                RCache.set_VS(pVS);
            }

            if (packet.pPS != pPS)
            {
                pPS = packet.pPS;
                RCache.set_PS(pPS);
            }

            if (packet.pCS != pCS)
            {
                pCS = packet.pCS;
                RCache.set_Constants(pCS);
            }

            if (packet.pTextures != pTextures)
            {
                pTextures = packet.pTextures;
                RCache.set_Textures(pTextures);
                RImplementation.apply_lmaterial();
            }

			auto& item = packet.item;
			if (!static_geometry)
			{
				#if defined(USE_DX11) && RENDER == R_R4
                SetPreparedWorld(item.pMatrix);
#else
                RCache.set_xform_world(*item.pMatrix);
#endif
				RImplementation.apply_object(item.pObject);
				RImplementation.apply_lmaterial();
			}

			float LOD = calcLOD(svp_ssa(item.ssa), item.pVisual->vis.sphere.R);
#if defined(USE_DX11) && RENDER == R_R4
            if (collect && !RCache.is_TessEnabled() && LOD >= 0.f && LOD <= 1.f)
            {
                run.push(static_cast<FTreeVisual*>(item.pVisual), LOD);
                continue;
            }
            if (collect) run.flush();
#endif
#ifdef USE_DX11
			RCache.LOD.set_LOD(LOD);
#endif
			#if defined(USE_DX11) && RENDER == R_R4
            if (eligible)
            {
                if (!batch)
                {
                    batch = mesh->static_batch;
                    batch_pass = pass;
                    batch_lod = LOD;
                    batch_first = mesh->static_batch_first_index;
                }
                batch_count += mesh->iCount;
                batch_vertices += mesh->vCount;
                ++combined_members;
                continue;
            }
#endif
#if defined(USE_DX11) && RENDER == R_R4
            if (static_geometry && item.pVisual->Type == MT_TREE_ST && !RCache.is_TessEnabled() &&
                static_cast<FTreeVisual*>(item.pVisual)->DrawShadowBatch(LOD, packet.shadow_ticket)) continue;
            if (static_geometry && mesh && !RCache.is_TessEnabled() &&
                !memcmp(&RCache.xforms.m_w, &Fidentity, sizeof(Fmatrix)) && mesh->DrawShadowBatch(packet.shadow_ticket)) continue;
            if (dedup && packet.shadow_ticket && packet.pVS)
            {
                using gra_item::id;
                const bool plain = !packet.pGS && !packet.pHS && !packet.pDS && !RCache.is_TessEnabled();
                const bool matched = plain && pass && RCache.matches_shadow_batch_pass(*pass) &&
                    pass->vs._get() == packet.pVS && pass->ps->ps == packet.pPS && pass->state->state == packet.pState &&
                    pass->constants._get() == packet.pCS && pass->T._get() == packet.pTextures;
                const bool depth = matched && !iPass && packet.pState && packet.pState->ShadowBatchSafe() &&
                    pass->ps->shadow_batch_safe && !(pass->cs && pass->cs->sh);
                // Reflection checks USED resources only. The shared transform buffer also
                // declares unused material/hemi variables, which do not affect these shaders.
                const unsigned mode = depth ? gra_item::shader_mode(packet.pVS->cName.c_str()) : 0;
                const bool candidate = mode && !item.b_hud_mode && item.pMatrix && packet.pCS &&
                    packet.pVS->item_shadow_safe && (mode == 1) == packet.pVS->shadow_depth_cache_safe &&
                    IsNativeShadowMatrix(RCache.xforms.c_wvp);
                gra_item::context binding{};
                if (candidate)
                {
                    binding = {packet.shadow_ticket, id(pass), id(packet.pVS->vs), id(packet.pPS),
                        id(packet.pState), id(packet.pTextures), id(packet.pCS), id(item.pObject),
                        id(item.pMatrix), RCache.get_CullMode(), mode};
                }
                const auto* previous_item = gra_item::packet;
                gra_item::packet = candidate ? &binding : nullptr;
                item.pVisual->Render(LOD);
                gra_item::packet = previous_item;
                continue;
            }
#endif
            item.pVisual->Render(LOD);
		}

#if defined(USE_DX11) && RENDER == R_R4
        if (instance) run.flush();
        flush_static();
        { PROF_EVENT("Render.Static.BatchStats");
          PROF_TAG("Draws", combined_draws);
          PROF_TAG("Members", combined_members); }
#endif
		if (_clear)
			queue.clear();
	}
#if defined(USE_DX11) && RENDER == R_R4
    gra_temporal::SetIdentity(nullptr, nullptr);
#endif
}

//////////////////////////////////////////////////////////////////////////
// HUD render
void CDSGraphManager::r_dsgraph_render_hud(bool _clear)
{
#if defined(USE_DX11) && RENDER == R_R4
	SvpHudBoneDraw snapshot(Device.true_pip_on);
#endif
	PROF_EVENT("r_dsgraph_render_hud");
	CHudInitializer initializer(true);

	// Rendering
	RImplementation.rmNear();
	r_dsgraph_render_graph_sorted(RGraph.mapHUD, _clear);

	RImplementation.rmNormal();

#if defined(USE_DX11) //  Redotix99: for 3D Shader Based Scopes 		
	if (scope_3D_fake_enabled)
	{
		RCache.set_RT(RImplementation.Target->rt_ssfx_temp->pRT, 3); // Render scope_3D to any buffer

		r_dsgraph_render_graph_sorted(RGraph.mapScopeHUD);

		if (!RImplementation.o.ssfx_motionvectors)
			RCache.set_RT(NULL, 3);
		else
			RCache.set_RT(RImplementation.Target->rt_ssfx_motion_vectors->pRT, 3);
	}
#endif

	if (RGraph.mapCamAttached.size())
	{
		RImplementation.rmNear();

		// Change projection
		initializer.SetCamMode();

		// Rendering
		r_dsgraph_render_graph_sorted(RGraph.mapCamAttached);

		RImplementation.rmNormal();
	}
}

void CDSGraphManager::r_dsgraph_render_hud_ui()
{
	PROF_EVENT("r_dsgraph_render_hud_ui");
	CHudInitializer initializer(true);

	RImplementation.rmNear();
	g_hud->RenderActiveItemUI();
	RImplementation.rmNormal();
}

void CDSGraphManager::r_dsgraph_render_cam_ui()
{
	PROF_EVENT("r_dsgraph_render_cam_ui");

	// Change projection
	CHudInitializer initializer(2);
	
	// Rendering
	RImplementation.rmNear();
	g_hud->RenderCamAttachedUI();
	RImplementation.rmNormal();
}

//////////////////////////////////////////////////////////////////////////
// strict-sorted render
void CDSGraphManager::r_dsgraph_render_sorted(bool render_hud)
{
	{
		PROF_EVENT("r_dsgraph_render_sorted");
		// combine order, only the last pass (main) clears the shared sorted list, else main loses translucents
		const bool clear_sorted = svp_clear_shared_list(true);
		r_dsgraph_render_graph_sorted(RGraph.mapStaticSorted.Sorted, clear_sorted);
		r_dsgraph_render_graph_sorted(RGraph.mapDynamicSorted.Sorted, clear_sorted);
	}

	if (render_hud)
		r_dsgraph_render_sorted_hud();

	// Camera Script Attachments
	if (RGraph.mapCamAttachedSorted.Sorted.size())
	{
		RImplementation.rmNear();
		// Change projection
		CHudInitializer initializer(2);

		// Rendering
		// combine order, main clears last so cam-attached overlays survive the scope pass
		r_dsgraph_render_graph_sorted(RGraph.mapCamAttachedSorted.Sorted, svp_clear_shared_list(true));
		RImplementation.rmNormal();
	}
}

void CDSGraphManager::r_dsgraph_capture_hud()
{
	if (g_hud)
	{
		g_hud->Render_Last(dcast_IPortalTraverser());
		set_Object();
	}
}

#if defined(USE_DX11)
//////////////////////////////////////////////////////////////////////////
// strict-sorted render
void CDSGraphManager::r_dsgraph_render_ScopeSorted()  //  Redotix99: for 3D Shader Based Scopes 	
{
	// Change projection
	CHudInitializer initializer(true);

	// Rendering
	RImplementation.rmNear();
	const Fvector4* override_params = nullptr;
#if RENDER == R_R4
	Fvector4 passive_glass_params;
	const auto& viewport = Device.m_SecondViewport;
	if (viewport.svp_alt_sight && !viewport.IsScopeRenderActive() && ReadSvpOptics().param3.x < 0.5f && g_pGamePersistent)
	{
		// The backup sight is aimed, but the primary optical lens is at rest.
		passive_glass_params = g_pGamePersistent->m_pGShaderConstants->hud_params;
		passive_glass_params.x = 0.f;
		override_params = &passive_glass_params;
	}
#endif
#if RENDER == R_R4
    const bool keep_for_native_depth = dlss::Active();
#else
    const bool keep_for_native_depth = false;
#endif
    r_dsgraph_render_graph_sorted(RGraph.mapScopeHUDSorted, !keep_for_native_depth, override_params);
	if (override_params)
		RCache.set_Constants(static_cast<R_constant_table*>(nullptr));
	RImplementation.rmNormal();
}
#endif

#if RENDER == R_R4
void CDSGraphManager::r_dsgraph_extract_native_ui()
{
	// Hold PDA screens and WearableDevices screen glass for the native pass.
	// Attachment widgets draw directly through RenderActiveItemUI, outside these
	// queues. Their glass must follow them instead of being baked into the scene.
	RGraph.hasNativeHudAttachments = false;
	dlss::ExtractNativeUi(RGraph.mapHUDSorted.Sorted, RGraph.mapHUDNativeUi, [this](const auto& item)
	{
		for (const auto& pass : item.pSE->passes)
		{
			if (!pass->T) continue;
			for (const auto& texture : *pass->T)
			{
				if (!texture.second) continue;
				if (texture.second->cName == "$user$ui") return true;
				if (dlss::IsWearableScreenGlass(texture.second->cName.c_str()))
				{
					RGraph.hasNativeHudAttachments = true;
					return true;
				}
			}
		}
		return false;
	});
	// Do not leave a second copy in an emissive or distortion scene pass.
	dlss::RemoveNativeUiDuplicates(RGraph.mapHUDSorted.Emissive, RGraph.mapHUDNativeUi);
	dlss::RemoveNativeUiDuplicates(RGraph.mapHUDSorted.Distort, RGraph.mapHUDNativeUi);
}

void CDSGraphManager::r_dsgraph_extract_native_lasers()
{
    const auto isNativeOverlay = [](const auto& item, bool hud)
    {
        if (is_laser_effect(*item.pSE))
            return true;
        if (hud)
            for (const auto& pass : item.pSE->passes)
                if (pass->ps && dlss::IsReflexOverlayShader(pass->ps->cName.c_str()))
                    return true;
        return false;
    };

    auto& hud = RGraph.mapHUDSorted;
    auto& world = RGraph.mapDynamicSorted;
    // Keep reflex glass and its reticle out of world history and the distortion pass.
    dlss::ExtractNativeUi(hud.Sorted, RGraph.mapGraHudLasers,
        [&](const auto& item) { return isNativeOverlay(item, true); });
    dlss::ExtractNativeUi(world.Sorted, RGraph.mapGraWorldLasers,
        [&](const auto& item) { return isNativeOverlay(item, false); });
    dlss::RemoveNativeUiDuplicates(hud.Emissive, RGraph.mapGraHudLasers);
    dlss::RemoveNativeUiDuplicates(hud.Distort, RGraph.mapGraHudLasers);
    dlss::RemoveNativeUiDuplicates(hud.Distort, RGraph.mapReflexHUDSorted);
    dlss::RemoveNativeUiDuplicates(world.Emissive, RGraph.mapGraWorldLasers);
    dlss::RemoveNativeUiDuplicates(world.Distort, RGraph.mapGraWorldLasers);
}

void CDSGraphManager::r_dsgraph_render_scope_lasers(bool scopePerspective)
{
    RImplementation.rmNormal();
    r_dsgraph_render_graph_sorted(RGraph.mapGraWorldLasers, false);
    if (scopePerspective)
        r_dsgraph_render_graph_sorted(RGraph.mapGraHudLasers, false, nullptr, is_laser_effect);
    else
    {
        CHudInitializer initializer(true);
        RImplementation.rmNear();
        r_dsgraph_render_graph_sorted(RGraph.mapGraHudLasers, false, nullptr, is_laser_effect);
        RImplementation.rmNormal();
    }
}

void CDSGraphManager::r_dsgraph_render_native_lasers(bool world, bool hud, u32 rejectStencil)
{
    if (world)
        r_dsgraph_render_graph_sorted(RGraph.mapGraWorldLasers, true, nullptr, nullptr, rejectStencil);
    if (!hud || RGraph.mapGraHudLasers.empty()) return;

    CHudInitializer initializer(true);
    RImplementation.rmNear();
    r_dsgraph_render_graph_sorted(RGraph.mapGraHudLasers, true, nullptr, nullptr, rejectStencil);
    RImplementation.rmNormal();
}

void CDSGraphManager::r_dsgraph_render_native_ui(bool renderHudUi)
{
	PROF_EVENT("r_dsgraph_render_native_ui");
	// Draw widgets once, at display resolution with the unjittered HUD projection,
	// before the sorted PDA/glass meshes, preserving the forward-pass ordering.
	if (renderHudUi) r_dsgraph_render_hud_ui();
	CHudInitializer initializer(true);
	RImplementation.rmNear();
	r_dsgraph_render_graph_sorted(RGraph.mapHUDNativeUi, true);
	RImplementation.rmNormal();
}
#endif

#if defined(USE_DX11) && RENDER == R_R4
static bool svp_sorted_lightplane(const ShaderElement& element)
{
	for (const auto& pass : element.passes)
	{
		if (!pass->vs || !pass->ps)
			continue;
		const std::string_view vs = pass->vs->cName.c_str();
		const std::string_view ps = pass->ps->cName.c_str();
		constexpr std::string_view model = "model_def_lplanes";
		if (ps == "base_lplanes" && (vs == model ||
			(vs.size() > model.size() && vs.substr(0, model.size()) == model && vs[model.size()] == '_')))
			return true;
	}
	return false;
}
#endif

void CDSGraphManager::r_dsgraph_render_sorted_hud()
{
	PROF_EVENT("r_dsgraph_render_sorted_hud");
#if	RENDER==R_R4
	{
		// guard the seed CopyResource, it is a silent no-op + debug-layer spam when accum and generic0
		// formats mismatch (MSAA vs 1x, or HDR-off A8 vs A16F)
		auto* dst = (ID3DTexture2D*)RImplementation.Target->rt_Accumulator->pSurface;
		auto* src = (ID3DTexture2D*)RImplementation.Target->rt_Generic_0->pSurface;
		D3D_TEXTURE2D_DESC dd, sd;
		dst->GetDesc(&dd);
		src->GetDesc(&sd);
		if (dd.Format == sd.Format && dd.SampleDesc.Count == sd.SampleDesc.Count && dd.Width == sd.Width && dd.Height == sd.Height)
			HW.pContext->CopyResource(dst, src);
	}
#endif
	auto& sorted = RGraph.mapHUDSorted.Sorted;
	const bool clear = svp_clear_shared_list(true);
#if defined(USE_DX11) && RENDER == R_R4
	if (Device.m_SecondViewport.m_render_pass_is_svp &&
		!Device.m_SecondViewport.electronic_sensor_active && !ReadSvpOptics().HasElectronicImage())
	{
		{
			CHudInitializer initializer(true);
			RImplementation.rmNear();
			r_dsgraph_render_graph_sorted(sorted, false, nullptr,
				[](const ShaderElement& element) { return !svp_sorted_lightplane(element) && !is_laser_effect(element); });
			RImplementation.rmNormal();
		}
		// The sight camera and projected laser geometry must share a view and depth range.
		extern int scope_svp_enabled;
		const auto scopeForward = scope_svp_enabled >= 2
			? +[](const ShaderElement& element) { return svp_sorted_lightplane(element) || is_laser_effect(element); }
			: is_laser_effect;
		r_dsgraph_render_graph_sorted(sorted, false, nullptr, scopeForward);
		if (clear)
			sorted.clear();
		return;
	}
#endif
	CHudInitializer initializer(true);

	RImplementation.rmNear();
	// combine order, main clears last so hud-sorted overlays survive the scope pass
	r_dsgraph_render_graph_sorted(sorted, clear);
	RImplementation.rmNormal();
}

//////////////////////////////////////////////////////////////////////////
// strict-sorted render
void CDSGraphManager::r_dsgraph_render_emissive(bool clear, bool renderHUD, bool renderHudEmissive)
{
	PROF_EVENT("r_dsgraph_render_emissive");
#if	RENDER!=R_R1
	r_dsgraph_render_graph_sorted(RGraph.mapStaticSorted.Emissive, clear);
	r_dsgraph_render_graph_sorted(RGraph.mapDynamicSorted.Emissive, clear);
	if (!renderHudEmissive && !renderHUD)
		return;

#if defined(USE_DX11) && RENDER == R_R4
	if (Device.m_SecondViewport.m_render_pass_is_svp &&
		!Device.m_SecondViewport.electronic_sensor_active && ReadSvpOptics().param3.x < 0.5f)
	{
		extern int scope_svp_enabled;
		if (renderHudEmissive && scope_svp_enabled >= 2)
		{
			// Match the scope HUD geometry's camera and depth range.
			RImplementation.rmNormal();
			r_dsgraph_render_graph_sorted(RGraph.mapHUDSorted.Emissive, clear);
		}
		return;
	}
#endif
	
	//	HACK: Calculate this only once
	CHudInitializer initializer(true);

	RImplementation.rmNear();
	if (renderHudEmissive)
		r_dsgraph_render_graph_sorted(RGraph.mapHUDSorted.Emissive, clear);
	
	if (renderHUD)
		r_dsgraph_render_graph_sorted(RGraph.mapHUDSorted.Sorted, false);

	RImplementation.rmNormal();
#endif
}

void CDSGraphManager::r_dsgraph_render_water_ssr()
{
#ifdef USE_DX11
	PROF_EVENT("r_dsgraph_render_water_ssr");
	std::sort(RGraph.mapWater.begin(), RGraph.mapWater.end());
	for (auto& N : RGraph.mapWater)
	{
		dxRender_Visual* V = N.pVisual;
		VERIFY(V);

		RCache.set_Shader(RImplementation.Target->s_ssfx_water_ssr);

		RCache.set_xform_world(*N.pMatrix);
		RImplementation.apply_object(N.pObject);
		RImplementation.apply_lmaterial();

		RCache.set_c("cam_pos", RImplementation.Target->Position_previous.x, RImplementation.Target->Position_previous.y, RImplementation.Target->Position_previous.z, 0.0f);

		// Previous matrix data
		RCache.set_c("m_current", RImplementation.Target->Matrix_current);
		RCache.set_c("m_previous", RImplementation.Target->Matrix_previous);

		V->Render(calcLOD(N.ssa, V->vis.sphere.R));
	}
#endif
}

void CDSGraphManager::r_dsgraph_render_water(bool clearGraph)
{
	PROF_EVENT("r_dsgraph_render_water_ssr");
    std::sort(RGraph.mapWater.begin(), RGraph.mapWater.end());
    for (auto& N : RGraph.mapWater)
	{
		dxRender_Visual* V = N.pVisual;
		VERIFY(V);

#ifdef USE_DX11
		if (RImplementation.o.ssfx_water)
		{
			RCache.set_Shader(RImplementation.Target->s_ssfx_water);
		}
#endif

		RCache.set_xform_world(*N.pMatrix);
		RImplementation.apply_object(N.pObject);
		RImplementation.apply_lmaterial();

		// Wind settings
		float WindDir = g_pGamePersistent->Environment().CurrentEnv->wind_direction;
		float WindVel = g_pGamePersistent->Environment().CurrentEnv->wind_velocity;
		RCache.set_c("wind_setup", WindDir, WindVel, 0, 0);

		V->Render(calcLOD(N.ssa, V->vis.sphere.R));
	}
	// pip keep the shared captured water list for the next viewport, only the final (main) pass clears
	// it, the SVP combine runs first and must not consume mapWater or the main loses its periphery water
	if (clearGraph)
		RGraph.mapWater.clear();
}

//////////////////////////////////////////////////////////////////////////
// strict-sorted render
void CDSGraphManager::r_dsgraph_render_wmarks()
{
	PROF_EVENT("r_dsgraph_render_wmarks");
#if	RENDER!=R_R1
	// gbuffer order, main drains wmarks first so the last pass (SVP when scoped) clears
	const bool clear_wmark = svp_clear_shared_list(false);
	r_dsgraph_render_graph_sorted(RGraph.mapStaticSorted.Wmark, clear_wmark);
	r_dsgraph_render_graph_sorted(RGraph.mapDynamicSorted.Wmark, clear_wmark);
	//	HACK: Calculate this only once
	CHudInitializer initalizer(true);

	RImplementation.rmNear();
	r_dsgraph_render_graph_sorted(RGraph.mapHUDSorted.Wmark, clear_wmark);
	RImplementation.rmNormal();
#endif
}

//////////////////////////////////////////////////////////////////////////
// strict-sorted render
void CDSGraphManager::r_dsgraph_render_distort()
{
	PROF_EVENT("r_dsgraph_render_distort");
	// combine order, main clears distort last, else main loses distortion + the bDistort-gated screen filters
	const bool _clear = svp_clear_shared_list(true);
	// Rendering
	r_dsgraph_render_graph_sorted(RGraph.mapStaticSorted.Distort, _clear);
	r_dsgraph_render_graph_sorted(RGraph.mapDynamicSorted.Distort, _clear);
	// pip the muzzle heat billboard sits on the entrance pupil in the scope pass and warps the whole
	// image, world distortion above stays, the hud layer is skipped
	if (ps_r__svp_skip_hud_distort && Device.true_pip_on && Device.m_SecondViewport.m_render_pass_is_svp)
		return;
	//	HACK: Calculate this only once
	CHudInitializer initalizer(true);

	RImplementation.rmNear();
	r_dsgraph_render_graph_sorted(RGraph.mapHUDSorted.Distort, _clear);
	RImplementation.rmNormal();
}

#include"LightTrack.h"
void CDSGraphManager::r_dsgraph_capture_static()
{
    PROF_EVENT("Render.Static.UnionFrustumCapture");
	const bool dbg_enabled = PortalTraverseDbg_Enabled();
	PortalTraverseDebugStats* dbg = dbg_enabled ? &PortalTraverseDbg_Get() : nullptr;
	const bool opt_bucket = PortalTraverseDbg_IsOptions(i_options);

	if (i_start)
	{
		// Traverse sector/portal structure
		if (psDeviceFlags.test(rsDrawStatic))
		{
			if (dbg)
			{
				const u32 sector_nodes = u32(m_sector_frustums.size());
				dbg->static_sector_nodes += sector_nodes;
				if (opt_bucket)
					dbg->static_sector_nodes_opt += sector_nodes;
				else
					dbg->static_sector_nodes_noopt += sector_nodes;
			}

			// Determine visibility for static geometry hierrarhy
			for (auto& pair : m_sector_frustums)
			{
				xr_vector<CFrustum>& frustums = pair.val.first;
				if (frustums.empty())
					continue;

				if (frustums.size() == 1)
				{
					if (dbg)
					{
						++dbg->static_frustum_nodes;
						++dbg->static_add_root_calls;
						if (opt_bucket)
						{
							++dbg->static_frustum_nodes_opt;
							++dbg->static_add_root_calls_opt;
						}
						else
						{
							++dbg->static_frustum_nodes_noopt;
							++dbg->static_add_root_calls_noopt;
						}
					}
					add_Static((IRenderVisual*)pair.key->root(), frustums.front(), frustums.front().getMask());
					continue;
				}

				xr_vector<u32> masks;
				masks.reserve(frustums.size());
				for (CFrustum& frustum_node : frustums)
					masks.push_back(frustum_node.getMask());

				if (dbg)
				{
					dbg->static_frustum_nodes += u32(frustums.size());
					++dbg->static_add_root_calls;
					if (opt_bucket)
					{
						dbg->static_frustum_nodes_opt += u32(frustums.size());
						++dbg->static_add_root_calls_opt;
					}
					else
					{
						dbg->static_frustum_nodes_noopt += u32(frustums.size());
						++dbg->static_add_root_calls_noopt;
					}
				}

				add_Static_MultiFrustum((IRenderVisual*)pair.key->root(), frustums, masks);
			}
		}
	}
}

void CDSGraphManager::r_dsgraph_capture_lights()
{
	PROF_EVENT("r_dsgraph_capture_lights")
	g_SpatialSpaceLights->q_frustum
	(
		lstLights,
		ISpatial_DB::O_ORDERED,
		STYPE_LIGHTSOURCE,
		i_frustum
	);

#if	RENDER==R_R1
	std::sort(lstLights.begin(), lstLights.end(), [](const ISpatialShared& _1, const ISpatialShared& _2) noexcept
	{
		if (!_1.get() || !_2.get()) return false;

		return	_1->spatial.sphere.P.distance_to_sqr(Device.vCameraPosition_saved) < _2->spatial.sphere.P.distance_to_sqr(Device.vCameraPosition_saved);
	});
#endif

	for (ISpatialShared spatial : lstLights)
	{
		if (0 == spatial) continue;
		if (R4FullDetailRejectSpatial(spatial.get(), i_mask[CDSGraphManager::fl_normal])) continue;
		spatial->spatial_updatesector();
		CSector* sector = (CSector*)spatial->spatial.sector;
		if (0 == sector) continue;

		if (!i_extra_view && !RImplementation.HOM.visible(spatial->spatial.sphere)) continue;

		if ((spatial->spatial.type & STYPE_LIGHTSOURCE))
		{
			// lightsource
			if (light* L = (light*)(spatial->dcast_Light()))
			{
#if	RENDER==R_R1
				RImplementation.L_DB->add_light(L);
#else
				if (L->get_LOD() > ps_r2_shadow_lod_min && L->has_light_visible_from_sectors(*this))
				{
					RImplementation.Lights.add_light(L);
				}
#endif
			}
		}
	}
}

void CDSGraphManager::r_dsgraph_capture_dynamic(CObject* O, const xr_vector<ISpatialShared>* prepared, u64 revision)
{
	PROF_EVENT("r_dsgraph_capture_dynamic")
	const bool dbg_enabled = PortalTraverseDbg_Enabled();
	PortalTraverseDebugStats* dbg = dbg_enabled ? &PortalTraverseDbg_Get() : nullptr;
	const bool opt_bucket = PortalTraverseDbg_IsOptions(i_options);

	if (i_start)
	{
		if (psDeviceFlags.test(rsDrawDynamic))
		{
            bool reused = false;
            if (prepared)
            {
                xrSRWLockGuard guard(&g_SpatialSpace->db_lock, true);
                if (g_SpatialSpace->query_revision.load(std::memory_order_acquire) == revision)
                {
                    lstRenderables = *prepared;
                    reused = true;
                }
            }
            if (!reused)
            {
				// Traverse object database
				g_SpatialSpace->q_frustum
				(
					lstRenderables,
					ISpatial_DB::O_ORDERED,
					i_doptions,
					i_frustum
				);
            }
			if (dbg)
			{
				const u32 spatial_count = u32(lstRenderables.size());
				dbg->dynamic_spatials += spatial_count;
				if (opt_bucket)
					dbg->dynamic_spatials_opt += spatial_count;
				else
					dbg->dynamic_spatials_noopt += spatial_count;
			}
			set_Object();
#if	RENDER==R_R1
			if (i_mask[CDSGraphManager::fl_normal])//normal phase
			{
				std::sort(lstRenderables.begin(), lstRenderables.end(), [](const ISpatialShared& _1, const ISpatialShared& _2) noexcept
				{
					if (!_1.get() || !_2.get()) return false;

					return	_1->spatial.sphere.P.distance_to_sqr(Device.vCameraPosition_saved) < _2->spatial.sphere.P.distance_to_sqr(Device.vCameraPosition_saved);
				});

				if (ps_actor_shadow_flags.test(1))
					g_hud->Render_First(dcast_IPortalTraverser());

				r_dsgraph_capture_hud();
			}
#endif
			u32 uID_LTRACK = u32(-1);
			if (i_mask[CDSGraphManager::fl_normal])//normal phase
			{
				// update light-vis for current entity / actor
				if (CObject* O = g_pGameLevel->CurrentViewEntity())
				{
					if (!O->getDestroy())
					{
						if (CROS_impl* R = (CROS_impl*)O->ROS())
							R->update(O);
					}
				}

				RImplementation.uLastLTRACK++;
				if (!lstRenderables.empty())
				{
					uID_LTRACK = RImplementation.uLastLTRACK % lstRenderables.size();
#if	RENDER!=R_R1
					// update light-vis for selected entity
					// track lighting environment
					if (IRenderable* renderable = (IRenderable*)lstRenderables[uID_LTRACK]->dcast_Renderable())
					{
						if (CROS_impl* T = (CROS_impl*)renderable->renderable_ROS())
							T->update(renderable);
					}
#endif
				}

			}

			// Determine visibility for dynamic part of scene
			for (u32 o_it = 0; o_it < lstRenderables.size(); o_it++)
			{
				ISpatialShared spatial = lstRenderables[o_it];
				if (0 == spatial) continue;
				if (R4FullDetailRejectSpatial(spatial.get(), i_mask[CDSGraphManager::fl_normal])) continue;
				CSector* sector = (CSector*)spatial->spatial.sector;
				if (0 == sector) continue;

				if (i_mask[CDSGraphManager::fl_normal] && !i_extra_view && !RImplementation.HOM.visible(spatial->spatial.sphere))
					continue;

#if	RENDER==R_R1
				if ((spatial->spatial.type & STYPE_GLOW))
				{
					if (CGlow* glow = spatial->dcast_CGlow())
					{
						// It may be an glow
						RImplementation.L_Glows->add(glow);
					}
					continue;
				}
#endif

//				if ((spatial->spatial.type & STYPE_LIGHTSOURCE))
//				{
//					// lightsource
//					if (light* L = (light*)(spatial->dcast_Light()))
//					{
//#if	RENDER==R_R1
//						RImplementation.L_DB->add_light(L);
//#else
//						if (L->get_LOD() > EPS_L && L->has_light_visible_from_sectors(PT))
//						{
//							RImplementation.Lights.add_light(L);
//						}
//#endif
//					}
//					continue;
//				}

				if(!(spatial->spatial.type & STYPE_RENDERABLE) && !(spatial->spatial.type & STYPE_PARTICLE) && !(spatial->spatial.type & STYPE_RENDERABLESHADOW))
					continue;
				if (!is_sector_visible(sector))
					continue;

				for (CFrustum& frustum : m_sector_frustums.find(sector)->val.first)
				{
					if (dbg)
					{
						++dbg->dynamic_frustum_tests;
						if (opt_bucket)
							++dbg->dynamic_frustum_tests_opt;
						else
							++dbg->dynamic_frustum_tests_noopt;
					}

					if (frustum.testSphere_dirty(spatial->spatial.sphere.P, spatial->spatial.sphere.R))
					{
						if (dbg)
						{
							++dbg->dynamic_frustum_hits;
							if (opt_bucket)
								++dbg->dynamic_frustum_hits_opt;
							else
								++dbg->dynamic_frustum_hits_noopt;
						}

						// renderable
						IRenderable* renderable = spatial->dcast_Renderable();
						if (0 == renderable) break;

						if (O && O->dcast_Renderable() == renderable) break;

						// Rendering
#if	RENDER==R_R1
						if (i_mask[CDSGraphManager::fl_normal] && o_it == uID_LTRACK && renderable->renderable_ROS())
						{
							// track lighting environment
							if(CROS_impl* T = (CROS_impl*)renderable->renderable_ROS())
								T->update(renderable);
						}
#endif
						if (i_mask[CDSGraphManager::fl_normal] && !(spatial->spatial.type & STYPE_PARTICLE))
							set_Object(renderable);

						renderable->renderable_Render(dcast_IPortalTraverser());
						if (dbg)
						{
							++dbg->dynamic_rendered;
							if (opt_bucket)
								++dbg->dynamic_rendered_opt;
							else
								++dbg->dynamic_rendered_noopt;
						}

						if (i_mask[CDSGraphManager::fl_normal] && !(spatial->spatial.type & STYPE_PARTICLE))
							set_Object();
						break;
					}
				}
			}
		}
	}
}

void CDSGraphManager::r_dsgraph_capture(bool lights, bool dynamic, CObject* O)
{
	PROF_EVENT("r_dsgraph_capture")
	r_dsgraph_capture_static();

	if(lights)
		r_dsgraph_capture_lights();

	if (dynamic)
		r_dsgraph_capture_dynamic(O);
}
