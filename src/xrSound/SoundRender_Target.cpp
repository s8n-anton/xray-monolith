#include "stdafx.h"
#include "sound_preload.h"
#pragma hdrstop

#include "SoundRender_Target.h"
#include "SoundRender_Core.h"
#include "SoundRender_Emitter.h"
#include "SoundRender_Source.h"

CSoundRender_Target::CSoundRender_Target()
{
	m_pEmitter = 0;
	rendering = FALSE;
	wave = 0;
}

CSoundRender_Target::~CSoundRender_Target()
{
	VERIFY(wave==0);
}

BOOL CSoundRender_Target::_initialize()
{
	return TRUE;
}

void CSoundRender_Target::_destroy()
{
	dettach();
	m_pEmitter = nullptr;
	rendering = FALSE;
	wave = 0;
}

void CSoundRender_Target::start(CSoundRender_Emitter* E)
{
	R_ASSERT(E);

	// *** Initial buffer startup ***
	// 1. Fill parameters
	// 4. Load 2 blocks of data (as much as possible)
	// 5. Deferred-play-signal (emitter-exist, rendering-false)
	m_pEmitter = E;
	rendering = FALSE;
	// get_data() opens Vorbis only on a decoded cache miss.
}

void CSoundRender_Target::render()
{
	rendering = TRUE;
}

void CSoundRender_Target::stop()
{
	dettach();
	m_pEmitter = NULL;
	rendering = FALSE;
}

void CSoundRender_Target::rewind()
{
	R_ASSERT(rendering);
}

void CSoundRender_Target::update()
{
	R_ASSERT(m_pEmitter);
}

void CSoundRender_Target::fill_parameters()
{
	VERIFY(m_pEmitter);
}

extern int ov_seek_func(void* datasource, s64 offset, int whence);
extern size_t ov_read_func(void* ptr, size_t size, size_t nmemb, void* datasource);
extern int ov_close_func(void* datasource);
extern long ov_tell_func(void* datasource);

void CSoundRender_Target::attach()
{
	VERIFY(0==wave);
	VERIFY(m_pEmitter);
	ov_callbacks ovc = {ov_read_func, ov_seek_func, ov_close_func, ov_tell_func};
	wave = sound_preload::music_reader(music_stream);
	if (wave) wave_cached=true;
	else wave = sound_preload::open(*m_pEmitter->source()->pname, wave_cached);
	R_ASSERT3(wave&&wave->length(), "Can't open wave file:", m_pEmitter->source()->pname.c_str());
	ov_open_callbacks(wave, &ovf,NULL, 0, ovc);
	VERIFY(0!=wave);
}

void CSoundRender_Target::dettach()
{
    sound_preload::release_music(music_stream);
    close_reader();
}

void CSoundRender_Target::close_reader()
{
	if (wave)
	{
		ov_clear(&ovf);
		sound_preload::close(wave,wave_cached);
	}
}
