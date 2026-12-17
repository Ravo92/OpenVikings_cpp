#include "GameMusic.h"
#include "GameProfile.h"
#include "MasterPropertyManager.h"

#include <cstdio>

int main()
{
	using namespace NGameMusic;
	NRemaster::gGameVariant = NRemaster::EGameVariant::Cultures2;
	NMasterPropertyManager::CPropertyManager properties;
	properties.Property_Add("cda_off", false, 0, nullptr);
	properties.Property_Add("dm_off", false, 0, nullptr);
	properties.Property_Add("music_mode", true, static_cast<int>(Mode::Disc), nullptr);
	StartUp();

	if (Disc() || Score() || SelectedMode() != Mode::Off)
		return 1;

	ShutDown();

	properties.Property_Remove("dm_off");
	properties.Property_Add("music_mode", true, static_cast<int>(Mode::Score), nullptr);
	properties.Property_Add("dm_volume", true, 65, nullptr);

	for (int pass = 0; pass < 3; ++pass)
	{
		StartUp();
		auto* score = Score();
#if defined(_WIN32) || defined(OV_ENABLE_DMUSIC)

		if (!score || SelectedMode() != Mode::Score || score->Volume() != 65)
			return 2;

		score->SetVolume(120);

		if (score->Volume() != 100)
			return 3;

		score->SetVolume(0);
#else

		if (score || SelectedMode() != Mode::Off)
			return 4;
#endif
		Update();
		StopWorker();

		if (score != Score() || (score && (score->Volume() != 0 || score->PendingOrPlaying())))
			return 5;

		ShutDown();

		if (Score() || Disc() || SelectedMode() != Mode::Off)
			return 6;
	}

	std::puts("Music settings, worker shutdown and restart OK");

	return 0;
}