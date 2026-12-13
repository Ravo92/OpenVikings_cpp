#pragma once

#include "GameMusic.h"

namespace NGameMusic
{
	// Master control owns the managers. The game and UI borrow only the playback interfaces.
	struct IScoreBackend : IScore
	{
		virtual void Update() = 0;
		virtual void Stop() = 0;
		virtual void StopWorker() = 0;
		virtual void ShutDown() = 0;
	};

	struct IDiscBackend : ICompactDisc
	{
		virtual void Update() = 0;
		virtual void StopIfPlaying() = 0;
		virtual void ShutDown() = 0;
	};

#if defined(_WIN32) || defined(OV_ENABLE_DMUSIC)
	IScoreBackend* StartScore();
#else
	inline IScoreBackend* StartScore()
	{

		return nullptr;
	}
#endif

#ifdef _WIN32
	IDiscBackend* StartDisc();
#else
	inline IDiscBackend* StartDisc()
	{

		return nullptr;
	}
#endif
}