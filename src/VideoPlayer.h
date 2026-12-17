#pragma once

#include <memory>

namespace NXSys2DApp
{
	class CDisplay;
}

namespace NVideo
{
	class IVideoDecoder;

	// The game state owns the player. Only the player owns the open movie.
	class CVideoPlayer
	{
	  public:
		CVideoPlayer();
		~CVideoPlayer();
		CVideoPlayer(const CVideoPlayer&) = delete;
		CVideoPlayer& operator=(const CVideoPlayer&) = delete;

		bool Open(const char* fileName, bool enableAudio);
		void Close();
		void Start();
		void Stop();
		bool IsPlaying() const;
		bool Update(NXSys2DApp::CDisplay* display);

		inline static CVideoPlayer* sTheObjectPtr = nullptr;

	  private:
		std::unique_ptr<IVideoDecoder> mDecoder;
	};
}