#pragma once
#include "VideoDecoder.h"

namespace NVideo
{
	// Native FFmpeg backend; owns only transient playback resources.
	class CBinkVideoDecoder final : public IVideoDecoder
	{
	  public:
		CBinkVideoDecoder();
		~CBinkVideoDecoder() override;
		CBinkVideoDecoder(const CBinkVideoDecoder&) = delete;
		CBinkVideoDecoder& operator=(const CBinkVideoDecoder&) = delete;
		bool Open(const char* fileName, bool enableAudio) override;
		bool Start() override;
		void Stop() override;
		bool Update(NXSys2DApp::CDisplay* display) override;
		bool IsPlaying() const override;

	  private:
		struct SPlayback;
		std::unique_ptr<SPlayback> mPlayback;
	};
}
