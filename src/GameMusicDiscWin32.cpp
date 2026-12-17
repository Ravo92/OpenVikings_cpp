#include "GameMusicBackend.h"
#include "CDAudioManager.h"
#include "GameMedia.h"
#include "XCrtFileAccess.h"

#include <algorithm>
#include <new>

namespace NGameMusic
{
	namespace
	{
		using CdManager = NCDAudioManager::CCDAudioManager;

		class CCompactDisc final : public IDiscBackend
		{
		  public:
			void Update() override
			{
				CdManager::sTheObjectPtr->CheckLoopTrack();
			}

			void StopIfPlaying() override
			{
				if (CdManager::sTheObjectPtr->IsStillPlaying())
					Stop();
			}

			void ShutDown() override
			{
				auto* cd = CdManager::sTheObjectPtr;
				cd->~CdManager();
				NXBasics::Runtime_Free(cd);
			}

			std::uint32_t ReadTrackCount() override
			{
				const char drive = NRemaster::GameMedia::FindCDDrive();
				auto* cd = CdManager::sTheObjectPtr;

				return drive && cd->Init(drive) ? cd->NumberOfTracks() : 0;
			}

			std::uint32_t CurrentTrack() override
			{

				return CdManager::sTheObjectPtr->GetCurrentTrack();
			}

			void Start(std::uint32_t track) override
			{
				CdManager::sTheObjectPtr->StartTrack(track);
			}

			void Stop() override
			{
				CdManager::sTheObjectPtr->StopTrack();
			}

			int Volume() override
			{

				return CdManager::sTheObjectPtr->GetVolume() * 100u / UINT16_MAX;
			}

			void SetVolume(int percent) override
			{
				CdManager::sTheObjectPtr->SetVolume((std::clamp)(percent, 0, 100) * UINT16_MAX / 100);
			}
		};
	}

	IDiscBackend* StartDisc()
	{
		auto* memory = NXBasics::Runtime_AllocateWithNewHandler(sizeof(CdManager), 1);

		if (!memory)
			return nullptr;

		auto* cd = ::new (memory) CdManager;
		cd->Init(NRemaster::GameMedia::FindCDDrive());
		static CCompactDisc backend;

		return &backend;
	}
}