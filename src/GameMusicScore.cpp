#include "GameMusicBackend.h"
#include "DMManager.h"
#include "GameProfile.h"
#include "XCrtFileAccess.h"

#include <filesystem>
#include <string>
#include <system_error>

namespace NGameMusic
{
	namespace
	{
		class CScore final : public IScoreBackend
		{
		  public:
			void Update() override
			{
				NDMManager::Update(gDirectMusicManager);
			}

			void Stop() override
			{
				NDMManager::ProcessEvent(gDirectMusicManager, 0, 0, 1);
			}

			void StopWorker() override
			{
				NDMManager::Exit(gDirectMusicManager);
			}

			void ShutDown() override
			{
				auto* manager = gDirectMusicManager;
				NDMManager::Destruct(manager);
				NXBasics::Runtime_Free(manager);
			}

			void Play(std::int32_t event, std::uint32_t variant) override
			{
				NDMManager::ProcessEvent(gDirectMusicManager, event, variant, 2);
			}

			bool PendingOrPlaying() const override
			{

				return NDMManager::HasPendingOrActiveEvent(gDirectMusicManager);
			}

			int Volume() const override
			{

				return NDMManager::MainVolume_Get(gDirectMusicManager);
			}

			void SetVolume(int percent) override
			{
				NDMManager::MainVolume_Set(gDirectMusicManager, percent);
			}
		};
	}

	IScoreBackend* StartScore()
	{
		std::string directory;

		try
		{
			directory = std::filesystem::absolute(NRemaster::GetRelativeMusicDirectory()).make_preferred().string();
		}
		catch (const std::system_error&)
		{
			return nullptr;
		}

		auto* memory = NXBasics::Runtime_AllocateWithNewHandler(NDMManager::ManagerSize, 1);

		if (!memory)
			return nullptr;

		NDMManager::Construct(memory);
		static CScore backend;

		if (!NDMManager::Init(gDirectMusicManager, 0, directory.c_str()))
		{
			backend.ShutDown();
			return nullptr;
		}

		return &backend;
	}
}