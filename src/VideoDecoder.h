#pragma once

#include <memory>

namespace NXSys2DApp
{
	class CDisplay;
}

namespace NVideo
{
	class IVideoDecoder
	{
	  public:
		virtual ~IVideoDecoder() = default;
		virtual bool Open(const char* resolvedFile, bool enableAudio) = 0;
		virtual bool Start() = 0;
		virtual void Stop() = 0;
		virtual bool IsPlaying() const = 0;
		virtual bool Update(NXSys2DApp::CDisplay* display) = 0;
	};

#ifdef _WIN32
	std::unique_ptr<IVideoDecoder> CreateWindowsVideoDecoder();
#endif
}