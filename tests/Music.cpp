#include "GameMusic.h"
#include "GameProfile.h"
#include "MasterPropertyManager.h"

#include <SDL3/SDL.h>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <unistd.h>

namespace fs = std::filesystem;

static int TestScore(const fs::path& source, NRemaster::EGameVariant variant, const char* directory)
{
	char output[] = "/tmp/openvikings-score-XXXXXX";
	const int file = mkstemp(output);

	if (file < 0)
		return 1;

	close(file);
	SDL_SetHintWithPriority(SDL_HINT_AUDIO_DRIVER, "disk", SDL_HINT_OVERRIDE);
	SDL_SetHintWithPriority(SDL_HINT_AUDIO_DISK_OUTPUT_FILE, output, SDL_HINT_OVERRIDE);
	// Each root contains only the selected variant's score directory.
	const auto workingDirectory = fs::current_path();
	const auto root = fs::path(std::string(output) + ".game");
	fs::create_directories(root / "DataX");
	fs::create_directory_symlink(source, root / "DataX" / directory);
	fs::current_path(root);
	NRemaster::gGameVariant = variant;
	NMasterPropertyManager::CPropertyManager properties;
	properties.Property_Add("music_mode", true, 2, nullptr);
	properties.Property_Add("dm_volume", true, 80, nullptr);
	NGameMusic::StartUp();
	auto* score = NGameMusic::Score();
	const bool ready = score && NGameMusic::SelectedMode() == NGameMusic::Mode::Score && score->Volume() == 80;

	if (ready)
		score->Play(2, 1);

	const bool accepted = ready && score->PendingOrPlaying();

	if (accepted)
	{
		SDL_Delay(2500);
		score->SetVolume(0);
	}

	const bool muted = accepted && !score->PendingOrPlaying() && score->Volume() == 0;

	if (muted)
		SDL_Delay(750); // Drain samples already queued on the audio thread.

	NGameMusic::StopWorker();
	const bool retained = NGameMusic::Score() == score;
	NGameMusic::ShutDown();
	fs::current_path(workingDirectory);
	fs::remove_all(root);

	// Read device output after shutdown so the SDL thread has flushed the file.
	std::ifstream audio(output, std::ios::binary);
	std::remove(output);

	if (!muted || !retained || NGameMusic::Score())
		return 2;

	int nonzero = 0;
	int silentTail = 0;
	float sample;

	while (audio.read(reinterpret_cast<char*>(&sample), sizeof(sample)))
	{
		if (!std::isfinite(sample))
			return 3;

		if (std::abs(sample) > 0.0001f)
		{
			++nonzero;
			silentTail = 0;
		}
		else
		{
			++silentTail;
		}
	}

	if (nonzero <= 512)
		return 4;
	// At least 100 ms of silence at 44.1 kHz stereo after muting.

	return silentTail >= 8820 ? 0 : 5;
}

int main(int argc, char** argv)
{
	if (argc != 2)
		return 1;

	const auto source = fs::absolute(argv[1]);

	if (const int result = TestScore(source, NRemaster::EGameVariant::Cultures2, "DM"))
		return result;

	return TestScore(source, NRemaster::EGameVariant::EighthWonder, "DM2");
}