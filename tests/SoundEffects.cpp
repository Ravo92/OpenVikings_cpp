#include "SoundBackend.h"
#include "GameProfile.h"
#include "GameMusic.h"
#include "MasterPropertyManager.h"
#include "XFile.h"

#ifdef _WIN32
#include <Windows.h>
#else
#include "platform/SDLSoundDevice.h"
#include <SDL3/SDL.h>
#include <atomic>
#include <cmath>
#endif
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <string>
#include <thread>

namespace
{
	using namespace std::chrono_literals;
	using Clock = std::chrono::steady_clock;

#ifndef _WIN32
	struct Levels
	{
		std::atomic<bool> left{ false }, right{ false };
	};

	void SDLCALL ObserveMix(void* data, const SDL_AudioSpec* spec, float* buffer, int bytes)
	{
		auto& levels = *static_cast<Levels*>(data);

		if (spec->channels != 2)
		{

			return;
		}

		for (int i = 0; i + 1 < bytes / static_cast<int>(sizeof(float)); i += 2)
		{
			if (std::abs(buffer[i]) > 0.01f)
				levels.left = true;

			if (std::abs(buffer[i + 1]) > 0.01f)
				levels.right = true;
		}
	}

	bool CheckPan(const char* wave)
	{
		using namespace NDSManager;
		Levels levels;
		auto* device = SoundDevice_Open(nullptr, { 2, 44100, 16 });

		if (!device)
			return false;

		SPreloadWave sample{ };
		const bool playing = SDL_SetAudioPostmixCallback(device->id, ObserveMix, &levels) &&
		                     LoadWave(device, wave, sample.sound, sample.waveData) &&
		                     Sound_SetVolumeAndPan(sample.sound, 0, -10000) == 0 && Sound_Play(sample.sound, true) == 0;
		const auto deadline = Clock::now() + 1s;

		while (playing && !levels.left && Clock::now() < deadline)
			std::this_thread::sleep_for(5ms);

		sample.FreeData();
		SoundDevice_Close(device);

		return playing && levels.left && !levels.right;
	}

#endif

	int Exercise(const char* wave)
	{
#ifdef _WIN32
		NDSManager::CManager manager(GetDesktopWindow(), false);
#else

		if (!CheckPan(wave))
			return 13;

		NDSManager::CManager manager(nullptr, false);
#endif

		if (!manager.Quality_Set(2))
			return 1;

		if (manager.PreloadWave_IsRunning(UINT32_MAX) || manager.PreloadWave_Unload(1000))
			return 15;

		std::uint32_t id, duplicate;

		if (!manager.PreloadWave_Load(wave, &id) || !manager.PreloadWave_Load(wave, &duplicate) || id != duplicate)
			return 2;

		if (!manager.PreloadWave_Play(id, 100, 2, 0, false, 0) || manager.PreloadWave_Play(id, 100, 1, 64, false, 0))
			return 3;

		manager.MainVolume_Set(65);
		std::this_thread::sleep_for(80ms);

		if constexpr (!NDSManager::HasSoundQualitySelection)
		{
			if (!manager.Quality_Set(1) || !manager.PreloadWave_IsRunning(id))
				return 16;
		}

		if (!manager.PreloadWave_IsRunning(id) || !manager.PreloadWave_ChangeVolume(id, 0, true, 10))
			return 4;

		std::this_thread::sleep_for(30ms);
		manager.System_Update();

		if (manager.PreloadWave_IsRunning(id) || !manager.Quality_Set(1) ||
		    !manager.PreloadWave_Play(id, 100, 1, 128, false, 0))
			return 5;

		if (!manager.FireAndForget_LoadAndPlay(wave, 100, 99, 1, false, false, 0))
			return 6;

		const auto deadline = Clock::now() + 3s;

		while (manager.PreloadWave_IsRunning(id) || manager.FireAndForget_IsRunning(99))
		{
			if (Clock::now() >= deadline)
				return 7;

			std::this_thread::sleep_for(5ms);
			manager.System_Update();
		}

		if (!manager.PreloadWave_Play(id, 100, 2, 64, false, 0) || !manager.PreloadWave_Unload(id))
			return 8;

		for (unsigned i = 0; i < 41; ++i)
		{
			if (!manager.FireAndForget_LoadAndPlay(wave, 50, i, 2, false, false, 0))
				return 9;
		}

		if (manager.FireAndForget_IsRunning(0) || !manager.FireAndForget_IsRunning(1) ||
		    !manager.FireAndForget_IsRunning(40) || !manager.FireAndForget_StopAll())
			return 10;

		return 0;
	}

	int Run(int argc, char** argv)
	{
		using namespace NXBasics;
		// Disabling music must leave the effects mixer usable.
		NMasterPropertyManager::CPropertyManager properties;
		properties.Property_Add("music_mode", true, 2, nullptr);
		properties.Property_Add("dm_off", true, 1, nullptr);
		properties.Property_Add("cda_off", true, 1, nullptr);
		NGameMusic::StartUp();
		const bool disabled = !NGameMusic::Score() && !NGameMusic::Disc() &&
		                      NGameMusic::SelectedMode() == NGameMusic::Mode::Off && properties.Property_GetIntegerValue("music_mode") == 1;
		NGameMusic::ShutDown();

		if (!disabled)
			return 14;

		if (argc > 1)
		{
			NRemaster::gGameVariant = NRemaster::EGameVariant::Cultures2;
			const auto archive = MountArchive(argv[1]);

			if (!archive)
				return 11;

			return Exercise("data\\engine2d\\bin\\sounds\\gui\\click_confirm.wav");
		}

		// 512 frames of mono unsigned PCM at 22050 Hz.
		const unsigned char header[] = {
			'R', 'I', 'F', 'F', 36, 2, 0, 0, 'W', 'A', 'V', 'E', 'f', 'm', 't', ' ', 16, 0, 0, 0,
			1, 0, 1, 0, 34, 86, 0, 0, 34, 86, 0, 0, 1, 0, 8, 0, 'd', 'a', 't', 'a', 0, 2, 0, 0
		};
		const auto root = std::filesystem::temp_directory_path() / ("ov-sound-" + std::to_string(Clock::now().time_since_epoch().count()));

		if (!std::filesystem::create_directory(root))
			return 12;

		const auto path = root / "sound.wav";
		std::ofstream out(path, std::ios::binary);
		out.write(reinterpret_cast<const char*>(header), sizeof(header));

		for (int i = 0; i < 512; ++i)
		{
			out.put(i & 32 ? 192 : 64);
		}

		out.close();
		const int result = Exercise(path.string().c_str());
		std::filesystem::remove_all(root);

		return result;
	}
}

int main(int argc, char** argv)
{
#ifndef _WIN32
	SDL_SetHintWithPriority(SDL_HINT_AUDIO_DRIVER, "dummy", SDL_HINT_OVERRIDE);
#endif
	const int result = Run(argc, argv);

	if (result)
		std::fprintf(stderr, "Sound test failed at %d\n", result);
#ifndef _WIN32
	SDL_Quit();
#endif

	return result;
}