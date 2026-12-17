#include "DirectMusicDriver.h"
#include "platform/NativeFiles.h"

#include <SDL3/SDL.h>
#include <dmusic.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <mutex>
#include <new>

namespace NDirectMusicDriver
{
	struct Gedx8Audiopath
	{
		bool active = false;
		float attenuation = 0, target = 0;
		u32 remainingFrames = 0;
	};

	struct Gedx8DriverInstance
	{
		DmLoader* loader = nullptr;
		std::filesystem::path directory;
		SDL_AudioStream* stream = nullptr;
		DmPerformance* performance = nullptr;
		Gedx8Audiopath* path = nullptr;
		u32 rate = 0;
		float master = 0;
		std::mutex playback;
	};

	struct Gedx8LoadedObject
	{
		Gedx8DriverInstance* owner;
		DmSegment* segment = nullptr;
	};

	namespace
	{
		void* Resolve(void* context, const char* name, std::size_t* length) noexcept
		{
			*length = 0;

			try
			{
				// Original Producer references may include the composer's drive and directory.
				std::string relative(name);
				std::replace(relative.begin(), relative.end(), '\\', '/');
				const auto& root = static_cast<Gedx8DriverInstance*>(context)->directory;
				const auto file = NXBasics::NativePath((root / std::filesystem::path(relative).filename()).string());
				std::unique_ptr<FILE, decltype(&std::fclose)> input(std::fopen(file.c_str(), "rb"), std::fclose);

				if (!input || std::fseek(input.get(), 0, SEEK_END))
					return nullptr;

				const auto size = std::ftell(input.get());

				if (size <= 0 || std::fseek(input.get(), 0, SEEK_SET))
					return nullptr;

				auto* bytes = std::malloc(size);

				if (!bytes || std::fread(bytes, 1, size, input.get()) != static_cast<std::size_t>(size))
				{
					std::free(bytes);
					return nullptr;
				}

				*length = size;
				return bytes; // Ownership passes to the DmLoader.
			}
			catch (const std::exception&)
			{

				return nullptr;
			}
		}

		// SDL requests input bytes. Keep loading and decoding banks off its mixer thread.
		void SDLCALL Render(void* context, SDL_AudioStream* stream, int requested, int)
		{
			auto& driver = *static_cast<Gedx8DriverInstance*>(context);
			std::array<float, 1024> samples{ };

			while (requested > 0)
			{
				const int frames = std::min(512, 1 + (requested - 1) / 8);
				{
					const std::lock_guard<std::mutex> lock(driver.playback);
					auto* path = driver.path;

					if (!path || !path->active)
						return;

					const auto format = static_cast<DmRenderOptions>(DmRender_FLOAT | DmRender_STEREO);

					if (DmPerformance_renderPcm(driver.performance, samples.data(), frames * 2, format) != DmResult_SUCCESS)
						return;

					float gain = std::pow(10.f, (driver.master + path->attenuation) / 2000.f);

					for (int i = 0; i < frames; ++i)
					{
						if (path->remainingFrames)
						{
							path->attenuation += (path->target - path->attenuation) / path->remainingFrames--;
							gain = std::pow(10.f, (driver.master + path->attenuation) / 2000.f);
						}

						samples[i * 2] *= gain;
						samples[i * 2 + 1] *= gain;
					}
				}

				if (!SDL_PutAudioStreamData(stream, samples.data(), frames * 8))
				{

					return;
				}

				requested -= frames * 8;
			}
		}
	}

	void __stdcall geGlobalInit()
	{
		if (!SDL_InitSubSystem(SDL_INIT_AUDIO))
			SDL_LogError(SDL_LOG_CATEGORY_AUDIO, "%s", SDL_GetError());
	}

	void __stdcall geGlobalExit()
	{
		SDL_QuitSubSystem(SDL_INIT_AUDIO);
	}

	Gedx8DriverInstance* __stdcall geCreateInstance()
	{

		return new (std::nothrow) Gedx8DriverInstance;
	}

	u8 __cdecl geDestroyInstance(Gedx8DriverInstance* driver)
	{
		geExitSynthesizer(driver);
		geReleaseCachedLoader(driver);
		delete driver->path;
		delete driver;

		return 1;
	}

	u8 __stdcall geInitSynthesizer(Gedx8DriverInstance* driver, const Gedx8SynthInitConfig* config)
	{
		driver->rate = config->sampleRate;

		if (DmPerformance_create(&driver->performance, driver->rate) != DmResult_SUCCESS)
			return 0;

		const SDL_AudioSpec format{ SDL_AUDIO_F32, 2, static_cast<int>(driver->rate) };
		driver->stream = SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &format, Render, driver);

		return driver->stream && SDL_ResumeAudioStreamDevice(driver->stream);
	}

	u8 __stdcall geExitSynthesizer(Gedx8DriverInstance* driver)
	{
		if (driver->stream)
			SDL_DestroyAudioStream(driver->stream);

		driver->stream = nullptr;

		if (driver->performance)
			DmPerformance_release(driver->performance);

		driver->performance = nullptr;

		return 1;
	}

	u8 __stdcall geSetMasterVolume(Gedx8DriverInstance* driver, s32 value)
	{
		const std::lock_guard<std::mutex> lock(driver->playback);
		driver->master = std::clamp(value, -10000, 0);

		return 1;
	}

	u8 __stdcall geLoadCachedObject(Gedx8DriverInstance* driver, s32, const Gedx8LoadDescriptor* descriptor, Gedx8LoadedObject** out, const char* basePath)
	{
		if (!driver->loader)
		{
			driver->directory = NXBasics::NativePath(basePath ? basePath : ".");

			if (DmLoader_create(&driver->loader, DmLoader_DOWNLOAD) != DmResult_SUCCESS)
				return 0;

			if (DmLoader_addResolver(driver->loader, Resolve, driver) != DmResult_SUCCESS)
			{
				geReleaseCachedLoader(driver);
				return 0;
			}
		}

		auto* object = new (std::nothrow) Gedx8LoadedObject{ driver };

		if (!object || DmLoader_getSegment(driver->loader, descriptor->fileName, &object->segment) != DmResult_SUCCESS)
		{
			delete object;
			return 0;
		}

		*out = object;

		return 1;
	}

	u8 __stdcall geReleaseCachedLoader(Gedx8DriverInstance* driver)
	{
		if (driver->loader)
			DmLoader_release(driver->loader);

		driver->loader = nullptr;

		return 1;
	}

	u8 __stdcall geCreateAudiopath(Gedx8DriverInstance* driver, const Gedx8AudiopathConfig*, Gedx8Audiopath** out, Gedx8LoadedObject*)
	{
		const std::lock_guard<std::mutex> lock(driver->playback);

		if (driver->path)
			return 0;

		*out = driver->path = new (std::nothrow) Gedx8Audiopath;

		return driver->path != nullptr;
	}

	u8 __stdcall geActivateAudiopath(Gedx8DriverInstance* driver, Gedx8Audiopath* path, s32 active)
	{
		const std::lock_guard<std::mutex> lock(driver->playback);

		if (!path || driver->path != path)
			return 0;

		path->active = active != 0;

		return 1;
	}

	u8 __stdcall geSetVolumeOfAudiopath(Gedx8DriverInstance* driver, Gedx8Audiopath* path, s32 volume, s32 fadeMilliseconds)
	{
		const std::lock_guard<std::mutex> lock(driver->playback);

		if (!path || driver->path != path)
			return 0;

		path->target = std::clamp(volume, -10000, 0);
		path->remainingFrames = static_cast<std::uint64_t>(std::max(fadeMilliseconds, 0)) * driver->rate / 1000;

		if (!path->remainingFrames)
			path->attenuation = path->target;

		return 1;
	}

	u8 __stdcall geDestroyAudiopath(Gedx8DriverInstance* driver, Gedx8Audiopath* path)
	{
		const std::lock_guard<std::mutex> lock(driver->playback);

		if (!path || driver->path != path)
			return 0;

		driver->path = nullptr;
		delete path;

		return 1;
	}

	u8 __stdcall geStartSegment(Gedx8DriverInstance* driver, Gedx8Audiopath* path, Gedx8LoadedObject* object, u32 flags, s32 repeats, u8)
	{
		const std::lock_guard<std::mutex> lock(driver->playback);

		if (!path || driver->path != path || !path->active || object->owner != driver)
			return 0;

		DmSegment_setRepeats(object->segment, static_cast<u32>(repeats));

		return DmPerformance_playSegment(driver->performance, object->segment, flags & 0x2000 ? DmTiming_MEASURE : DmTiming_INSTANT) == DmResult_SUCCESS;
	}

	u8 __stdcall geResetSegment(Gedx8DriverInstance* driver, Gedx8LoadedObject* object, s32)
	{
		const std::lock_guard<std::mutex> lock(driver->playback);

		return object->owner == driver && DmPerformance_stopSegment(driver->performance, object->segment) == DmResult_SUCCESS;
	}

	u8 __stdcall geGetPlaybackStateOfSegment(Gedx8DriverInstance* driver, Gedx8LoadedObject* object, u8* state)
	{
		const std::lock_guard<std::mutex> lock(driver->playback);

		if (object->owner != driver)
			return 0;

		*state = DmPerformance_isPlaying(driver->performance, object->segment) != 0;

		return 1;
	}

	u8 __stdcall geDestroySegment(Gedx8DriverInstance* driver, Gedx8LoadedObject* object)
	{
		const std::lock_guard<std::mutex> lock(driver->playback);

		if (object->owner != driver)
			return 0;

		DmSegment_release(object->segment);
		delete object;

		return 1;
	}
}