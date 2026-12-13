#include "GameMusicBackend.h"
#include "MasterPropertyManager.h"

namespace NGameMusic
{
	namespace
	{
		IScoreBackend* score = nullptr;
		IDiscBackend* disc = nullptr;
	}

	IScore* Score()
	{

		return score;
	}

	ICompactDisc* Disc()
	{

		return disc;
	}

	Mode SelectedMode()
	{
		auto& properties = *NMasterPropertyManager::CPropertyManager::sTheObjectPtr;
		const auto mode = static_cast<Mode>(properties.Property_GetIntegerValue("music_mode"));

		if ((mode == Mode::Score && Score()) || (mode == Mode::Disc && Disc()))
			return mode;

		return Mode::Off;
	}

	void StartUp()
	{
		auto& properties = *NMasterPropertyManager::CPropertyManager::sTheObjectPtr;

		if (!score && !properties.Property_DoesExists("dm_off"))
		{
			score = StartScore();

			if (score && properties.Property_DoesExists("dm_volume"))
				score->SetVolume(properties.Property_GetIntegerValue("dm_volume"));
		}

		if (!disc && !properties.Property_DoesExists("cda_off"))
			disc = StartDisc();

		if (SelectedMode() == Mode::Off)
			properties.Property_Add("music_mode", true, static_cast<int>(Mode::Off), nullptr);
	}

	void Update()
	{
		if (score)
			score->Update();

		if (disc)
			disc->Update();
	}

	void StopWorker()
	{
		if (score)
			score->StopWorker();
	}

	void ShutDown()
	{
		if (disc)
			disc->ShutDown();

		if (score)
			score->ShutDown();

		disc = nullptr;
		score = nullptr;
	}

	void StopScore()
	{
		if (score)
			score->Stop();
	}

	void StartCdTrack(std::uint32_t track)
	{
		if (disc)
			disc->Start(track);
	}

	void StopCdIfPlaying()
	{
		if (disc)
			disc->StopIfPlaying();
	}
}