#pragma once

#include <Windows.h>
#include <mmsystem.h>
#include <cstdint>
#include <deque>
#include <memory>
#include <vector>

namespace NVideo
{
	class CVideoAudio
	{
		struct SAudioBuffer
		{
			WAVEHDR header{ };
			std::vector<std::uint8_t> samples;
			bool prepared = false;
		};

		HWAVEOUT wave = nullptr;
		std::deque<std::unique_ptr<SAudioBuffer>> sound;
		std::size_t queuedAudioBytes = 0;
		int sampleRate = 0, channels = 0;

		void ClearSound()
		{
			if (wave != nullptr)
				waveOutReset(wave);

			for (auto& buffer : sound)
			{
				if (buffer->prepared)
					waveOutUnprepareHeader(wave, &buffer->header, sizeof(WAVEHDR));
			}

			sound.clear();
			queuedAudioBytes = 0;
		}

		void CloseAudio()
		{
			ClearSound();

			if (wave != nullptr)
				waveOutClose(wave);

			wave = nullptr;
		}

		void ReapSound()
		{
			while (!sound.empty() && (sound.front()->header.dwFlags & WHDR_DONE) != 0)
			{
				if (waveOutUnprepareHeader(wave, &sound.front()->header, sizeof(WAVEHDR)) != MMSYSERR_NOERROR)
					break;

				queuedAudioBytes -= sound.front()->header.dwBufferLength;
				sound.pop_front();
			}
		}

	  public:
		~CVideoAudio()
		{
			CloseAudio();
		}

		void Reset()
		{
			ClearSound();
		}

		bool Active() const
		{

			return wave != nullptr;
		}

		bool Pause()
		{

			return !wave || waveOutPause(wave) == MMSYSERR_NOERROR;
		}

		bool Resume()
		{

			return !wave || waveOutRestart(wave) == MMSYSERR_NOERROR;
		}

		bool Empty()
		{
			ReapSound();

			return sound.empty();
		}

		bool Finish() const
		{

			return true;
		}

		void Open(int rate, int channelCount)
		{
			sampleRate = rate;
			channels = channelCount;
			WAVEFORMATEX pcm{ };
			pcm.wFormatTag = WAVE_FORMAT_PCM;
			pcm.nChannels = static_cast<WORD>(channels);
			pcm.nSamplesPerSec = static_cast<DWORD>(sampleRate);
			pcm.wBitsPerSample = 16;
			pcm.nBlockAlign = static_cast<WORD>(channels * 2);
			pcm.nAvgBytesPerSec = pcm.nSamplesPerSec * pcm.nBlockAlign;

			if (waveOutOpen(&wave, WAVE_MAPPER, &pcm, 0, 0, CALLBACK_NULL) != MMSYSERR_NOERROR)
				wave = nullptr;

			if (wave != nullptr && waveOutPause(wave) != MMSYSERR_NOERROR)
				CloseAudio();
		}

		bool Queue(std::vector<std::uint8_t>&& samples, int bytes)
		{
			ReapSound();

			if (sound.size() >= 128)
				return false;

			auto buffer = std::make_unique<SAudioBuffer>();
			buffer->samples = std::move(samples);
			buffer->header.lpData = reinterpret_cast<LPSTR>(buffer->samples.data());
			buffer->header.dwBufferLength = static_cast<DWORD>(bytes);

			if (queuedAudioBytes + buffer->header.dwBufferLength > static_cast<std::size_t>(sampleRate) * channels * 4)
				return false;
			// Publish stable ownership before exposing the buffer to the Windows device.
			sound.push_back(std::move(buffer));
			auto& queued = *sound.back();

			if (waveOutPrepareHeader(wave, &queued.header, sizeof(WAVEHDR)) != MMSYSERR_NOERROR)
			{
				sound.pop_back();
				return false;
			}

			queued.prepared = true;
			queuedAudioBytes += queued.header.dwBufferLength;

			return waveOutWrite(wave, &queued.header, sizeof(WAVEHDR)) == MMSYSERR_NOERROR;
		}

		double Position(double time)
		{
			ReapSound();

			if (wave != nullptr && !sound.empty())
			{
				// Device progress keeps the picture synchronized through slow decode/update calls.
				MMTIME position{ };
				position.wType = TIME_SAMPLES;

				if (waveOutGetPosition(wave, &position, sizeof(position)) == MMSYSERR_NOERROR)
				{
					if (position.wType == TIME_SAMPLES)
					{
						time = static_cast<double>(position.u.sample) / sampleRate;
					}
					else if (position.wType == TIME_BYTES)
					{
						time = static_cast<double>(position.u.cb) / (sampleRate * channels * 2);
					}
					else if (position.wType == TIME_MS)
					{
						time = static_cast<double>(position.u.ms) / 1000;
					}
				}
			}

			return time;
		}
	};
}