#include "SoundBackend.h"
#include "platform/SDLSoundDevice.h"

#include <SDL3/SDL.h>
#include <algorithm>
#include <climits>
#include <cmath>
#include <cstring>
#include <memory>
#include <new>

namespace NDSManager
{
	// The manager owns the decoded wave and wrapper. Only playing voices bind
	// a stream to the shared device, so idle preloads cost no mixer time.
	struct SSoundStorage
	{
		SDL_AudioDeviceID device;
		const float* samples;
		int frames;
		int frequency;
		SDL_AudioStream* stream = nullptr;
		int position = 0;
		float left = 1, right = 1;
		bool loop = false;
	};

	namespace
	{
		// SDL holds the stream lock here. Feed stereo in small blocks so changes
		// to pan and fades apply on the next device request, including in loops.
		void SDLCALL Feed(void* userdata, SDL_AudioStream* stream, int additional, int)
		{
			auto& voice = *static_cast<SSoundStorage*>(userdata);
			float output[512 * 2];
			constexpr int frameBytes = 2 * sizeof(float);

			while (additional > 0 && voice.position < voice.frames)
			{
				const int count = std::min(512, 1 + (additional - 1) / frameBytes);
				int produced = 0;

				while (produced < count && voice.position < voice.frames)
				{
					output[produced * 2] = voice.samples[voice.position * 2] * voice.left;
					output[produced * 2 + 1] = voice.samples[voice.position * 2 + 1] * voice.right;
					++produced;

					if (++voice.position == voice.frames && voice.loop)
						voice.position = 0;
				}

				if (!SDL_PutAudioStreamData(stream, output, produced * frameBytes))
					voice.position = voice.frames;

				if (voice.position == voice.frames)
					SDL_FlushAudioStream(stream);

				additional -= produced * frameBytes;
			}
		}

		// DirectSound specifies attenuation in hundredths of a decibel.
		float Gain(std::int32_t attenuation)
		{

			return attenuation <= -10000 ? 0.0f : std::pow(10.0f, attenuation / 2000.0f);
		}
	}

	SSoundDevice* SoundDevice_Open(void*, SSoundFormat format)
	{
		std::unique_ptr<SSoundDevice> device(new (std::nothrow) SSoundDevice{ });

		if (!device || !SDL_InitSubSystem(SDL_INIT_AUDIO))
			return nullptr;

		const SDL_AudioSpec spec{ format.bitsPerSample == 8 ? SDL_AUDIO_U8 : SDL_AUDIO_S16, static_cast<int>(format.channels), static_cast<int>(format.sampleRate) };
		device->id = SDL_OpenAudioDevice(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &spec);

		if (!device->id)
		{
			SDL_QuitSubSystem(SDL_INIT_AUDIO);
			return nullptr;
		}

		return device.release();
	}

	void SoundDevice_Close(SSoundDevice* device)
	{
		SDL_CloseAudioDevice(device->id);
		SDL_QuitSubSystem(SDL_INIT_AUDIO);
		delete device;
	}

	void UpdatePreloads(const SPreloadWave* preloads, std::size_t count)
	{
		// Retire completed streams even when the game never polls the preload.

		for (std::size_t i = 0; i < count; ++i)
		{
			if (preloads[i].sound)
				Sound_IsPlaying(preloads[i].sound);
		}
	}

	SSoundStorage* DecodeWave(SSoundDevice& device, NXBasics::RuntimeBuffer<std::uint8_t>& waveData, std::uint32_t fileSize)
	{
		SDL_AudioSpec format{ };
		Uint8* decoded = nullptr;
		Uint32 length = 0;
		auto* input = SDL_IOFromConstMem(waveData.get(), fileSize);

		if (!input || !SDL_LoadWAV_IO(input, true, &format, &decoded, &length))
			return nullptr;

		std::unique_ptr<Uint8, decltype(&SDL_free)> decodedOwner(decoded, SDL_free);

		if (length == 0 || length > INT_MAX || format.freq <= 0)
			return nullptr;

		const SDL_AudioSpec stereo{ SDL_AUDIO_F32, 2, format.freq };
		Uint8* converted = nullptr;
		int bytes = 0;

		if (!SDL_ConvertAudioSamples(&format, decoded, static_cast<int>(length), &stereo, &converted, &bytes))
			return nullptr;

		std::unique_ptr<Uint8, decltype(&SDL_free)> convertedOwner(converted, SDL_free);
		const int frames = bytes / static_cast<int>(2 * sizeof(float));

		if (frames <= 0)
			return nullptr;

		auto* storage = NXBasics::Runtime_AllocateWithNewHandler(sizeof(SSoundStorage));

		if (!storage)
			return nullptr;

		auto* samples = static_cast<float*>(NXBasics::Runtime_AllocateWithNewHandler(bytes));

		if (!samples)
		{
			NXBasics::Runtime_Free(storage);
			return nullptr;
		}

		std::memcpy(samples, converted, bytes);
		waveData.reset(reinterpret_cast<std::uint8_t*>(samples));

		return ::new (storage) SSoundStorage{ device.id, samples, frames, format.freq };
	}

	std::int32_t Sound_Stop(SSoundStorage* sound)
	{
		auto& voice = *sound;

		if (voice.stream)
		{
			SDL_DestroyAudioStream(voice.stream);
			voice.stream = nullptr;
		}

		return 0;
	}

	void Sound_Destroy(SSoundStorage* sound)
	{
		Sound_Stop(sound);
		sound->~SSoundStorage();
	}

	std::int32_t Sound_ResetPosition(SSoundStorage* sound)
	{
		auto& voice = *sound;

		if (voice.stream)
			SDL_LockAudioStream(voice.stream);

		voice.position = 0;

		if (voice.stream)
		{
			SDL_ClearAudioStream(voice.stream);
			SDL_UnlockAudioStream(voice.stream);
		}

		return 0;
	}

	std::int32_t Sound_SetFrequency(SSoundStorage* sound, std::uint32_t frequency)
	{
		auto& voice = *sound;

		if (frequency == 0 || frequency > INT_MAX)
			return -1;

		const SDL_AudioSpec spec{ SDL_AUDIO_F32, 2, static_cast<int>(frequency) };

		if (voice.stream && !SDL_SetAudioStreamFormat(voice.stream, &spec, nullptr))
			return -1;

		voice.frequency = spec.freq;

		return 0;
	}

	std::int32_t Sound_SetVolumeAndPan(SSoundStorage* sound, std::int32_t volume, std::int32_t pan)
	{
		auto& voice = *sound;
		const float gain = Gain(volume);

		if (voice.stream)
			SDL_LockAudioStream(voice.stream);

		voice.left = gain * (pan > 0 ? Gain(-pan) : 1);
		voice.right = gain * (pan < 0 ? Gain(pan) : 1);

		if (voice.stream)
			SDL_UnlockAudioStream(voice.stream);

		return 0;
	}

	std::uint32_t Sound_IsPlaying(SSoundStorage* sound)
	{
		auto& voice = *sound;

		if (!voice.stream)
			return 0;

		SDL_LockAudioStream(voice.stream);
		const bool playing = voice.position < voice.frames || SDL_GetAudioStreamAvailable(voice.stream) > 0;
		SDL_UnlockAudioStream(voice.stream);

		if (!playing)
			Sound_Stop(sound);

		return playing;
	}

	std::int32_t Sound_Play(SSoundStorage* sound, bool loop)
	{
		auto& voice = *sound;

		if (Sound_IsPlaying(sound))
			return 0;

		if (voice.position == voice.frames)
			voice.position = 0;

		voice.loop = loop;
		const SDL_AudioSpec source{ SDL_AUDIO_F32, 2, voice.frequency };
		voice.stream = SDL_CreateAudioStream(&source, &source);

		if (!voice.stream || !SDL_SetAudioStreamGetCallback(voice.stream, Feed, &voice) ||
		    !SDL_BindAudioStream(voice.device, voice.stream))
		{
			Sound_Stop(sound);
			return -1;
		}

		return 0;
	}
}