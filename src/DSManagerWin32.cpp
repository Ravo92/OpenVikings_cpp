#include "SoundBackend.h"
#include "C2DataIds.h"
#include "DSWaveStorage.h"

#include <msacm.h>
#include <wrl/client.h>
#include <algorithm>
#include <cstring>
#include <memory>
#include <new>

namespace NDSManager
{
	using Microsoft::WRL::ComPtr;

	struct SSoundDevice
	{
		ComPtr<IDirectSound8> native;
	};

	static_assert(sizeof(DSBUFFERDESC) == (sizeof(void*) == 8 ? 40 : 36));
	static_assert(offsetof(DSBUFFERDESC, guid3DAlgorithm) == (sizeof(void*) == 8 ? 24 : 20));

	SSoundDevice* SoundDevice_Open(void* window, SSoundFormat format)
	{
		std::unique_ptr<SSoundDevice> device(new (std::nothrow) SSoundDevice);

		if (!device || FAILED(::DirectSoundCreate8(nullptr, device->native.GetAddressOf(), nullptr)))
			return nullptr;

		if (FAILED(device->native->SetCooperativeLevel(static_cast<HWND>(window), DSSCL_PRIORITY)))
			return nullptr;

		DSBUFFERDESC description{ };
		description.dwSize = sizeof(description);
		description.dwFlags = DSBCAPS_PRIMARYBUFFER;
		ComPtr<IDirectSoundBuffer> primary;

		if (FAILED(device->native->CreateSoundBuffer(&description, primary.GetAddressOf(), nullptr)))
			return nullptr;

		WAVEFORMATEX pcm{ };
		pcm.wFormatTag = WAVE_FORMAT_PCM;
		pcm.nChannels = static_cast<WORD>(format.channels);
		pcm.nSamplesPerSec = format.sampleRate;
		pcm.wBitsPerSample = static_cast<WORD>(format.bitsPerSample);
		pcm.nBlockAlign = static_cast<WORD>(pcm.nChannels * (pcm.wBitsPerSample / 8u));
		pcm.nAvgBytesPerSec = pcm.nBlockAlign * pcm.nSamplesPerSec;

		if (FAILED(primary->SetFormat(&pcm)))
			return nullptr;

		return device.release();
	}

	void SoundDevice_Close(SSoundDevice* device)
	{
		delete device;
	}

	void UpdatePreloads(const SPreloadWave*, std::size_t)
	{
		// DirectSound keeps a reusable buffer for each preload after playback stops.
	}

	// Original functions: FUN_0040577a, FUN_004057d4
	static HRESULT ReadFromStart(SWaveContextStorage& wave, void* destination, DWORD requested, DWORD& bytesRead)
	{
		if (wave.memoryMode)
		{
			if (!wave.sampleStart)
				return DSERR_UNINITIALIZED;

			bytesRead = (std::min)(requested, static_cast<DWORD>(wave.sampleBytes));
			std::memcpy(destination, wave.sampleStart, bytesRead);
			wave.sampleCursor = wave.sampleStart + bytesRead;
			return S_OK;
		}

		if (!wave.file)
			return DSERR_UNINITIALIZED;

		const auto position = static_cast<LONG>(wave.parentChunk.dwDataOffset + 4u);

		if (::mmioSeek(wave.file, position, SEEK_SET) == -1)
			return E_FAIL;

		wave.dataChunk.ckid = NC2DataIds::WaveTag::Data;

		if (::mmioDescend(wave.file, &wave.dataChunk, &wave.parentChunk, MMIO_FINDCHUNK) != MMSYSERR_NOERROR)
			return E_FAIL;

		const auto wanted = (std::min)(requested, wave.dataChunk.cksize);

		if (wanted > INT32_MAX)
			return E_INVALIDARG;

		const auto actual = ::mmioRead(wave.file, static_cast<char*>(destination), static_cast<LONG>(wanted));

		if (actual < 0)
			return E_FAIL;

		bytesRead = static_cast<DWORD>(actual);
		wave.dataChunk.cksize -= bytesRead;

		return bytesRead == wanted ? S_OK : E_FAIL;
	}

	static HRESULT FillBuffer(SSoundStorage& sound)
	{
		void* destination = nullptr;
		DWORD lockedBytes = 0;
		const HRESULT lockResult = sound.buffer->Lock(0, sound.sampleBytes, &destination, &lockedBytes, nullptr, nullptr, 0);

		if (FAILED(lockResult))
			return lockResult;

		DWORD bytesRead = 0;
		const HRESULT readResult = ReadFromStart(*sound.waveContext, destination, lockedBytes, bytesRead);

		if (SUCCEEDED(readResult) && bytesRead < lockedBytes)
		{
			const int silence = sound.waveContext->format.wBitsPerSample == 8 ? 0x80 : 0;
			std::memset(static_cast<std::byte*>(destination) + bytesRead, silence, lockedBytes - bytesRead);
		}

		const HRESULT unlockResult = sound.buffer->Unlock(destination, lockedBytes, nullptr, 0);

		return FAILED(readResult) ? readResult : unlockResult;
	}

	static HRESULT PrepareBuffer(SSoundStorage& sound, bool initial = false)
	{
		DWORD status = 0;
		const HRESULT statusResult = sound.buffer->GetStatus(&status);

		if (FAILED(statusResult))
			return statusResult;

		if (status & DSBSTATUS_BUFFERLOST)
		{
			// Retry on the next request if the device is still unavailable.
			const HRESULT restored = sound.buffer->Restore();

			if (FAILED(restored))
				return restored;
		}
		else if (!initial)
		{
			return S_OK;
		}

		const HRESULT filled = FillBuffer(sound);

		if (FAILED(filled))
			return filled;

		sound.buffer->SetCurrentPosition(0);

		return S_OK;
	}

	void Sound_Destroy(SSoundStorage* sound)
	{
		sound->buffer->Stop();
		sound->buffer->SetCurrentPosition(0);
		sound->buffer->Release();

		if (sound->waveContext->file)
			::mmioClose(sound->waveContext->file, 0);

		NXBasics::Runtime_Free(sound->waveContext);
		sound->~SSoundStorage();
	}

	static SSoundStorage* CreateSound(SSoundDevice& device, std::uint8_t* samples, std::uint32_t sampleBytes, WAVEFORMATEX& format)
	{
		DSBUFFERDESC description{ };
		description.dwSize = sizeof(description);
		description.dwFlags = DSBCAPS_CTRLFREQUENCY | DSBCAPS_CTRLPAN | DSBCAPS_CTRLVOLUME;
		description.dwBufferBytes = sampleBytes;
		description.lpwfxFormat = &format;

		ComPtr<IDirectSoundBuffer> buffer;

		if (FAILED(device.native->CreateSoundBuffer(&description, buffer.GetAddressOf(), nullptr)))
			return nullptr;

		auto* contextStorage = NXBasics::Runtime_AllocateWithNewHandler(sizeof(SWaveContextStorage));

		if (!contextStorage)
			return nullptr;

		auto* storage = NXBasics::Runtime_AllocateWithNewHandler(sizeof(SSoundStorage));

		if (!storage)
		{
			NXBasics::Runtime_Free(contextStorage);
			return nullptr;
		}

		auto* wave = ::new (contextStorage) SWaveContextStorage{ };
		wave->format = format;
		wave->memoryMode = 1;
		wave->sampleStart = wave->sampleCursor = samples;
		wave->sampleBytes = sampleBytes;
		auto* sound = ::new (storage) SSoundStorage{ buffer.Detach(), sampleBytes, wave };

		if (FAILED(PrepareBuffer(*sound, true)))
		{
			Sound_Destroy(sound);
			NXBasics::Runtime_Free(sound);
			return nullptr;
		}

		return sound;
	}

	std::int32_t Sound_Play(SSoundStorage* sound, bool loop)
	{
		const auto result = PrepareBuffer(*sound);

		return FAILED(result) ? result : sound->buffer->Play(0, 0, loop ? DSBPLAY_LOOPING : 0);
	}

	std::int32_t Sound_SetFrequency(SSoundStorage* sound, std::uint32_t frequency)
	{
		const auto result = PrepareBuffer(*sound);

		return FAILED(result) ? result : sound->buffer->SetFrequency(frequency);
	}

	std::int32_t Sound_SetVolumeAndPan(SSoundStorage* sound, std::int32_t volume, std::int32_t pan)
	{
		const auto result = PrepareBuffer(*sound);

		if (FAILED(result))
			return result;

		sound->buffer->SetVolume(volume);
		sound->buffer->SetPan(pan);

		return S_OK;
	}

	std::int32_t Sound_Stop(SSoundStorage* sound)
	{

		return sound->buffer->Stop();
	}

	std::int32_t Sound_ResetPosition(SSoundStorage* sound)
	{

		return sound->buffer->SetCurrentPosition(0);
	}

	std::uint32_t Sound_IsPlaying(SSoundStorage* sound)
	{
		DWORD status = 0;
		sound->buffer->GetStatus(&status);

		return status & DSBSTATUS_PLAYING;
	}

	static bool DecodeImaAdpcm(IMAADPCMWAVEFORMAT source, std::uint8_t* samples, std::uint32_t sampleBytes, std::uint32_t factFrames, WAVEFORMATEX& format, NXBasics::RuntimeBuffer<std::uint8_t>& decoded, std::uint32_t& decodedBytes)
	{
		const auto channels = static_cast<std::uint32_t>(source.wfx.nChannels);
		const auto block = static_cast<std::uint32_t>(source.wfx.nBlockAlign);
		const auto headerBytes = channels * 4u;

		if (source.wfx.wFormatTag != WAVE_FORMAT_DVI_ADPCM || channels == 0 || channels > 2 || source.wfx.wBitsPerSample != 4 || source.wfx.cbSize != 2 || source.wfx.nSamplesPerSec == 0 || block < headerBytes || block % headerBytes != 0 || sampleBytes == 0)
			return false;

		const auto framesPerBlock = (block - headerBytes) * 2u / channels + 1u;

		if (source.wSamplesPerBlock != framesPerBlock)
			return false;

		const auto remainder = sampleBytes % block;

		if (remainder != 0 && (remainder < headerBytes || (channels == 2 && remainder % 8u != 0)))
			return false;

		const auto frameCount = static_cast<std::uint64_t>(sampleBytes / block) * framesPerBlock + (remainder == 0 ? 0u : (remainder - headerBytes) * 2u / channels + 1u);
		const auto outputAlignment = channels * 2u;
		const auto wantedFrames = factFrames == 0 ? frameCount : factFrames;

		if (wantedFrames == 0 || wantedFrames > frameCount || wantedFrames > UINT32_MAX / outputAlignment || source.wfx.nSamplesPerSec > UINT32_MAX / outputAlignment)
			return false;

		const auto paddedSize64 = (static_cast<std::uint64_t>(sampleBytes / block) + (remainder == 0 ? 0u : 1u)) * block;

		if (paddedSize64 > UINT32_MAX)
			return false;

		const auto paddedSize = static_cast<std::uint32_t>(paddedSize64);

		for (std::uint32_t offset = 0; offset < sampleBytes; offset += block)
		{
			for (std::uint32_t channel = 0; channel < channels; ++channel)
			{
				if (samples[offset + channel * 4u + 2u] > 88u)
					return false;
			}
		}

		NXBasics::RuntimeBuffer<std::uint8_t> padded;

		if (remainder != 0)
		{
			// ACM drops a short final block. Pad it and use the frame count from the fact chunk.
			padded.reset(static_cast<std::uint8_t*>(NXBasics::Runtime_AllocateWithNewHandler(paddedSize)));

			if (padded == nullptr)
				return false;

			std::memcpy(padded.get(), samples, sampleBytes);
			std::memset(padded.get() + sampleBytes, 0, paddedSize - sampleBytes);
		}

		WAVEFORMATEX destination{ };
		destination.wFormatTag = WAVE_FORMAT_PCM;
		destination.nChannels = source.wfx.nChannels;
		destination.nSamplesPerSec = source.wfx.nSamplesPerSec;
		destination.nBlockAlign = static_cast<WORD>(outputAlignment);
		destination.wBitsPerSample = 16;
		destination.nAvgBytesPerSec = destination.nSamplesPerSec * outputAlignment;
		HACMSTREAM stream = nullptr;

		if (acmStreamOpen(&stream, nullptr, &source.wfx, &destination, nullptr, 0, 0, ACM_STREAMOPENF_NONREALTIME) != MMSYSERR_NOERROR)
		{
			return false;
		}

		DWORD capacity = 0;
		const auto wantedBytes = static_cast<std::uint32_t>(wantedFrames * outputAlignment);
		const bool sized = acmStreamSize(stream, paddedSize, &capacity, ACM_STREAMSIZEF_SOURCE) == MMSYSERR_NOERROR && capacity >= wantedBytes;
		NXBasics::RuntimeBuffer<std::uint8_t> output(sized ? static_cast<std::uint8_t*>(NXBasics::Runtime_AllocateWithNewHandler(capacity)) : nullptr);
		ACMSTREAMHEADER header{ };
		header.cbStruct = sizeof(header);
		header.pbSrc = padded ? padded.get() : samples;
		header.cbSrcLength = paddedSize;
		header.pbDst = output.get();
		header.cbDstLength = capacity;
		bool converted = false;

		if (output != nullptr && acmStreamPrepareHeader(stream, &header, 0) == MMSYSERR_NOERROR)
		{
			converted = acmStreamConvert(stream, &header, ACM_STREAMCONVERTF_START | ACM_STREAMCONVERTF_END) == MMSYSERR_NOERROR && header.cbSrcLengthUsed == paddedSize && header.cbDstLengthUsed >= wantedBytes && header.cbDstLengthUsed <= capacity && header.cbDstLengthUsed % outputAlignment == 0;

			if (acmStreamUnprepareHeader(stream, &header, 0) != MMSYSERR_NOERROR)
				converted = false;
		}

		if (acmStreamClose(stream, 0) != MMSYSERR_NOERROR)
			converted = false;

		if (!converted)
		{
			return false;
		}

		format = destination;
		decoded = std::move(output);
		decodedBytes = wantedBytes;

		return true;
	}

	static std::uint32_t ReadTag(const std::uint8_t* source)
	{
		std::uint32_t value;
		std::memcpy(&value, source, sizeof(value));

		return value;
	}

	SSoundStorage* DecodeWave(SSoundDevice& device, NXBasics::RuntimeBuffer<std::uint8_t>& waveData, std::uint32_t fileSize)
	{
		using namespace NC2DataIds;
		const auto* data = waveData.get();

		if (fileSize < 12u || ReadTag(data) != WaveTag::Riff || ReadTag(data + 8) != WaveTag::Wave)
			return nullptr;

		const auto riffSize = ReadTag(data + 4);

		if (riffSize < 4u || riffSize > fileSize - 8u)
			return nullptr;

		WAVEFORMATEX format{ };
		IMAADPCMWAVEFORMAT compressed{ };
		bool formatFound = false;
		bool factFound = false;
		std::uint32_t factFrames = 0;
		std::uint8_t* samples = nullptr;
		std::uint32_t sampleBytes = 0;
		const auto end = riffSize + 8u;
		std::uint32_t offset = 12;

		while (offset < end)
		{
			if (end - offset < 8u)
				return nullptr;

			const auto tag = ReadTag(data + offset);
			const auto size = ReadTag(data + offset + 4);
			offset += 8u;

			if (size > end - offset)
				return nullptr;

			if (tag == WaveTag::Format && !formatFound)
			{
				constexpr auto pcmHeaderSize = offsetof(WAVEFORMATEX, cbSize);

				if (size < pcmHeaderSize)
					return nullptr;

				std::memcpy(&format, data + offset, pcmHeaderSize);

				if (format.wFormatTag == WAVE_FORMAT_DVI_ADPCM)
				{
					if (size < sizeof(compressed))
						return nullptr;

					std::memcpy(&compressed, data + offset, sizeof(compressed));
				}

				formatFound = true;
			}
			else if (tag == WaveTag::Fact && !factFound)
			{
				if (size < 4u)
					return nullptr;

				factFrames = ReadTag(data + offset);
				factFound = true;
			}
			else if (tag == WaveTag::Data && !samples)
			{
				samples = waveData.get() + offset;
				sampleBytes = size;
			}

			// RIFF chunk lengths exclude the padding byte on odd-sized chunks.
			offset += size;

			if (size & 1u)
			{
				if (offset == end)
					return nullptr;

				++offset;
			}
		}

		if (!formatFound || !samples || !sampleBytes)
			return nullptr;

		if (format.wFormatTag == WAVE_FORMAT_DVI_ADPCM)
		{
			if (factFound && factFrames == 0)
				return nullptr;

			if (!DecodeImaAdpcm(compressed, samples, sampleBytes, factFrames, format, waveData, sampleBytes))
				return nullptr;

			samples = waveData.get();
		}

		if (format.wFormatTag != WAVE_FORMAT_PCM || !format.nChannels || !format.nSamplesPerSec)
			return nullptr;

		const auto bits = format.wBitsPerSample;

		if (bits != 8 && bits != 16 && bits != 24 && bits != 32)
			return nullptr;

		const auto alignment = static_cast<std::uint32_t>(format.nChannels) * (bits / 8u);
		const auto byteRate = static_cast<std::uint64_t>(alignment) * format.nSamplesPerSec;

		if (alignment != format.nBlockAlign || byteRate != format.nAvgBytesPerSec || sampleBytes % alignment != 0)
			return nullptr;

		return CreateSound(device, samples, sampleBytes, format);
	}
}