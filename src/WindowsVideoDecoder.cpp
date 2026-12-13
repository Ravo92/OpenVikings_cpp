#include "VideoDecoder.h"
#include "X2DApplication.h"
#include "X2DDisplay.h"
#include "XCrtFileAccess.h"

#include <Windows.h>
#include <amstream.h>
#include <ddraw.h>
#include <ddstream.h>
#include <cstddef>
#include <cstdint>
#include <new>

namespace NVideo
{
	// Complete seven-GUID Windows region 004FC47C..004FC4EB.
	static const GUID gFilterGraphInterface = { 0x56A868A9, 0x0AD4, 0x11CE, { 0xB0, 0x3A, 0, 0x20, 0xAF, 0x0B, 0xA7, 0x70 } };
	static const GUID gDrawMediaStreamInterface = { 0xF4104FCE, 0x9A70, 0x11D0, { 0x8F, 0xDE, 0, 0xC0, 0x4F, 0xD9, 0x18, 0x9D } };
	static const GUID gMultiMediaStreamClass = { 0x49C47CE5, 0x9BA4, 0x11D0, { 0x82, 0x12, 0, 0xC0, 0x4F, 0xC3, 0x2C, 0x45 } };
	static const GUID gMultiMediaStreamInterface = { 0xBEBE595C, 0x9A6F, 0x11D0, { 0x8F, 0xDE, 0, 0xC0, 0x4F, 0xD9, 0x18, 0x9D } };
	static const GUID gFilterGraphClass = { 0xE436EBB3, 0x524F, 0x11CE, { 0x9F, 0x53, 0, 0x20, 0xAF, 0x0B, 0xA7, 0x70 } };
	static const GUID gPrimaryAudioPurpose = { 0xA35FF56B, 0x9FDA, 0x11D0, { 0x8F, 0xDF, 0, 0xC0, 0x4F, 0xD9, 0x18, 0x9D } };
	static const GUID gPrimaryVideoPurpose = { 0xA35FF56A, 0x9FDA, 0x11D0, { 0x8F, 0xDF, 0, 0xC0, 0x4F, 0xD9, 0x18, 0x9D } };

	// Preserve the original storage separately from the native decoder's virtual interface.
	struct SMediaStream
	{
		IDirectDraw* mDirectDraw = nullptr;
		IAMMultiMediaStream* mMultiMediaStream = nullptr;
		IMediaStream* mMediaStream = nullptr;
		IDirectDrawMediaStream* mDrawMediaStream = nullptr;
		IDirectDrawSurface* mSurface = nullptr;
		IDirectDrawStreamSample* mSample = nullptr;
		RECT mSourceRectangle{ };
		std::uint8_t mAvailable = 0;
		std::uint8_t mPlaying = 0;
		std::byte mPadding[2]{ };
	};

	static_assert(sizeof(SMediaStream) == (sizeof(void*) == 8 ? 72 : 44));
	static_assert(offsetof(SMediaStream, mSourceRectangle) == 6 * sizeof(void*));

	class CWindowsVideoDecoder final : public IVideoDecoder, private SMediaStream
	{
	  public:
		~CWindowsVideoDecoder() override;
		bool Open(const char* resolvedFile, bool enableAudio) override;
		bool Start() override;
		void Stop() override;

		bool IsPlaying() const override
		{

			return mPlaying != 0;
		}

		bool Update(NXSys2DApp::CDisplay* display) override;

	  private:
		bool CheckAvailability();
	};

	std::unique_ptr<IVideoDecoder> CreateWindowsVideoDecoder()
	{

		return std::unique_ptr<IVideoDecoder>(new (std::nothrow) CWindowsVideoDecoder);
	}

	// Original function: FUN_004046da. Only S_OK accepts the probe.
	bool CWindowsVideoDecoder::CheckAvailability()
	{
		if (FAILED(CoInitialize(nullptr)))
			return false;

		IUnknown* graph = nullptr;

		if (CoCreateInstance(gFilterGraphClass, nullptr, CLSCTX_INPROC_SERVER, gFilterGraphInterface, reinterpret_cast<void**>(&graph)) == S_OK)
		{
			graph->Release();
			mAvailable = 1;
			return true;
		}

		CoUninitialize();
		mAvailable = 0;

		return false;
	}

	bool CWindowsVideoDecoder::Open(const char* resolvedFile, bool enableAudio)
	{
		const auto* application = NXSys2DApp::CApplication::sTheObjectPtr;

		if (!application || !CheckAvailability())
			return false;

		IAMMultiMediaStream* stream = nullptr;
		// Decoder-only DirectDraw object: no primary surface, exclusive mode or mode switch.
		HRESULT result = DirectDrawCreate(nullptr, &mDirectDraw, nullptr);

		if (SUCCEEDED(result))
			result = mDirectDraw->SetCooperativeLevel(application->GetWindowHandle(), DDSCL_NORMAL);

		if (SUCCEEDED(result))
			result = CoCreateInstance(gMultiMediaStreamClass, nullptr, CLSCTX_INPROC_SERVER, gMultiMediaStreamInterface, reinterpret_cast<void**>(&stream));

		mMultiMediaStream = stream;

		if (SUCCEEDED(result))
			result = stream->Initialize(STREAMTYPE_READ, 1, nullptr);

		if (SUCCEEDED(result))
		{
			result = stream->AddMediaStream(mDirectDraw, &gPrimaryVideoPurpose, 0, nullptr);
		}

		if (SUCCEEDED(result))
		{
			if (enableAudio)
				stream->AddMediaStream(nullptr, &gPrimaryAudioPurpose, 1, nullptr);

			WCHAR wideFile[MAX_PATH];

			if (!MultiByteToWideChar(CP_ACP, 0, resolvedFile, -1, wideFile, MAX_PATH))
				return false;

			result = stream->OpenFile(wideFile, 0);
		}

		if (SUCCEEDED(result))
		{
			result = stream->GetMediaStream(gPrimaryVideoPurpose, &mMediaStream);
		}

		if (SUCCEEDED(result))
			result = mMediaStream->QueryInterface(gDrawMediaStreamInterface, reinterpret_cast<void**>(&mDrawMediaStream));

		if (SUCCEEDED(result))
			result = mDrawMediaStream->CreateSample(nullptr, nullptr, 0, &mSample);

		if (SUCCEEDED(result))
			result = mSample->GetSurface(&mSurface, &mSourceRectangle);

		if (SUCCEEDED(result))
		{
			// The shipped 640 x 480 intro contains a 640 x 400 picture with an
			// encoded 40-row matte at each edge. The mission film uses all 480 rows.
			const char* baseName = NXBasics::Runtime_FindLastCharacter(resolvedFile, '\\');
			baseName = baseName != nullptr ? baseName + 1 : resolvedFile;

			if (NXBasics::Runtime_CompareStringsIgnoreCase(baseName, "intro.mpg") == 0 && mSourceRectangle.right - mSourceRectangle.left == 640 && mSourceRectangle.bottom - mSourceRectangle.top == 480)
			{
				mSourceRectangle.top += 40;
				mSourceRectangle.bottom -= 40;
			}
		}

		return SUCCEEDED(result);
	}

	// Failed opens also release partially acquired interfaces before balancing COM.
	CWindowsVideoDecoder::~CWindowsVideoDecoder()
	{
		Stop();

		if (mSurface)
			mSurface->Release();

		if (mSample)
			mSample->Release();

		if (mDrawMediaStream)
			mDrawMediaStream->Release();

		if (mMediaStream)
			mMediaStream->Release();

		if (mMultiMediaStream)
			mMultiMediaStream->Release();

		if (mDirectDraw)
			mDirectDraw->Release();

		if (mAvailable)
			CoUninitialize();
	}

	bool CWindowsVideoDecoder::Start()
	{
		if (!mMultiMediaStream || FAILED(mMultiMediaStream->Seek(0)) ||
		    FAILED(mMultiMediaStream->SetState(STREAMSTATE_RUN)))
			return false;

		mPlaying = 1;

		return true;
	}

	void CWindowsVideoDecoder::Stop()
	{
		if (mPlaying)
			mMultiMediaStream->SetState(STREAMSTATE_STOP);

		mPlaying = 0;
	}

	// Original sample update requires exact S_OK.
	bool CWindowsVideoDecoder::Update(NXSys2DApp::CDisplay* display)
	{
		if (mSample->Update(0, nullptr, nullptr, 0) != S_OK)
		{
			Stop();
			return false;
		}

		DDSURFACEDESC frame{ };
		frame.dwSize = sizeof(frame);

		if (FAILED(mSurface->Lock(&mSourceRectangle, &frame, DDLOCK_WAIT | DDLOCK_READONLY, nullptr)))
		{
			Stop();
			return false;
		}

		const auto& format = frame.ddpfPixelFormat;
		const bool updated = (format.dwFlags & DDPF_RGB) != 0 && display->VideoFrameToScreen(frame.lpSurface, frame.lPitch, mSourceRectangle.right - mSourceRectangle.left, mSourceRectangle.bottom - mSourceRectangle.top, format.dwRGBBitCount, format.dwRBitMask, format.dwGBitMask, format.dwBBitMask);
		mSurface->Unlock(frame.lpSurface);

		if (!updated)
			Stop();

		return updated;
	}
}