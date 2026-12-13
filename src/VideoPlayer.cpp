#include "VideoPlayer.h"
#include "BinkVideoDecoder.h"
#include "GameProfile.h"
#include "XCrtFileAccess.h"
#include "XFile.h"

#include <cstring>
#include <new>
#include <utility>

namespace NVideo
{
	namespace
	{
		std::unique_ptr<IVideoDecoder> CreateDecoder(const char* fileName)
		{
#ifdef _WIN32
			// Cultures 2 ships Bink movies. Other Windows editions use the media stream graph.
			const char* extension = std::strrchr(fileName, '.');

			if (NRemaster::gGameVariant != NRemaster::EGameVariant::Cultures2 || !extension ||
			    NXBasics::Runtime_CompareStringsIgnoreCase(extension, ".bik") != 0)
				return CreateWindowsVideoDecoder();
#endif

			return std::unique_ptr<IVideoDecoder>(new (std::nothrow) CBinkVideoDecoder);
		}
	}

	// Original function: FUN_00404452.
	CVideoPlayer::CVideoPlayer()
	{
		sTheObjectPtr = this;
	}

	// Original function: FUN_0040446c.
	CVideoPlayer::~CVideoPlayer()
	{
		Close();

		if (sTheObjectPtr == this)
			sTheObjectPtr = nullptr;
	}

	// Original function: FUN_00404484.
	bool CVideoPlayer::Open(const char* fileName, bool enableAudio)
	{
		Close();
		char path[260];

		if (!fileName || std::strlen(fileName) >= sizeof(path) ||
		    !NXBasics::CFile::FileSystem_Tool_GetRealFilename(fileName, path))
			return false;

		auto decoder = CreateDecoder(fileName);

		if (!decoder || !decoder->Open(path, enableAudio))
			return false;

		mDecoder = std::move(decoder);

		return true;
	}

	// Original function: FUN_004045cb.
	void CVideoPlayer::Close()
	{
		Stop();
		mDecoder.reset();
	}

	// Original function: FUN_00404635.
	void CVideoPlayer::Start()
	{
		if (mDecoder && !mDecoder->Start())
			mDecoder->Stop();
	}

	// Original function: FUN_0040465c.
	void CVideoPlayer::Stop()
	{
		if (mDecoder)
			mDecoder->Stop();
	}

	bool CVideoPlayer::IsPlaying() const
	{

		return mDecoder && mDecoder->IsPlaying();
	}

	// Original function: FUN_0040467c.
	bool CVideoPlayer::Update(NXSys2DApp::CDisplay* display)
	{

		return display && IsPlaying() && mDecoder->Update(display);
	}
}