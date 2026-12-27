// ModelPool.h: interface for the CModelPool class.
//////////////////////////////////////////////////////////////////////
#pragma once

// refs
class dxRender_Visual;

namespace PS
{
	struct SEmitter;
};

// defs
class ECORE_API CModelPool
{
private:
	friend class CRender;

	struct str_pred
	{
		IC bool operator()(const shared_str& x, const shared_str& y) const
		{
			return xr_strcmp(x, y) < 0;
		}
	};

	struct ModelDef
	{
		shared_str name;
		dxRender_Visual* model;
		u32 refs;

		ModelDef()
		{
			refs = 0;
			model = 0;
		}

		// Order by pointer
		bool operator<(const ModelDef& other) const { return model < other.model; }
		bool operator<(const dxRender_Visual* other) const { return model < other; }
		friend bool operator<(dxRender_Visual* ptr, const ModelDef& other) { return ptr < other.model; }
	};

	typedef xr_multimap<shared_str, dxRender_Visual*, str_pred> POOL;
	typedef POOL::iterator POOL_IT;
	typedef xr_map<dxRender_Visual*, shared_str> REGISTRY;
	typedef REGISTRY::iterator REGISTRY_IT;
private:
	xr_vector<ModelDef> Models; // Reference / Base
	xr_vector<dxRender_Visual*> ModelsToDelete; // 
    xr_vector<dxRender_Visual*> ModelsToDeleteDeffer; // 
	REGISTRY Registry; // Just pairing of pointer / Name
	POOL Pool; // Unused / Inactive
	BOOL bLogging;
	BOOL bForceDiscard;
	BOOL bAllowChildrenDuplicate;
	xrCriticalSection deffered_del_lock;
	xrSRWLock ModelsLock;

#ifndef _EDITOR
	string_path m_warm_manifest{};
	HANDLE m_warm_worker = nullptr;
	HANDLE m_warm_event = nullptr;
	std::atomic_bool m_stop_warming{false};
	xrSRWLock m_warm_lock;
	xr_vector<xr_string> m_warm_candidates;
	xr_vector<xr_string> m_warm_observed;
	xr_unordered_set<xr_string> m_warm_seen;
	xr_map<xr_string, xr_vector<u8>> m_warm_reads;
	xr_map<xr_string, xr_vector<u8>> m_hud_warm_reads;
	xr_deque<xr_string> m_hud_warm_requests;
	xr_unordered_set<xr_string> m_hud_warm_requested;

#if defined(USE_DX11)
	xr_map<xr_string, xr_vector<u8>> m_warm_motion_reads;
	xr_unordered_set<xr_string> m_warm_motion_attempts;
	void WarmMotionFiles(const xr_vector<xr_string>& names, size_t& bytes_left);
	xr_deque<xr_string> m_learned_texture_requests;
	struct LearnedTexture { ref_texture texture; u64 charge; };
    xr_deque<xr_string> m_optic_requests;
    xr_vector<LearnedTexture> m_optic_held;
    u64 m_optic_bytes=0;
    u64 m_optic_budget=0;
    u32 m_optic_pressure=0;
    bool m_optic_admit=false;
    struct DeferredWarm { xr_string name; u64 charge; u32 due; bool optic; };
    xr_deque<DeferredWarm> m_deferred_warm;
    xr_map<xr_string,u32> m_retry_counts;
    void DeferWarm(const xr_string& key,u64 charge,bool optic);
    void ResumeWarm();
    bool m_drop_optional=false;
	xr_vector<LearnedTexture> m_learned_textures;
    xr_deque<LearnedTexture> m_hud_resident;
    xr_deque<xr_string> m_dds_pages;
    u64 m_hud_budget = 0;
	u64 m_learned_texture_bytes = 0;
	u64 m_learned_budget = 0;
	xr_deque<xr_string> m_world_texture_requests;
	xr_deque<xr_string> m_hud_texture_requests;
	xr_vector<ref_texture> m_warm_textures;
	u64 m_world_texture_bytes = 0;
	u64 m_hud_texture_bytes = 0;
	bool m_loot_checked = false;
	u64 m_warm_vram_headroom = 0;
	u32 m_warm_vram_next_poll = 0;

	void PumpTextureQueue(xr_deque<xr_string>& requests, u64& used, u64 budget);
#endif

	static void WarmModelFiles(void* context);
	bool TakeWarmModel(LPCSTR name, LPCSTR path, xr_vector<u8>& bytes);
#endif

	void Destroy();
public:
	CModelPool();
	virtual ~CModelPool();
	dxRender_Visual* Instance_Create(u32 Type);
	dxRender_Visual* Instance_Duplicate(dxRender_Visual* V);
	dxRender_Visual* Instance_Load(LPCSTR N, BOOL allow_register, bool assert = true);
	dxRender_Visual* Instance_Load(LPCSTR N, IReader* data, BOOL allow_register);
	dxRender_Visual* Instance_Register(LPCSTR N, dxRender_Visual* V);
	dxRender_Visual* Instance_Find(LPCSTR N);

	dxRender_Visual* CreatePE(PS::CPEDef* source);
	dxRender_Visual* CreatePG(PS::CPGDef* source);
	dxRender_Visual* Create(LPCSTR name, IReader* data = 0, bool assert = true);
	dxRender_Visual* CreateChild(LPCSTR name, IReader* data);
	void DeleteDeffered(dxRender_Visual* &V);
	void Delete(dxRender_Visual* & V, BOOL bDiscard = FALSE);
	void Discard(dxRender_Visual* & V, BOOL b_complete);
	void DeleteInternal(dxRender_Visual* & V, BOOL bDiscard = FALSE);
	void DeleteQueue();
	void DeleteQueuedDeffer();

	void Logging(BOOL bEnable) { bLogging = bEnable; }

#ifndef _EDITOR
	void BeginLevelModelWarmup();
	void EndLevelModelWarmup();
	void QueueHudModelWarmup(LPCSTR name);
#if defined(USE_DX11)
	void PumpWarmTextures();
	bool TakeWarmMotion(LPCSTR path, xr_vector<u8>& bytes);
#endif
#endif
	void Prefetch();
	void Prefetch_One(LPCSTR N, bool assert = true);
	bool Exists(LPCSTR N);
	void ClearPool(BOOL b_complete);

	void dump();

	void memory_stats(u32& vb_mem_video, u32& vb_mem_system, u32& ib_mem_video, u32& ib_mem_system);
#ifdef _EDITOR
	void					OnDeviceDestroy		();
	void 					Render				(dxRender_Visual* m_pVisual, const Fmatrix& mTransform, int priority, bool strictB2F, float m_fLOD);
	void 					RenderSingle		(dxRender_Visual* m_pVisual, const Fmatrix& mTransform, float m_fLOD);
#endif
};
