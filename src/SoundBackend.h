#pragma once

#include "DSManager.h"
#include "XCrtFileAccess.h"

namespace NDSManager
{
	struct SSoundFormat
	{
		std::uint32_t channels;
		std::uint32_t sampleRate;
		std::uint32_t bitsPerSample;
	};

	SSoundDevice* SoundDevice_Open(void* window, SSoundFormat format);
	void SoundDevice_Close(SSoundDevice* device);
	void UpdatePreloads(const SPreloadWave* preloads, std::size_t count);

	// DecodeWave may replace the file buffer with decoded samples. The voice borrows
	// that buffer until Sound_Destroy has stopped playback and released the stream.
	SSoundStorage* DecodeWave(SSoundDevice& device, NXBasics::RuntimeBuffer<std::uint8_t>& data, std::uint32_t fileSize);
	bool LoadWave(SSoundDevice* device, const char* fileName, SSoundStorage*& sound, std::uint8_t*& waveData);
	void Sound_Destroy(SSoundStorage* sound);
	std::int32_t Sound_Play(SSoundStorage* sound, bool loop);
	std::int32_t Sound_SetFrequency(SSoundStorage* sound, std::uint32_t frequency);
	std::int32_t Sound_SetVolumeAndPan(SSoundStorage* sound, std::int32_t volume, std::int32_t pan);
	std::int32_t Sound_Stop(SSoundStorage* sound);
	std::int32_t Sound_ResetPosition(SSoundStorage* sound);
	std::uint32_t Sound_IsPlaying(SSoundStorage* sound);
}