////////////////////////////////////////////////////////////////////////////
//	Module 		: space_restriction_holder.cpp
//	Created 	: 17.08.2004
//  Modified 	: 27.08.2004
//	Author		: Dmitriy Iassenev
//	Description : Space restriction holder
////////////////////////////////////////////////////////////////////////////

#include "stdafx.h"
#include "space_restriction_holder.h"
#include "object_broker.h"
#include "space_restrictor.h"
#include "space_restriction_bridge.h"
#include "space_restriction_shape.h"
#include "space_restriction_composition.h"
#include "restriction_space.h"
#include "restriction_strings.h"

#pragma warning(push)
#pragma warning(disable:4995)
#include <malloc.h>
#pragma warning(pop)

const u32 time_to_delete = 300000;

CSpaceRestrictionHolder::~CSpaceRestrictionHolder()
{
	clear();
}

void CSpaceRestrictionHolder::clear()
{
	// FX: Сначала нужно удалять групповые рестрикторы, 
	// т.к. они используют ref_counter. Если чистить простые, то в IntrusivePtr остаются битые указатели
	// что приводит к порче памяти

	for (auto& [_, SharedPtr] : m_restrictions)
	{
		if (CSpaceRestrictionComposition* Obj = smart_cast<CSpaceRestrictionComposition*>(SharedPtr->m_object))
		{
			if (Obj->m_restrictions.size() > 0)
			{
				xr_delete(SharedPtr);
			}
		}
		continue;
	}

	for (auto& [_, SharedPtr] : m_restrictions)
	{
		if (SharedPtr == nullptr)
			continue;

		xr_delete(SharedPtr);
	}

	m_restrictions.clear();

	m_default_out_restrictions = "";
	m_default_in_restrictions = "";
}

shared_str CSpaceRestrictionHolder::normalize_string(shared_str space_restrictors)
{
    return restriction_strings::normalize(*space_restrictors).c_str();
}

SpaceRestrictionHolder::CBaseRestrictionPtr CSpaceRestrictionHolder::restriction(shared_str space_restrictors)
{
	if (!xr_strlen(space_restrictors))
		return (0);

	space_restrictors = normalize_string(space_restrictors);

	RESTRICTIONS::const_iterator I = m_restrictions.find(space_restrictors);
	if (I != m_restrictions.end())
		return ((*I).second);

	collect_garbage();

	CSpaceRestrictionBase* composition = xr_new<CSpaceRestrictionComposition>(this, space_restrictors);
	CSpaceRestrictionBridge* bridge = xr_new<CSpaceRestrictionBridge>(composition);
	m_restrictions.insert(std::make_pair(space_restrictors, bridge));
	return (bridge);
}

void CSpaceRestrictionHolder::register_restrictor(CSpaceRestrictor* space_restrictor,
                                                  const RestrictionSpace::ERestrictorTypes& restrictor_type)
{
	shared_str space_restrictors = space_restrictor->cName();
	if (restrictor_type != RestrictionSpace::eDefaultRestrictorTypeNone)
	{
		shared_str *temp = 0, temp1;
		if (restrictor_type == RestrictionSpace::eDefaultRestrictorTypeOut)
			temp = &m_default_out_restrictions;
		else if (restrictor_type == RestrictionSpace::eDefaultRestrictorTypeIn)
			temp = &m_default_in_restrictions;
		else
			NODEFAULT;
		temp1 = *temp;

		const xr_string joined = restriction_strings::join(**temp, *space_restrictors);
		*temp = normalize_string(joined.c_str());

		if (xr_strcmp(*temp, temp1))
			on_default_restrictions_changed();
	}

	CSpaceRestrictionShape* shape = xr_new<CSpaceRestrictionShape>(space_restrictor,
	                                                               restrictor_type != RestrictionSpace::
	                                                               eDefaultRestrictorTypeNone);
	RESTRICTIONS::iterator I = m_restrictions.find(space_restrictors);
	if (I == m_restrictions.end())
	{
		CSpaceRestrictionBridge* bridge = xr_new<CSpaceRestrictionBridge>(shape);
		m_restrictions.insert(std::make_pair(space_restrictors, bridge));
		return;
	}

	(*I).second->change_implementation(shape);
}

bool try_remove_string(shared_str& search_string, const shared_str& string_to_search)
{
    const xr_string result = restriction_strings::difference(*search_string, *string_to_search);
    if (!xr_strcmp(result.c_str(), *search_string))
        return false;
    search_string = result.c_str();
    return true;
}

void CSpaceRestrictionHolder::unregister_restrictor(CSpaceRestrictor* space_restrictor)
{
    if (m_restrictions.empty())
        return;

	shared_str restrictor_id = space_restrictor->cName();
	RESTRICTIONS::iterator I = m_restrictions.find(restrictor_id);
    if (I == m_restrictions.end())
    {
        return;
    }
    
	CSpaceRestrictionBridge* bridge = (*I).second;
	m_restrictions.erase(I);
    if (!bridge)
        return;

	if (try_remove_string(m_default_out_restrictions, restrictor_id))
		on_default_restrictions_changed();
	else
	{
		if (try_remove_string(m_default_in_restrictions, restrictor_id))
			on_default_restrictions_changed();
	}

	CSpaceRestrictionBase* composition = xr_new<CSpaceRestrictionComposition>(this, restrictor_id);
	bridge->change_implementation(composition);
	m_restrictions.insert(std::make_pair(restrictor_id, bridge));

	collect_garbage();
}

IC void CSpaceRestrictionHolder::collect_garbage()
{
	RESTRICTIONS::iterator I = m_restrictions.begin(), J;
	RESTRICTIONS::iterator E = m_restrictions.end();
	for (; I != E;)
	{
		if (!(*I).second->shape() && !(*I).second->intrusive_ref_count() && (Device.dwTimeGlobal >= (*I).second->m_last_time_dec +
			time_to_delete))
		{
			J = I;
			++I;
			xr_delete((*J).second);
			m_restrictions.erase(J);
		}
		else
			++I;
	}
}
