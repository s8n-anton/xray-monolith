////////////////////////////////////////////////////////////////////////////
//	Module 		: alife_schedule_registry.cpp
//	Created 	: 15.01.2003
//  Modified 	: 12.05.2004
//	Author		: Dmitriy Iassenev
//	Description : ALife schedule registry
////////////////////////////////////////////////////////////////////////////

#include "stdafx.h"
#include "alife_schedule_registry.h"

CALifeScheduleRegistry::~CALifeScheduleRegistry()
{
}

void CALifeScheduleRegistry::add(CSE_ALifeDynamicObject* object)
{
	CSE_ALifeSchedulable* schedulable = smart_cast<CSE_ALifeSchedulable*>(object);
	if (!schedulable)
		return;

	if (!schedulable->need_update(object) || m_objects.find(object->ID) != m_objects.end())
		return;

	inherited::add(object->ID, schedulable);
	if (object->cast_smart_zone())
		m_smart_timings.emplace(object->ID, SmartUpdateTiming{});
}

void CALifeScheduleRegistry::remove(CSE_ALifeDynamicObject* object, bool no_assert)
{
	CSE_ALifeSchedulable* schedulable = smart_cast<CSE_ALifeSchedulable*>(object);
	if (!schedulable)
		return;

	inherited::remove(object->ID, no_assert || !schedulable->need_update(object));
	m_smart_timings.erase(object->ID);
}

void CALifeScheduleRegistry::update(u64 deadline)
{
	if (empty() || !m_objects_per_update)
		return;

	constexpr u32 slow_update_us = 8000;
	constexpr u32 max_defer_ms = 500;
	const size_t scan_limit = m_objects.size();
	u32 updated = 0;
	++m_cycle_count;

	for (size_t scanned = 0; !empty() && scanned < scan_limit && updated < m_objects_per_update; ++scanned)
	{
		if (deadline && CPU::QPC() >= deadline)
			break;

		const auto current = next();
		update_next();
		const auto id = current->first;
		auto* const object = current->second;
		if (object->m_schedule_counter == m_cycle_count)
			break;
		object->m_schedule_counter = m_cycle_count;

		auto timing = m_smart_timings.find(id);
		const bool timed = CPU::qpc_freq && timing != m_smart_timings.end();
		if (timed && deadline && timing->second.cooling_down &&
			s32(Device.dwTimeGlobal - timing->second.next_update_time) < 0)
			continue;
		const u64 started = timed ? CPU::QPC() : 0;
		if (timed && deadline && timing->second.cost_us >= slow_update_us)
		{
			auto& state = timing->second;
			const u64 remaining = started < deadline ? deadline - started : 0;
			const u32 reserve_us = _min(state.cost_us, 20000u);
			if (remaining < u64(reserve_us) * CPU::qpc_freq / 1000000)
			{
				if (!state.deferred)
				{
					state.deferred = true;
					state.defer_start_time = Device.dwTimeGlobal;
				}
				if (Device.dwTimeGlobal - state.defer_start_time < max_defer_ms)
					continue;
			}
		}

		START_PROFILE("ALife/scheduled/update")
			object->update();
		STOP_PROFILE
		++updated;

		if (!timed)
			continue;

		// Lua can remove a smart terrain while updating it.
		const auto registered = m_objects.find(id);
		if (registered == m_objects.end() || registered->second != object)
			continue;

		timing = m_smart_timings.find(id);
		if (timing == m_smart_timings.end())
			continue;
		auto& state = timing->second;
		const u64 elapsed_us = (CPU::QPC() - started) * 1000000 / CPU::qpc_freq;
		const u32 cost_us = u32(_min(elapsed_us, u64(u32(-1))));
		state.cost_us = state.cost_us ? u32((7ull * state.cost_us + cost_us) / 8) : cost_us;
		state.deferred = false;
		state.cooling_down = false;

		if (!deadline)
			continue;
		if (cost_us < slow_update_us)
		{
			if (state.slow_strikes)
				--state.slow_strikes;
			continue;
		}

		state.slow_strikes = _min(u32(state.slow_strikes) + 1, 4u);
		const u32 base_pause = cost_us >= 250000 ? 5000 : cost_us >= 128000 ? 3000 :
			cost_us >= 32000 ? 1000 : cost_us >= 16000 ? 750 : 500;
		const u32 pause = _min(base_pause << (state.slow_strikes - 1), 30000u);
		state.next_update_time = Device.dwTimeGlobal + pause + id % 33;
		state.cooling_down = true;
		break;
	}
}
