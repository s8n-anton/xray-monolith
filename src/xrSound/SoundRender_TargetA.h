#ifndef SoundRender_TargetAH
#define SoundRender_TargetAH
#pragma once

#include "soundrender_Target.h"
#include "soundrender_CoreA.h"

class CSoundRender_TargetA : public CSoundRender_Target
{
	typedef CSoundRender_Target inherited;

public:
	// OpenAL
	ALuint pSource;
	ALuint pBuffers[sdef_target_count];
	float cache_gain;
	float cache_pitch;
	ALuint Slot;

	ALuint buf_block;
private:
	u32 queued_blocks = 0;
	void queue_initial();
	void fill_block(ALuint BufferID, u32 bytes);
public:
	CSoundRender_TargetA();
	virtual ~CSoundRender_TargetA();

	void SetSlot(ALuint NewSlot);
	virtual BOOL _initialize();
	virtual void _destroy();
	virtual void _restart();

	virtual void start(CSoundRender_Emitter* E);
	virtual void render();
	virtual void rewind();
	virtual void stop();
	virtual void update();
	virtual void fill_parameters();
	void source_changed();
};
#endif
