#pragma once

#include <SDL3/SDL.h>
#include <cstdint>
#include <vector>

namespace NVideo
{
	class CVideoAudio
	{
	  public:
		CVideoAudio() = default;
		CVideoAudio(const CVideoAudio&) = delete;
		CVideoAudio& operator=(const CVideoAudio&) = delete;

		~CVideoAudio()
		{
			if (stream)
				SDL_DestroyAudioStream(stream);

			if (initialized)
				SDL_QuitSubSystem(SDL_INIT_AUDIO);
		}

		void Open(int rate, int channels)
		{
			initialized = SDL_InitSubSystem(SDL_INIT_AUDIO);

			if (!initialized)
			{

				return;
			}

			const SDL_AudioSpec spec{ SDL_AUDIO_S16, channels, rate };
			bytesPerSecond = rate * channels * 2;
			stream = SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &spec, nullptr, nullptr);
		}

		bool Active() const
		{

			return stream != nullptr;
		}

		bool Pause()
		{

			return !stream || SDL_PauseAudioStreamDevice(stream);
		}

		bool Resume()
		{

			return !stream || SDL_ResumeAudioStreamDevice(stream);
		}

		void Reset()
		{
			if (stream)
			{
				Pause();
				SDL_ClearAudioStream(stream);
			}

			submitted = 0;
		}

		bool Queue(std::vector<std::uint8_t>&& samples, int bytes)
		{
			const int pending = SDL_GetAudioStreamQueued(stream);

			if (pending < 0 || pending > 2 * bytesPerSecond - bytes || !SDL_PutAudioStreamData(stream, samples.data(), bytes))
				return false;

			submitted += bytes;

			return true;
		}

		bool Finish()
		{

			return !stream || SDL_FlushAudioStream(stream);
		}

		bool Empty() const
		{

			return !stream || SDL_GetAudioStreamQueued(stream) <= 0;
		}

		double Position(double fallback) const
		{
			const int pending = stream ? SDL_GetAudioStreamQueued(stream) : 0;

			return pending > 0 ? static_cast<double>(submitted - pending) / bytesPerSecond : fallback;
		}

	  private:
		SDL_AudioStream* stream = nullptr;
		bool initialized = false;
		int bytesPerSecond = 0;
		std::int64_t submitted = 0;
	};
}