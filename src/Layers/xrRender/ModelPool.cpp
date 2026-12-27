#include "stdafx.h"
#pragma hdrstop

#include "ModelPool.h"
#include "texture_history.h"
#if defined(USE_DX11) && !defined(_EDITOR)
#include "warm_io.h"
#include "svp_console.h"
#endif
#if defined(USE_DX11) && !defined(_EDITOR)
#include "dxRenderDeviceRender.h"
#include "ResourceManager.h"
#endif

#ifndef _EDITOR
#include "../../xrEngine/IGame_Persistent.h"
#include "../../xrEngine/IGame_Level.h"
#include "../../xrEngine/fmesh.h"
#include "fhierrarhyvisual.h"
#include "SkeletonAnimated.h"
#include "fvisual.h"
#include "fprogressive.h"
#include "fskinned.h"
#include "flod.h"
#include "ftreevisual.h"
#include "ParticleGroup.h"
#include "ParticleEffect.h"
#else
    #include "fmesh.h"
    #include "fvisual.h"
    #include "fprogressive.h"
    #include "ParticleEffect.h"
    #include "ParticleGroup.h"
	#include "fskinned.h"
    #include "fhierrarhyvisual.h"
    #include "SkeletonAnimated.h"
	#include "IGame_Persistent.h"
#endif

#ifndef _EDITOR
namespace
{
constexpr size_t model_manifest_entries = 256;
constexpr size_t model_manifest_bytes = model_manifest_entries * sizeof(string_path);
constexpr size_t model_warm_bytes = 32 * 1024 * 1024;
constexpr size_t model_warm_files = 64;
constexpr size_t hud_warm_bytes = 32 * 1024 * 1024;
constexpr size_t hud_warm_files = 48;

bool is_model_manifest_entry(const xr_string& name)
{
	return !name.empty() && name.size() < sizeof(string_path) - 5 &&
		name.front() != '\\' && name.front() != '/' &&
		name.find("..") == xr_string::npos && name.find(':') == xr_string::npos &&
		std::all_of(name.begin(), name.end(), [](unsigned char ch) { return ch >= 32 && ch != 127; });
}
#if defined(USE_DX11)
constexpr size_t warm_texture_mib = 1024 * 1024;
constexpr u64 learned_reserve = 384ull * warm_texture_mib;
// Only reduce speculative budgets. Never allocate a dummy reservation.
constexpr u64 extra_reserve(bool pip,u64 ramMB,u64 budgetMB,u64 peakMB)
{
    const u64 base=budgetMB<=8192 ? 256 : 128;
    const u64 optic=pip ? (std::max)(base,(std::min)(peakMB,u64(1024))) : 0;
    const u64 pressure=ramMB<1024 ? 384 : ramMB<2048 ? 192 : ramMB<3072 ? 64 : 0;
    return (optic+pressure)*warm_texture_mib;
}
// Only retain existing references through brief dips. Never spend the reserve.
inline u64 optic_limit(bool enabled,u64 ram,u64 freeBytes,u64 held,u64 target,u32& pressure,bool& admit)
{
    admit=false;
    if (!enabled || ram<3072 || freeBytes<=learned_reserve) {
        pressure=0;
        return 0;
    }
    if (target>=held) {
        pressure=0;
        admit=target>held;
        return target;
    }
    if (pressure<2) { ++pressure; return held; }
    return target;
}
constexpr u64 learned_limit(u64 freeBytes, u64 held)
{
	// DXGI already includes resident textures. Add back our estimated charge once.
	if (freeBytes <= learned_reserve) return 0;
	const u64 share = (freeBytes - learned_reserve + held) / 4;
	return share < 384ull * warm_texture_mib ? share : 384ull * warm_texture_mib;
}
constexpr u64 hud_limit(u64 headroom, u64 held)
{
    if (headroom <= learned_reserve) return 0;
    const u64 share=(headroom-learned_reserve+held)/3;
    return (std::min)(share, u64(192)*warm_texture_mib);
}
constexpr size_t world_texture_queue_limit = 384;
constexpr size_t hud_texture_queue_limit = 96;

constexpr size_t motion_warm_bytes = 32 * 1024 * 1024;
constexpr size_t motion_warm_attempts = 128;
constexpr size_t dependencies_per_model = 24;

void collect_motion_names(u32 type, const u8* data, size_t size, xr_vector<xr_string>& motions)
{
	u32 entries = 1;
	if (type == OGF_S_MOTION_REFS2)
	{
		if (size < sizeof(entries))
			return;
		memcpy(&entries, data, sizeof(entries));
		data += sizeof(entries);
		size -= sizeof(entries);
	}
	const char* start = reinterpret_cast<const char*>(data);
	const char* const limit = start + size;
	for (u32 i = 0; i < entries && start < limit && motions.size() < dependencies_per_model; ++i)
	{
		const auto* end = static_cast<const char*>(memchr(start, 0, limit - start));
		if (!end)
			return;

		while (start < end && motions.size() < dependencies_per_model)
		{
			const char* const next = type == OGF_S_MOTION_REFS ? std::find(start, end, ',') : end;
			const char* last = next;
			while (start < last && (*start == ' ' || *start == '\t'))
				++start;
			while (start < last && (last[-1] == ' ' || last[-1] == '\t'))
				--last;
			xr_string name(start, size_t(last - start));
			if (is_model_manifest_entry(name) && name.find_first_of("*?") == xr_string::npos)
				motions.push_back(std::move(name));
			start = next == end ? end : next + 1;
		}
		start = end + 1;
	}
}

// Inspect only dependency names and embedded children in length-prefixed OGF chunks.
void collect_model_dependencies(const u8* data, size_t size, xr_vector<xr_string>& textures,
	xr_vector<xr_string>& motions, unsigned depth = 0)
{
	while (size >= 8 && (textures.size() < dependencies_per_model || motions.size() < dependencies_per_model))
	{
		u32 type, length;
		memcpy(&type, data, sizeof(type));
		memcpy(&length, data + 4, sizeof(length));
		data += 8;
		size -= 8;
		if (length > size)
			return;

		if (type == OGF_TEXTURE && length && textures.size() < dependencies_per_model)
		{
			const char* name = reinterpret_cast<const char*>(data);
			const auto* end = static_cast<const char*>(memchr(name, 0, length));
			if (end && end - name < sizeof(string_path) - 5)
			{
				xr_string texture(name, size_t(end - name));
				if (is_model_manifest_entry(texture) && texture.find('$') == xr_string::npos && texture != "null")
					textures.push_back(std::move(texture));
			}
		}
		else if ((type == OGF_S_MOTION_REFS || type == OGF_S_MOTION_REFS2) &&
			motions.size() < dependencies_per_model)
			collect_motion_names(type, data, length, motions);
		else if (type == OGF_CHILDREN && depth < 8)
		{
			for (size_t offset = 0; offset + 8 <= length && (textures.size() < dependencies_per_model || motions.size() < dependencies_per_model);)
			{
				u32 child_type, child_length;
				memcpy(&child_type, data + offset, sizeof(child_type));
				memcpy(&child_length, data + offset + 4, sizeof(child_length));
				offset += 8;
				if (child_length > length - offset)
					break;
				if (!(child_type & CFS_CompressMark))
					collect_model_dependencies(data + offset, child_length, textures, motions, depth + 1);
				offset += child_length;
			}
		}
		data += length;
		size -= length;
	}
}
#endif

}

void CModelPool::BeginLevelModelWarmup()
{
	EndLevelModelWarmup();
	const shared_str level_name = g_pGameLevel->name();
	if (!level_name.size())
		return;

	u32 level_key = 2166136261u;
	for (const char* ch = level_name.c_str(); *ch; ++ch)
		level_key = (level_key ^ static_cast<u8>(*ch)) * 16777619u;

	string_path filename;
	xr_sprintf(filename, "cache\\gra_model_warmup_%08x.txt", level_key);
	FS.update_path(m_warm_manifest, "$app_data_root$", filename);
	const int manifest_size = FS.file_length(m_warm_manifest);
	if (manifest_size > 0 && size_t(manifest_size) <= model_manifest_bytes)
	{
		if (IReader* manifest = FS.r_open(m_warm_manifest))
		{
			const char* start = static_cast<const char*>(manifest->pointer());
			const char* const end = start + manifest->length();
			while (start < end && m_warm_candidates.size() < model_manifest_entries)
			{
				const auto line_end = std::find(start, end, '\n');
				xr_string name(start, size_t(line_end - start));
				if (!name.empty() && name.back() == '\r')
					name.pop_back();
				if (is_model_manifest_entry(name))
					m_warm_candidates.push_back(std::move(name));
				start = line_end == end ? end : line_end + 1;
			}
			FS.r_close(manifest);
		}
	}

#if defined(USE_DX11)
	m_hud_texture_requests.emplace_back("ui\\ui_pda2");
	m_hud_texture_requests.emplace_back("ui\\ui_pda_battery");
	texture_history::begin(level_key,m_learned_texture_requests,&m_optic_requests);
    // Warm mapped DDS pages separately. Keep the texture residency budget intact.
    for (const auto& key : m_learned_texture_requests) {
        if (key.compare(0,4,"wpn\\")==0 && m_dds_pages.size()<64)
            m_dds_pages.push_back(key);
    }
	m_warm_vram_next_poll = Device.dwTimeGlobal;
#endif
	xrSRWLockGuard lock(m_warm_lock);
	m_warm_event = CreateEvent(nullptr, FALSE, FALSE, nullptr);
	if (m_warm_event)
		m_warm_worker = thread_spawn_ex(WarmModelFiles, "GRA Model Warmup", 0, this);
}

void CModelPool::EndLevelModelWarmup()
{
	if (m_warm_worker)
	{
		m_stop_warming.store(true, std::memory_order_relaxed);
		SetEvent(m_warm_event);
		R_ASSERT(WaitForSingleObject(m_warm_worker, INFINITE) == WAIT_OBJECT_0);
	}
	{
		xrSRWLockGuard lock(m_warm_lock);
		if (m_warm_worker)
			CloseHandle(m_warm_worker);
		if (m_warm_event)
			CloseHandle(m_warm_event);
		m_warm_worker = nullptr;
		m_warm_event = nullptr;
		m_stop_warming.store(false, std::memory_order_relaxed);
	}
#if defined(USE_DX11)
	texture_history::finish();
	m_learned_texture_requests.clear();
	m_learned_texture_bytes = 0;
	if (!m_warm_textures.empty() || !m_learned_textures.empty() || m_warm_manifest[0])
	{
		if (auto* resources = dxRenderDeviceRender::Instance().Resources)
			resources->FinishTextureWarmup();
	}
	m_warm_textures.clear();
    m_optic_requests.clear();
    m_deferred_warm.clear();
    m_retry_counts.clear();
    m_optic_held.clear();
    m_optic_bytes=m_optic_budget=0;
    m_optic_pressure=0;
    m_optic_admit=false;
    m_drop_optional=false;
    m_learned_textures.clear();
    m_hud_resident.clear();
    m_dds_pages.clear();
    m_hud_budget=0;
	m_learned_budget = 0;
	m_warm_vram_next_poll = 0;
	m_world_texture_bytes = 0;
	m_hud_texture_bytes = 0;
	m_warm_vram_headroom = 0;
	m_loot_checked = false;
#endif

	xrSRWLockGuard lock(m_warm_lock);
	if (m_warm_manifest[0] && !m_warm_observed.empty())
	{
		for (const auto& old : m_warm_candidates)
		{
			if (m_warm_observed.size() >= model_manifest_entries)
				break;
			if (m_warm_seen.insert(old).second)
				m_warm_observed.push_back(old);
		}

		string_path temp;
		xr_sprintf(temp, "%s.tmp", m_warm_manifest);
		if (IWriter* manifest = FS.w_open_ex(temp))
		{
			for (const auto& model : m_warm_observed)
				manifest->w_string(model.c_str());
			FS.w_close(manifest);
			FS.file_rename(temp, m_warm_manifest);
		}
	}

	m_warm_manifest[0] = 0;
	m_warm_candidates.clear();
	m_warm_observed.clear();
	m_warm_seen.clear();
	m_warm_reads.clear();
	m_hud_warm_reads.clear();
	m_hud_warm_requests.clear();
	m_hud_warm_requested.clear();
#if defined(USE_DX11)
	m_warm_motion_reads.clear();
	m_warm_motion_attempts.clear();
	m_world_texture_requests.clear();
	m_hud_texture_requests.clear();
#endif
}

void CModelPool::QueueHudModelWarmup(LPCSTR requested)
{
	if (!requested || !*requested)
		return;

	xr_string name(requested);
	for (auto& ch : name)
		ch = ch == '/' ? '\\' : char(tolower(static_cast<unsigned char>(ch)));
	if (name.size() >= 4 && name.compare(name.size() - 4, 4, ".ogf") == 0)
		name.resize(name.size() - 4);
	if (!is_model_manifest_entry(name))
		return;

	xrSRWLockGuard lock(m_warm_lock);
	if (m_warm_worker && !m_stop_warming.load(std::memory_order_relaxed) &&
		m_hud_warm_requested.size() < hud_warm_files &&
		m_hud_warm_requested.insert(name).second)
	{
		if (name.find("attachments\\scopes\\")!=xr_string::npos)
            m_hud_warm_requests.push_front(std::move(name));
        else m_hud_warm_requests.push_back(std::move(name));
		SetEvent(m_warm_event);
	}
}

void CModelPool::WarmModelFiles(void* context)
{
	PROF_THREAD("GRA Model Warmup");
	SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
	auto& models = *static_cast<CModelPool*>(context);
	size_t world_bytes_left = model_warm_bytes;
	size_t hud_bytes_left = hud_warm_bytes;
	size_t world_warmed = 0;
	size_t hud_warmed = 0;
	size_t world_index = 0;
#if defined(USE_DX11)
	size_t motion_bytes_left = motion_warm_bytes;
    warm_io::page_budget pages;
#endif
	while (!models.m_stop_warming.load(std::memory_order_relaxed))
	{
		xr_string name;
		bool hud = false, page_request = false;
		{
			xrSRWLockGuard lock(models.m_warm_lock);
			if (!models.m_hud_warm_requests.empty())
			{
				name = std::move(models.m_hud_warm_requests.front());
				models.m_hud_warm_requests.pop_front();
				hud = true;
			}
#if defined(USE_DX11)
            else if (!models.m_dds_pages.empty() && pages.remaining) {
                name=std::move(models.m_dds_pages.front());
                models.m_dds_pages.pop_front();
                page_request=true;
            }
#endif
			else if (world_index < models.m_warm_candidates.size() && world_warmed < model_warm_files)
				name = models.m_warm_candidates[world_index++];
		}
#if defined(USE_DX11)
        if (page_request) { pages.prefetch(name); continue; }
#endif
		if (name.empty())
		{
            const DWORD wake=WaitForSingleObject(models.m_warm_event, 500);
            if (wake!=WAIT_TIMEOUT && wake!=WAIT_OBJECT_0)
				break;
			continue;
		}

		auto& bytes_left = hud ? hud_bytes_left : world_bytes_left;
		auto& reads = hud ? models.m_hud_warm_reads : models.m_warm_reads;
		string_path filename;
		xr_sprintf(filename, "%s.ogf", name.c_str());
		string_path resolved;
		if (!FS.exist(resolved, "$game_meshes$", filename))
			continue;

		const int file_size = FS.file_length(resolved);
		if (file_size <= 0 || size_t(file_size) > bytes_left)
			continue;

		{
			xrSRWLockGuard lock(models.m_warm_lock, true);
			if (models.m_warm_seen.find(name) != models.m_warm_seen.end() || reads.find(resolved) != reads.end())
				continue;
		}

		IReader* source = FS.r_open(resolved);
		if (!source)
			continue;
		if (source->length() != file_size)
		{
			FS.r_close(source);
			continue;
		}
		xr_vector<u8> bytes(file_size);
		source->r(bytes.data(), file_size);
		FS.r_close(source);
		bytes_left -= size_t(file_size);
		++(hud ? hud_warmed : world_warmed);

#if defined(USE_DX11)
		xr_vector<xr_string> textures;
		xr_vector<xr_string> motions;
        // A world manifest entry must not reintroduce speculative inventory texture loads.
        if (hud || (name.find("\\wpn_addon_world_models\\wpn_scope_")==xr_string::npos &&
                    name.find("\\wpn_upgrade\\wpn_scope_")==xr_string::npos))
            collect_model_dependencies(bytes.data(), bytes.size(), textures, motions);
        if(hud)
            std::stable_partition(textures.begin(),textures.end(),[](const xr_string& key){
                return key.find("scope_reticles")!=xr_string::npos;
            });
#endif
		{
			xrSRWLockGuard lock(models.m_warm_lock);
			if (models.m_warm_seen.find(name) == models.m_warm_seen.end())
				reads.emplace(resolved, std::move(bytes));
#if defined(USE_DX11)
			auto& requests = hud ? models.m_hud_texture_requests : models.m_world_texture_requests;
			const size_t limit = hud ? hud_texture_queue_limit : world_texture_queue_limit;
			for (auto& texture : textures)
			{
				if (requests.size() >= limit)
					break;
                if (hud && texture.find("scope_reticles")!=xr_string::npos)
                    requests.push_front(std::move(texture));
                else requests.push_back(std::move(texture));
			}
#endif
		}
#if defined(USE_DX11)
		models.WarmMotionFiles(motions, motion_bytes_left);
#endif
	}
}

#if defined(USE_DX11)
void CModelPool::WarmMotionFiles(const xr_vector<xr_string>& names, size_t& bytes_left)
{
	PROF_EVENT("ModelWarmup.ReadMotions");
	for (const auto& name : names)
	{
		if (!bytes_left || m_stop_warming.load(std::memory_order_relaxed) ||
			m_warm_motion_attempts.size() >= motion_warm_attempts)
			break;

		string_path resolved;
		if (!FS.exist(resolved, "$game_meshes$", name.c_str(), ".omf") ||
			!m_warm_motion_attempts.emplace(resolved).second)
			continue;

		const int size = FS.file_length(resolved);
		if (size <= 0 || size_t(size) > bytes_left)
			continue;
		IReader* source = FS.r_open(resolved);
		if (!source)
			continue;
		if (source->length() != size)
		{
			FS.r_close(source);
			continue;
		}

		xr_vector<u8> bytes(size);
		source->r(bytes.data(), size);
		FS.r_close(source);
		bytes_left -= size_t(size);

		xrSRWLockGuard lock(m_warm_lock);
		m_warm_motion_reads.emplace(resolved, std::move(bytes));
	}
}

bool CModelPool::TakeWarmMotion(LPCSTR path, xr_vector<u8>& bytes)
{
	xrSRWLockGuard lock(m_warm_lock);
	const auto found = m_warm_motion_reads.find(path);
	if (found == m_warm_motion_reads.end())
		return false;

	bytes = std::move(found->second);
	m_warm_motion_reads.erase(found);
	return true;
}

void CModelPool::DeferWarm(const xr_string& key,u64 charge,bool optic)
{
    if (charge>(optic ? 96u : 256u)*warm_texture_mib || m_deferred_warm.size()>=320) return;
    if (m_retry_counts.size()>=384 && !m_retry_counts.count(key)) return;
    auto& attempts=m_retry_counts[key];
    if (attempts>=3) return;
    const u32 delay=2000u<<attempts;
    ++attempts;
    m_deferred_warm.push_back({key,charge,Device.dwTimeGlobal+delay,optic});
}

void CModelPool::ResumeWarm()
{
    if (m_drop_optional || m_warm_vram_headroom<=learned_reserve) return;
    // Rotate a bounded slice per budget sample. No file lookups until a request fits.
    const size_t count=(std::min)(size_t(12),size_t(m_deferred_warm.size()));
    for (size_t i=0;i<count;++i) {
        auto job=std::move(m_deferred_warm.front());
        m_deferred_warm.pop_front();
        const u64 held=job.optic ? m_optic_bytes : m_learned_texture_bytes;
        const u64 budget=job.optic ? m_optic_budget : m_learned_budget;
        auto& queue=job.optic ? m_optic_requests : m_learned_texture_requests;
        if ((!job.optic || m_optic_admit) && s32(Device.dwTimeGlobal-job.due)>=0 && held+job.charge<=budget &&
            learned_reserve+job.charge<=m_warm_vram_headroom && queue.size()<8) {
            queue.push_back(std::move(job.name));
            break;
        }
        m_deferred_warm.push_back(std::move(job));
    }
}

void CModelPool::PumpTextureQueue(xr_deque<xr_string>& requests, u64& used, u64 budget)
{
	// Submit a small batch to the existing texture worker pool.
	auto* resources = dxRenderDeviceRender::Instance().Resources;
	const bool optic=&requests==&m_optic_requests;
    const bool learned = optic || &requests == &m_learned_texture_requests;
    const bool hud = &requests == &m_hud_texture_requests;
	const u64 minimum_reserve = (learned || &requests==&m_hud_texture_requests) ? learned_reserve : 128 * warm_texture_mib;
	for (unsigned i = 0; i < (learned ? 1u : 2u); ++i)
	{
		if (m_warm_vram_headroom <= minimum_reserve || used > budget || (!hud && used==budget))
			break;

		xr_string name;
		{
			xrSRWLockGuard lock(m_warm_lock);
			if (requests.empty())
				break;
			name = std::move(requests.front());
			requests.pop_front();
		}
		if (name.size() >= 4 && name.compare(name.size() - 4, 4, ".dds") == 0)
			name.resize(name.size() - 4);
		if (!is_model_manifest_entry(name) || name.find('$') != xr_string::npos)
			continue;

		string_path dds;
		if (!FS.exist(dds, "$game_textures$", name.c_str(), ".dds"))
			continue;
		string_path alternate;
		if (learned && (FS.exist(alternate,"$game_textures$",name.c_str(),".ogm") ||
			FS.exist(alternate,"$game_textures$",name.c_str(),".avi") ||
			FS.exist(alternate,"$game_textures$",name.c_str(),".seq") ||
			FS.exist(alternate,"$game_textures$",name.c_str(),".gif"))) continue;
		const int size = FS.file_length(dds);
		if (size <= 0)
			continue;
		const u64 charge = 2 * u64(size);
        if (hud && charge<=budget && charge>budget-used && !m_hud_resident.empty()) {
            // Evict one speculative reference at a time. DXGI must confirm freed memory.
            used-=m_hud_resident.front().charge;
            m_hud_resident.pop_front();
            xrSRWLockGuard lock(m_warm_lock);
            requests.push_front(std::move(name));
            break;
        }
		if (charge > budget - used || charge > m_warm_vram_headroom - minimum_reserve)
		{
			if (learned) {
                DeferWarm(name,charge,optic);
            }
			continue;
		}

		// An already live optic texture needs only a bounded retention reference.
        ref_texture texture;
        if (optic) {
            texture=resources->TryAcquireTexture(name.c_str());
            if (texture) {
                const auto held=[&](const LearnedTexture& t){ return t.texture._get()==texture._get(); };
                if (std::any_of(m_optic_held.begin(),m_optic_held.end(),held) ||
                    std::any_of(m_learned_textures.begin(),m_learned_textures.end(),held)) continue;
            }
        }
        if (!texture) texture=resources->PrefetchTextureResident(name.c_str());
        if (texture)
		{
			used += charge;
			m_warm_vram_headroom -= charge;
			if (learned) {
				(optic ? m_optic_held : m_learned_textures).push_back(LearnedTexture{texture, charge});
                if (!optic) {
                    texture_history::feedback(name.c_str(),false);
                    texture->warmGeneration.store(texture_history::generation.load());
                }
				continue;
			}

            if (hud) {
                m_hud_resident.push_back(LearnedTexture{texture,charge});
            } else m_warm_textures.push_back(texture);
			const auto bump = resources->m_textures_description.GetBumpName(texture->cName);
			if (bump.size())
			{
				xrSRWLockGuard lock(m_warm_lock);
				const auto limit = &requests == &m_hud_texture_requests ? hud_texture_queue_limit : world_texture_queue_limit;
				if (requests.size() + 2 <= limit)
				{
                    if (hud) requests.emplace_front(bump.c_str());
                    else requests.emplace_back(bump.c_str());
					xr_string height(bump.c_str());
					height += '#';
					requests.push_back(std::move(height));
				}
			}
		}
	}
}

// The sequence loader owns all frames. Never estimate its cost from frame 1 alone.
static u64 loot_sequence_charge(const char* key)
{
    string_path seq;
    if (!FS.exist(seq,"$game_textures$",key,".seq")) return 0;
    const int size=FS.file_length(seq);
    if (size<=0 || size>4096) return 0;
    IReader* reader=FS.r_open(seq);
    if (!reader) return 0;
    const auto charge=[&]() -> u64 {
        const char* pos=static_cast<const char*>(reader->pointer());
        if (!pos || reader->length()!=size) return 0;
        const char* end=pos+size;
        auto next=[&](){
            const char* first=pos;
            while (pos<end && *pos!='\n' && *pos!='\r') ++pos;
            xr_string line(first,size_t(pos-first));
            while (pos<end && (*pos=='\n' || *pos=='\r')) ++pos;
            return line;
        };
        if (next()!="26") return 0;
        u64 total=0;
        for (unsigned i=1;i<=13;++i) {
            string_path frame,path;
            xr_sprintf(frame,"ui\\loot_searching\\half_circle_colored\\icon_looting_%02ub",i);
            if(next()!=frame || !FS.exist(path,"$game_textures$",frame,".dds")) return 0;
            const int bytes=FS.file_length(path);
            if (bytes<=0 || bytes>512*1024) return 0;
            total+=2ull*bytes;
        }
        return pos==end ? total : 0;
    }();
    FS.r_close(reader);
    return charge;
}

void CModelPool::PumpWarmTextures()
{
	if (!m_warm_manifest[0] || !Device.b_is_Ready || !HW.m_pAdapter ||
		!dxRenderDeviceRender::Instance().Resources)
		return;

	PROF_EVENT("ModelWarmup.PumpTextures");
	if (g_pGameLevel && g_pGameLevel->bReady && !Device.dwPrecacheFrame)
		texture_history::enable_learning();
	constexpr u64 minimum_reserve = 128 * warm_texture_mib;
	if (!m_warm_vram_next_poll || s32(Device.dwTimeGlobal - m_warm_vram_next_poll) >= 0)
	{
		m_warm_vram_next_poll = Device.dwTimeGlobal + 500;
        m_warm_vram_headroom = 0;
        u64 budgetMB=0;
        IDXGIAdapter3* adapter = nullptr;
		if (SUCCEEDED(HW.m_pAdapter->QueryInterface(__uuidof(IDXGIAdapter3), reinterpret_cast<void**>(&adapter))))
		{
			DXGI_QUERY_VIDEO_MEMORY_INFO info{};
			if (SUCCEEDED(adapter->QueryVideoMemoryInfo(0, DXGI_MEMORY_SEGMENT_GROUP_LOCAL, &info)) &&
				info.Budget > info.CurrentUsage)
            {
                m_warm_vram_headroom = info.Budget - info.CurrentUsage;
                budgetMB=info.Budget/warm_texture_mib;
            }
			adapter->Release();
		}

        MEMORYSTATUSEX memory{};
        memory.dwLength=sizeof(memory);
        const u64 ramMB=GlobalMemoryStatusEx(&memory) ? memory.ullAvailPhys/warm_texture_mib : 0;
        const u64 rawFree=m_warm_vram_headroom;
        const u64 extra=extra_reserve(Device.true_pip_supported && scope_svp_enabled,ramMB,budgetMB,texture_history::peak_mb);
        // Keep the existing per-queue floor. Drop learned and HUD references
        // incrementally before touching the world cache under severe pressure.
        m_warm_vram_headroom=m_warm_vram_headroom>extra ? m_warm_vram_headroom-extra : 0;
        if (ramMB<1536) m_warm_vram_headroom=0;
		const u64 limit = learned_limit(m_warm_vram_headroom, m_learned_texture_bytes+m_optic_bytes);
        // Admit at most one new candidate from recent optic passes per sample.
        if (Device.true_pip_supported && scope_svp_enabled && ramMB>=3072 &&
            !texture_history::live.empty() && m_optic_requests.size()<64) {
            auto key=std::move(texture_history::live.front());
            texture_history::live.pop_front();
            if (!m_retry_counts.count(key) &&
                std::find(m_optic_requests.begin(),m_optic_requests.end(),key)==m_optic_requests.end()) {
                m_optic_requests.push_front(std::move(key));
            }
        }
        const bool opticPending=std::any_of(m_deferred_warm.begin(),m_deferred_warm.end(),
            [](const DeferredWarm& job){return job.optic;});
        const bool opticEnabled=Device.true_pip_supported && scope_svp_enabled &&
            (opticPending || !m_optic_requests.empty() || !m_optic_held.empty());
        const u64 target=(std::min)(limit/3,u64(96)*warm_texture_mib);
        m_optic_budget=optic_limit(opticEnabled,ramMB,rawFree,m_optic_bytes,target,
            m_optic_pressure,m_optic_admit);
		const u64 hits=(std::min)(texture_history::useful.load(),8u);
        m_learned_budget=(std::min)(limit>m_optic_budget ? limit-m_optic_budget : u64(0),(128+16*hits)*warm_texture_mib);
        ResumeWarm();
        m_hud_budget=hud_limit(m_warm_vram_headroom,m_hud_texture_bytes);
        if (m_warm_vram_headroom <= minimum_reserve)
        {
            // Active shaders and in-flight loads have their own references.
            // Keep the conservative charge until all optional world refs drain.
            m_drop_optional=true;
		}
	}

    if (m_drop_optional) {
        for (int n=0;n<4 && !m_warm_textures.empty();++n) m_warm_textures.pop_back();
        if (m_warm_textures.empty() && m_hud_resident.empty()) {
            m_world_texture_bytes=m_hud_texture_bytes=0;
            m_drop_optional=false;
        }
    }
    if (!m_drop_optional && !m_loot_checked && m_warm_vram_headroom>learned_reserve+16*warm_texture_mib) {
        m_loot_checked=true;
        const char* key="ui\\loot_searching\\half_circle_colored\\icon_looting_01b";
        const u64 charge=loot_sequence_charge(key);
        if (charge && m_hud_texture_bytes+charge<=32*warm_texture_mib) {
            if (auto t=dxRenderDeviceRender::Instance().Resources->PrefetchTextureResident(key)) {
                m_warm_textures.push_back(t);
                m_hud_texture_bytes+=charge;
                m_warm_vram_headroom-=charge;
            }
        }
    }
    for (unsigned i=0;i<2 && (m_drop_optional || m_hud_texture_bytes>m_hud_budget) && !m_hud_resident.empty();++i) {
        m_hud_texture_bytes-=m_hud_resident.front().charge;
        m_hud_resident.pop_front();
    }
    if (!m_drop_optional && m_warm_vram_headroom>learned_reserve && m_hud_budget)
        PumpTextureQueue(m_hud_texture_requests,m_hud_texture_bytes,m_hud_budget);
	// Lowest ranked candidates are at the back. Never assume a released reference
	// immediately frees GPU memory. Only the next DXGI sample restores headroom.
	for (unsigned i = 0; i < 2 && m_learned_texture_bytes > m_learned_budget && !m_learned_textures.empty(); ++i)
	{
        const auto& item=m_learned_textures.back();
        DeferWarm(*item.texture->cName,item.charge,false);
        m_learned_texture_bytes -= item.charge;
		m_learned_textures.pop_back();
	}
    for (unsigned i=0;i<2 && m_optic_bytes>m_optic_budget && !m_optic_held.empty();++i) {
        const auto& item=m_optic_held.back();
        DeferWarm(*item.texture->cName,item.charge,true);
        m_optic_bytes-=item.charge;
        m_optic_held.pop_back();
    }
    if (!m_drop_optional && m_optic_admit && m_optic_budget && !m_optic_requests.empty() && !(Device.dwFrame%4))
        PumpTextureQueue(m_optic_requests,m_optic_bytes,m_optic_budget);
    else if (!m_drop_optional)
        PumpTextureQueue(m_learned_texture_requests, m_learned_texture_bytes, m_learned_budget);
	if (!m_drop_optional) PumpTextureQueue(m_world_texture_requests, m_world_texture_bytes, 96 * warm_texture_mib);
}
#endif

bool CModelPool::TakeWarmModel(LPCSTR name, LPCSTR path, xr_vector<u8>& bytes)
{
	xrSRWLockGuard lock(m_warm_lock);
	if (!m_warm_manifest[0])
		return false;

	if (m_warm_observed.size() < model_manifest_entries && is_model_manifest_entry(name) &&
		m_warm_seen.insert(name).second)
		m_warm_observed.emplace_back(name);

	const auto hud = m_hud_warm_reads.find(path);
	if (hud != m_hud_warm_reads.end())
	{
		bytes = std::move(hud->second);
		m_hud_warm_reads.erase(hud);
		return true;
	}

	const auto found = m_warm_reads.find(path);
	if (found == m_warm_reads.end())
		return false;
	bytes = std::move(found->second);
	m_warm_reads.erase(found);
	return true;
}
#endif

dxRender_Visual* CModelPool::Instance_Create(u32 type)
{
	dxRender_Visual* V = NULL;

	// Check types
	switch (type)
	{
	case MT_NORMAL: // our base visual
		V = xr_new<Fvisual>();
		break;
	case MT_HIERRARHY:
		V = xr_new<FHierrarhyVisual>();
		break;
	case MT_PROGRESSIVE: // dynamic-resolution visual
		V = xr_new<FProgressive>();
		break;
	case MT_SKELETON_ANIM:
		V = xr_new<CKinematicsAnimated>();
		break;
	case MT_SKELETON_RIGID:
		V = xr_new<CKinematics>();
		break;
	case MT_SKELETON_GEOMDEF_PM:
		V = xr_new<CSkeletonX_PM>();
		break;
	case MT_SKELETON_GEOMDEF_ST:
		V = xr_new<CSkeletonX_ST>();
		break;
	case MT_PARTICLE_EFFECT:
		V = xr_new<PS::CParticleEffect>();
		break;
	case MT_PARTICLE_GROUP:
		V = xr_new<PS::CParticleGroup>();
		break;
#ifndef _EDITOR
	case MT_LOD:
		V = xr_new<FLOD>();
		break;
	case MT_TREE_ST:
		V = xr_new<FTreeVisual_ST>();
		break;
	case MT_TREE_PM:
		V = xr_new<FTreeVisual_PM>();
		break;
#endif
	default:
		FATAL("Unknown visual type");
		break;
	}
	R_ASSERT(V);
	V->Type = type;
	return V;
}

dxRender_Visual* CModelPool::Instance_Duplicate(dxRender_Visual* V)
{
	R_ASSERT(V);
	dxRender_Visual* N = Instance_Create(V->Type);
	N->Copy(V);
	N->Spawn();
	{
		// inc ref counter
		xrSRWLockGuard g(ModelsLock, true);
		auto it = std::lower_bound(Models.begin(), Models.end(), V, std::less<>{});
		if (it != Models.end() && it->model == V)
		{
			it->refs++;
		}
		return N;
	}
}

dxRender_Visual* CModelPool::Instance_Load(const char* N, BOOL allow_register, bool assert)
{
	dxRender_Visual* V;
	string_path fn;
	string_path name;

	// Add default ext if no ext at all
	if (0 == strext(N)) strconcat(sizeof(name), name, N, ".ogf");
	else xr_strcpy(name, sizeof(name), N);

	// Load data from MESHES or LEVEL
	if (!FS.exist(N))
	{
		if (!FS.exist(fn, "$level$", name))
			if (!FS.exist(fn, "$game_meshes$", name))
			{
#ifdef _EDITOR
				Msg("!Can't find model file '%s'.",name);
                return 0;
#else
				if (assert)	
					Debug.fatal(DEBUG_INFO, "Can't find model file '%s'.", name);
				else
					return nullptr;
#endif
			}
	}
	else
	{
		xr_strcpy(fn, N);
	}

	// Actual loading
#ifdef DEBUG
	if (bLogging)		Msg		("- Uncached model loading: %s",fn);
#endif // DEBUG

	const auto load_visual = [this, N](IReader* data) {
		ogf_header header;
		data->r_chunk_safe(OGF_HEADER, &header, sizeof(header));
		auto* visual = Instance_Create(header.type);
		visual->Load(N, data, 0);
		return visual;
	};

#ifndef _EDITOR
	xr_vector<u8> warm_bytes;
	if (TakeWarmModel(N, fn, warm_bytes))
	{
		PROF_EVENT("ModelWarmup.Hit");
		IReader data(warm_bytes.data(), int(warm_bytes.size()));
		V = load_visual(&data);
	}
	else
#endif
	{
		IReader* data = FS.r_open(fn);
		V = load_visual(data);
		FS.r_close(data);
	}
	g_pGamePersistent->RegisterModel(V);

	// Registration
	if (allow_register) 
		V = Instance_Register(N, V);

	return V;
}

dxRender_Visual* CModelPool::Instance_Load(LPCSTR name, IReader* data, BOOL allow_register)
{
	dxRender_Visual* V;

	ogf_header H;
	data->r_chunk_safe(OGF_HEADER, &H, sizeof(H));
	V = Instance_Create(H.type);
	V->Load(name, data, 0);

	// Registration
	if (allow_register) 
		V = Instance_Register(name, V);
	return V;
}

dxRender_Visual* CModelPool::Instance_Register(LPCSTR N, dxRender_Visual* V)
{
	// Registration
	shared_str S(N);
	xrSRWLockGuard g(ModelsLock);

	// Double-check for duplicate model
	for (auto& M : Models)
	{
		if (M.name == S)
		{
			// Increment the reference count
			M.refs++;

			// Destroy the redundant one we just loaded
			V->Release();
			xr_delete(V);

			// Return the existing model
			return M.model;
		}
	}

	ModelDef M;
	M.name = S;
	M.model = V;

	auto it = std::lower_bound(Models.begin(), Models.end(), V, std::less<>{});
	Models.insert(it, std::move(M));

	return V;
}


void CModelPool::Destroy()
{
	// Pool
	Pool.clear();

	// Registry
	while (!Registry.empty())
	{
		REGISTRY_IT it = Registry.begin();
		dxRender_Visual* V = (dxRender_Visual*)it->first;
		if (!V)
		{
			Registry.erase(it);
			continue;
		}
#ifdef _DEBUG
		Msg				("ModelPool: Destroy object: '%s'",*V->dbg_name);
#endif
		DeleteInternal(V,TRUE);
	}

	// Base/Reference
	{
		xrSRWLockGuard g(ModelsLock);
		for (auto& M : Models)
		{
			M.model->Release();
			xr_delete(M.model);
		}
		Models.clear();
	}

	// cleanup motions container
	g_pMotionsContainer->clean(false);
}

CModelPool::CModelPool()
{
	bLogging = TRUE;
	bForceDiscard = FALSE;
	bAllowChildrenDuplicate = TRUE;
	g_pMotionsContainer = xr_new<motions_container>();
}

CModelPool::~CModelPool()
{
#ifndef _EDITOR
	EndLevelModelWarmup();
#endif
	Destroy();
	xr_delete(g_pMotionsContainer);
}

dxRender_Visual* CModelPool::Instance_Find(LPCSTR N)
{
	shared_str S(N);
	dxRender_Visual* Model = 0;
	xrSRWLockGuard g(ModelsLock, true);

	for (auto& M : Models)
	{
		if (S == M.name)
		{
			Model = M.model;
			break;
		}
	}
	return Model;
}

dxRender_Visual* CModelPool::Create(const char* name, IReader* data, bool assert)
{
	PROF_EVENT("CModelPool::Create");
#ifdef _EDITOR
	if (!name||!name[0])	return 0;
#endif
	string_path low_name;
	VERIFY(xr_strlen(name)<sizeof(low_name));
	xr_strcpy(low_name, name);
	strlwr(low_name);
	if (strext(low_name)) *strext(low_name) = 0;
	// 0. Search POOL
	POOL_IT it = Pool.find(low_name);
	if (it != Pool.end())
	{
		// 1. Instance found
		dxRender_Visual* Model = it->second;
		Model->Spawn();
		Pool.erase(it);
		return Model;
	}
	else
	{
		// 1. Search for already loaded model (reference, base model)
		dxRender_Visual* Base;
		Base = Instance_Find(low_name);

		if (0 == Base)
		{
			// 2. If not found
			bAllowChildrenDuplicate = FALSE;
			if (data) Base = Instance_Load(low_name, data, TRUE);
			else Base = Instance_Load(low_name, TRUE, assert);
			if (!Base)
			{
				// If not found and assert is false, return nullptr
				return nullptr;
			}
			bAllowChildrenDuplicate = TRUE;
#ifdef _EDITOR
			if (!Base)		return 0;
#endif
		}
		// 3. If found - return (cloned) reference
		dxRender_Visual* Model;
		Model = Instance_Duplicate(Base);
		Registry.insert(mk_pair(Model, low_name));
		return Model;
	}
}

dxRender_Visual* CModelPool::CreateChild(LPCSTR name, IReader* data)
{
	string256 low_name;
	VERIFY(xr_strlen(name)<256);
	xr_strcpy(low_name, name);
	strlwr(low_name);
	if (strext(low_name)) *strext(low_name) = 0;

	// 1. Search for already loaded model
	dxRender_Visual* Base = Instance_Find(low_name);
	//.	if (0==Base) Base	 	= Instance_Load(name,data,FALSE);
	if (0 == Base)
	{
		if (data) Base = Instance_Load(low_name, data,FALSE);
		else Base = Instance_Load(low_name,FALSE);
	}

	dxRender_Visual* Model = bAllowChildrenDuplicate ? Instance_Duplicate(Base) : Base;
	return Model;
}

extern  xr_atomic_bool ENGINE_API g_bRendering; 

void CModelPool::DeleteInternal(dxRender_Visual* & V, BOOL bDiscard)
{
	VERIFY(!g_bRendering);
	if (!V) return;
	V->Depart();
	if (bDiscard || bForceDiscard)
	{
		Discard(V, TRUE);
	}
	else
	{
		//
		REGISTRY_IT it = Registry.find(V);
		if (it != Registry.end())
		{
			// Registry entry found - move it to pool and reset changed shader/texture if necessary
			xr_vector<IRenderVisual*>* children = V->get_children();
			if (children)
				for (auto* child : *children)
					child->ResetShaderTexture();
			else
				V->ResetShaderTexture();

			Pool.insert(mk_pair(it->second, V));
		}
		else
		{
			// Registry entry not-found - just special type of visual / particles / etc.
			xr_delete(V);
		}
	}
	V = NULL;
}

void CModelPool::DeleteDeffered(dxRender_Visual* &V)
{
	if (nullptr==V)
		return;

	xrCriticalSectionGuard guard(&deffered_del_lock);

    if (std::find(ModelsToDeleteDeffer.begin(), ModelsToDeleteDeffer.end(), V) == ModelsToDeleteDeffer.end())
	    ModelsToDeleteDeffer.push_back(V);
	V = nullptr;
}

void CModelPool::Delete(dxRender_Visual* &V, BOOL bDiscard)
{
	if (nullptr==V)
		return;
	if (g_bRendering)
	{
		VERIFY(!bDiscard);
		ModelsToDelete.push_back(V);
	}
	else
	{
		DeleteInternal(V,bDiscard);
	}
	V =	nullptr;
}

void CModelPool::DeleteQueue()
{
	for (u32 it = 0; it < ModelsToDelete.size(); it++)
		DeleteInternal(ModelsToDelete[it]);
	ModelsToDelete.clear();
}

void CModelPool::DeleteQueuedDeffer()
{
	xrCriticalSectionGuard guard(&deffered_del_lock);

    for (dxRender_Visual* Vis : ModelsToDeleteDeffer)
    {
        if (Vis)
            DeleteInternal(Vis);
    }	

	ModelsToDeleteDeffer.clear();
}

void CModelPool::Discard(dxRender_Visual* & V, BOOL b_complete)
{
	//
	REGISTRY_IT it = Registry.find(V);
	if (it != Registry.end())
	{
		// Base
		const shared_str& name = it->second;
		xrSRWLockGuard g(ModelsLock);

		for (u32 i = 0; i < Models.size(); i++)
		{
			auto I = Models.begin() + i;
			if (I->name == name)
			{
				if (b_complete || strchr(*name, '#'))
				{
					VERIFY(I->refs>0);
					I->refs--;
					if (0 == I->refs)
					{
						bForceDiscard = TRUE;
						I->model->Release();
						xr_delete(I->model);
						Models.erase(I);
						bForceDiscard = FALSE;
					}
					break;
				}
				else
				{
					if (I->refs > 0)
						I->refs--;
					break;
				}
			}
		}
		// Registry
		xr_delete(V);
		Registry.erase(it);
	}
	else
	{
		// Registry entry not-found - just special type of visual / particles / etc.
		xr_delete(V);
	}
	V = NULL;
}

void CModelPool::Prefetch()
{
	Logging(FALSE);
	// prefetch visuals
	string256 section;
	strconcat(sizeof(section), section, "prefetch_visuals_", g_pGamePersistent->m_game_params.m_game_type);
	CInifile::Sect& sect = pSettings->r_section(section);
	for (CInifile::SectCIt I = sect.Data.begin(); I != sect.Data.end(); I++)
	{
		const CInifile::Item& item = *I;
		dxRender_Visual* V = Create(item.first.c_str());
		Delete(V,FALSE);
	}
	Logging(TRUE);
}

void CModelPool::Prefetch_One(LPCSTR N, bool assert)
{
	dxRender_Visual* V = Create(N, 0, assert);
	if (V)
		Delete(V,FALSE);
}

bool CModelPool::Exists(LPCSTR N)
{
	string_path low_name;
	VERIFY(xr_strlen(N) < sizeof(low_name));
	xr_strcpy(low_name, N);
	strlwr(low_name);
	if (strext(low_name)) *strext(low_name) = 0;

	// Search pool and return early if exists
	POOL_IT it = Pool.find(low_name);
	if (it != Pool.end())
		return true;

	// Search for already loaded model (reference, base model) and return early if exists
	dxRender_Visual* Base = Instance_Find(low_name);
	if (Base)
		return true;

	// Prefetch model
	dxRender_Visual* V = Create(N, 0, false);
	if (V) 
	{
		Delete(V, FALSE);
		return true;
	}

	return false;
}

dxRender_Visual* CModelPool::CreatePE(PS::CPEDef* source)
{
	PS::CParticleEffect* V = (PS::CParticleEffect*)Instance_Create(MT_PARTICLE_EFFECT);
	V->Compile(source);
	return V;
}

dxRender_Visual* CModelPool::CreatePG(PS::CPGDef* source)
{
	PS::CParticleGroup* V = (PS::CParticleGroup*)Instance_Create(MT_PARTICLE_GROUP);
	V->Compile(source);
	return V;
}

void CModelPool::ClearPool(BOOL b_complete)
{
	POOL_IT _I = Pool.begin();
	POOL_IT _E = Pool.end();
	for (; _I != _E; _I++)
	{
		Discard(_I->second, b_complete);
	}
	Pool.clear();
}

void CModelPool::dump()
{
	Log("--- model pool --- begin:");
	u32 sz = 0;
	u32 k = 0;
	xrSRWLockGuard g(ModelsLock, true);
	for (xr_vector<ModelDef>::iterator I = Models.begin(); I != Models.end(); I++)
	{
		CKinematics* K = PCKinematics(I->model);
		if (K)
		{
			u32 cur = K->mem_usage(false);
			sz += cur;
			Msg("#%3d: [%3d/%5d Kb] - %s", k++, I->refs, cur / 1024, I->name.c_str());
		}
	}
	Msg("--- models: %d, mem usage: %d Kb ", k, sz / 1024);
	sz = 0;
	k = 0;
	int free_cnt = 0;
	for (REGISTRY_IT it = Registry.begin(); it != Registry.end(); it++)
	{
		CKinematics* K = PCKinematics((dxRender_Visual*)it->first);
		VERIFY(K);
		if (K)
		{
			u32 cur = K->mem_usage(true);
			sz += cur;
			bool b_free = (Pool.find(it->second) != Pool.end());
			if (b_free) ++free_cnt;
			Msg("#%3d: [%s] [%5d Kb] - %s", k++, (b_free) ? "free" : "used", cur / 1024, it->second.c_str());
		}
	}
	Msg("--- instances: %d, free %d, mem usage: %d Kb ", k, free_cnt, sz / 1024);
	Log("--- model pool --- end.");
}

void CModelPool::memory_stats(u32& vb_mem_video, u32& vb_mem_system, u32& ib_mem_video, u32& ib_mem_system)
{
	vb_mem_video = 0;
	vb_mem_system = 0;
	ib_mem_video = 0;
	ib_mem_system = 0;

	xr_vector<ModelDef>::iterator it = Models.begin();
	xr_vector<ModelDef>::const_iterator en = Models.end();
	xrSRWLockGuard g(ModelsLock, true);

	for (; it != en; ++it)
	{
		dxRender_Visual* ptr = it->model;
		Fvisual* vis_ptr = fast_dynamic_cast<Fvisual*>(ptr);

		if (vis_ptr == NULL)
			continue;
#if !defined(USE_DX10) && !defined(USE_DX11)
		D3DINDEXBUFFER_DESC IB_desc;
		D3DVERTEXBUFFER_DESC VB_desc;

		vis_ptr->m_fast->p_rm_Indices->GetDesc(&IB_desc);

		if (IB_desc.Pool == D3DPOOL_DEFAULT ||
			IB_desc.Pool == D3DPOOL_MANAGED)
			ib_mem_video += IB_desc.Size;

		if (IB_desc.Pool == D3DPOOL_MANAGED ||
			IB_desc.Pool == D3DPOOL_SCRATCH)
			ib_mem_system += IB_desc.Size;

		vis_ptr->m_fast->p_rm_Vertices->GetDesc(&VB_desc);

		if (VB_desc.Pool == D3DPOOL_DEFAULT ||
			VB_desc.Pool == D3DPOOL_MANAGED)
			vb_mem_video += IB_desc.Size;

		if (VB_desc.Pool == D3DPOOL_MANAGED ||
			VB_desc.Pool == D3DPOOL_SCRATCH)
			vb_mem_system += IB_desc.Size;

#else
		D3D_BUFFER_DESC IB_desc;
		D3D_BUFFER_DESC VB_desc;

		vis_ptr->m_fast->p_rm_Indices->GetDesc(&IB_desc);

		ib_mem_video += IB_desc.ByteWidth;
		ib_mem_system += IB_desc.ByteWidth;

		vis_ptr->m_fast->p_rm_Vertices->GetDesc(&VB_desc);

		vb_mem_video += IB_desc.ByteWidth;
		vb_mem_system += IB_desc.ByteWidth;

#endif
	}
}

#ifdef _EDITOR
IC bool	_IsBoxVisible(dxRender_Visual* visual, const Fmatrix& transform)
{
    Fbox 		bb; 
    bb.xform	(visual->vis.box,transform);
    return 		::Render->occ_visible(bb);
}
IC bool	_IsValidShader(dxRender_Visual* visual, u32 priority, bool strictB2F)
{
	if (visual->shader)
        return (priority==visual->shader->E[0]->flags.iPriority)&&(strictB2F==visual->shader->E[0]->flags.bStrictB2F);
    return false;
}

void 	CModelPool::Render(dxRender_Visual* m_pVisual, const Fmatrix& mTransform, int priority, bool strictB2F, float m_fLOD)
{
    // render visual
    xr_vector<dxRender_Visual*>::iterator I,E;
    switch (m_pVisual->Type){
    case MT_SKELETON_ANIM:
    case MT_SKELETON_RIGID:{
        if (_IsBoxVisible(m_pVisual,mTransform)){
            CKinematics* pV		= fast_dynamic_cast<CKinematics*>(m_pVisual); VERIFY(pV);
            if (fis_zero(m_fLOD,EPS)&&pV->m_lod){
		        if (_IsValidShader(pV->m_lod,priority,strictB2F)){
	                RCache.set_Shader		(pV->m_lod->shader?pV->m_lod->shader:EDevice.m_WireShader);
    	            RCache.set_xform_world	(mTransform);
        	        pV->m_lod->Render		(1.f);
                }
            }else{
                I = pV->children.begin		();
                E = pV->children.end		();
                for (; I!=E; I++){
                    if (_IsValidShader(*I,priority,strictB2F)){
                        RCache.set_Shader		((*I)->shader?(*I)->shader:EDevice.m_WireShader);
                        RCache.set_xform_world	(mTransform);
                        (*I)->Render		 	(m_fLOD);
                    }
                }
            }
        }
    }break;
    case MT_HIERRARHY:{
        if (_IsBoxVisible(m_pVisual,mTransform)){
            FHierrarhyVisual* pV		= fast_dynamic_cast<FHierrarhyVisual*>(m_pVisual); VERIFY(pV);
            I = pV->children.begin		();
            E = pV->children.end		();
            for (; I!=E; I++){
		        if (_IsValidShader(*I,priority,strictB2F)){
	                RCache.set_Shader		((*I)->shader?(*I)->shader:EDevice.m_WireShader);
    	            RCache.set_xform_world	(mTransform);
        	        (*I)->Render		 	(m_fLOD);
                }
            }
        }
    }break;
    case MT_PARTICLE_GROUP:{
        PS::CParticleGroup* pG			= fast_dynamic_cast<PS::CParticleGroup*>(m_pVisual); VERIFY(pG);
//		if (_IsBoxVisible(m_pVisual,mTransform))
        {
            RCache.set_xform_world	  		(mTransform);
            for (PS::CParticleGroup::SItemVecIt i_it=pG->items.begin(); i_it!=pG->items.end(); i_it++){
                xr_vector<dxRender_Visual*>	visuals;
                i_it->GetVisuals			(visuals);
                for (xr_vector<dxRender_Visual*>::iterator it=visuals.begin(); it!=visuals.end(); it++)
                    Render					(*it,Fidentity,priority,strictB2F,m_fLOD);
            }
        }
    }break;
    case MT_PARTICLE_EFFECT:{
//		if (_IsBoxVisible(m_pVisual,mTransform))
        {
            if (_IsValidShader(m_pVisual,priority,strictB2F)){
                RCache.set_Shader			(m_pVisual->shader?m_pVisual->shader:EDevice.m_WireShader);
                RCache.set_xform_world		(mTransform);
                m_pVisual->Render		 	(m_fLOD);
            }
        }
    }break;
    default:
        if (_IsBoxVisible(m_pVisual,mTransform)){
            if (_IsValidShader(m_pVisual,priority,strictB2F)){
                RCache.set_Shader			(m_pVisual->shader?m_pVisual->shader:EDevice.m_WireShader);
                RCache.set_xform_world		(mTransform);
                m_pVisual->Render		 	(m_fLOD);
            }
        }
        break;
    }
}

void 	CModelPool::RenderSingle(dxRender_Visual* m_pVisual, const Fmatrix& mTransform, float m_fLOD)
{
	for (int p=0; p<4; p++){
    	Render(m_pVisual,mTransform,p,false,m_fLOD);
    	Render(m_pVisual,mTransform,p,true,m_fLOD);
    }
}
void CModelPool::OnDeviceDestroy()
{
	Destroy();
}
#endif
