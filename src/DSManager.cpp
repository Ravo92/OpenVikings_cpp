#include "SoundBackend.h"
#include "C2E2StaticDataSoundFX.h"
#include "GameMusic.h"
#include "DSManager.h"
#include "platform/Clock.h"
#include "GuiToolsBase.h"
#include "GameProfile.h"
#include "MasterControlProgram.h"
#include "MasterPropertyManager.h"
#include "XCrtFileAccess.h"
#include "XFile.h"
#include "XNumericConstants.h"
#include "XStringMemory.h"

#include <iterator>
#include <cstddef>
#include <cstdint>

namespace NDSManager
{
	namespace
	{
		// Remaster-only state for the singleton mixer; native object and save layouts stay unchanged.
		struct SRemasterMixState
		{
			std::uint32_t preloadVolume[1000];
			std::uint32_t preloadPan[1000];
			std::uint32_t transientVolume[40];
			std::uint32_t transientMultiplier[40];
			bool transientOverride[40];
		};

		SRemasterMixState gRemasterMix{ };

		std::uint32_t ClampRemasterVolume(std::uint32_t volume)
		{

			return volume > 100u ? 100u : volume;
		}

		void ApplyRemasterSoundMix(SSoundStorage* sound, std::uint32_t volume, std::uint32_t multiplier, std::uint32_t pan)
		{
			if (sound == nullptr)
			{

				return;
			}

			const auto effectiveVolume = ClampRemasterVolume(volume) * ClampRemasterVolume(multiplier) / 100u;
			const auto attenuation = effectiveVolume == 0 ? -10000 : (static_cast<std::int32_t>(effectiveVolume) - 100) * 20;
			const auto position = (static_cast<std::int32_t>(pan > 128u ? 128u : pan) - 64) * 156;
			Sound_SetVolumeAndPan(sound, attenuation, position);
		}
	}

	// Original function: FUN_0040471f
	CManager::CManager(void* window, bool initialize) : mWindow(window)
	{
		gRemasterMix = { };

		for (std::uint32_t index = 0; index < std::size(mPreloadWaves); ++index)
		{
			gRemasterMix.preloadVolume[index] = 100;
			gRemasterMix.preloadPan[index] = 64;
		}

		sTheObjectPtr = this;

		if (initialize)
			Quality_Set(1);
	}

	// Original function: FUN_00404762
	CManager::~CManager()
	{
		// Preload names survive device changes, even when opening the new device fails.

		for (SPreloadWave& entry : mPreloadWaves)
		{
			entry.Exit();
		}

		for (SFireAndForgetWave& slot : mFireAndForgetWaves)
		{
			slot.Exit();
		}

		l_Device_Exit();

		sTheObjectPtr = nullptr;
	}

	// Original function: FUN_00404797
	void CManager::System_Update()
	{
		static_assert(offsetof(CManager, mFireAndForgetWaves) == (sizeof(void*) == 8 ? 32040 : 0x3E9C));
		static_assert(offsetof(CManager, mVolumeTransitions) == (sizeof(void*) == 8 ? 33328 : 0x41C0));

		if (mInitialized == 0)
		{

			return;
		}

		UpdatePreloads(mPreloadWaves, std::size(mPreloadWaves));

		for (SFireAndForgetWave& slot : mFireAndForgetWaves)
		{
			if (slot.active != 0)
			{
				if (slot.sound == nullptr || Sound_IsPlaying(slot.sound) == 0)
					slot.Exit();
			}
		}

		for (SVolumeTransition& transition : mVolumeTransitions)
		{
			if (transition.active == 0)
				continue;

			if (!PreloadWave_IsRunning(transition.identifier))
			{
				transition.active = 0;
				continue;
			}

			const auto now = NRemaster::Platform::Milliseconds();
			const auto elapsed = now - transition.lastUpdate;
			transition.lastUpdate = now;
			const auto target = static_cast<double>(transition.targetVolume);
			auto next = transition.currentVolume + static_cast<double>(elapsed) * transition.changePerMillisecond;
			const bool finished = transition.changePerMillisecond >= 0.0 ? next >= target : next <= target;

			if (finished)
				next = target;

			transition.currentVolume = next;
			const auto identifier = transition.identifier;
			const auto volume = next > 0.0 && next < 1.0 ? 1u : static_cast<std::uint32_t>(next);
			gRemasterMix.preloadVolume[identifier] = volume;
			ApplyRemasterSoundMix(mPreloadWaves[identifier].sound, volume, mMainVolume, gRemasterMix.preloadPan[identifier]);

			if (finished)
			{
				transition.active = 0;

				if (transition.targetVolume == 0)
					PreloadWave_Stop(identifier);
			}
		}
	}

	// Original function: FUN_004048d7
	bool CManager::Quality_Set(std::int32_t quality)
	{
		if constexpr (!HasSoundQualitySelection)
		{
			return mInitialized != 0 || l_Device_Init();
		}

		if (mInitialized != 0)
		{
			FireAndForget_StopAll();

			for (SPreloadWave& entry : mPreloadWaves)
			{
				if (entry.active != 0)
					entry.FreeData();
			}

			l_Device_Exit();
		}

		mQuality = quality;

		if (!l_Device_Init())
			return false;

		for (SPreloadWave& entry : mPreloadWaves)
		{
			if (entry.active == 0)
				continue;

			char resolvedFileName[260];

			if (!NXBasics::CFile::FileSystem_Tool_GetRealFilename(entry.fileName, resolvedFileName))
			{
				entry.Exit();
				continue;
			}

			if (!LoadWave(mSoundDevice, resolvedFileName, entry.sound, entry.waveData))
			{
				entry.Exit();
				continue;
			}

			if (entry.sound != nullptr)
			{
				const std::uint32_t attenuationBits = (mMainVolume - 100u) * 5u * 4u;
				Sound_SetVolumeAndPan(entry.sound, NXBasics::Runtime_TimeSigned32(attenuationBits), 0);
			}
		}

		return true;
	}

	// Original function: FUN_0040499b
	bool LoadWave(SSoundDevice* device, const char* fileName, SSoundStorage*& sound, std::uint8_t*& waveData)
	{
		sound = nullptr;
		waveData = nullptr;

		if (!device || !fileName || !NXBasics::CFile::FileSystem_Tool_FileExists(fileName, true))
			return false;

		NXBasics::CFile file(fileName, true);
		const auto fileSize = file.GetSize();

		if (fileSize < 12u || fileSize == UINT32_MAX)
			return false;

		NXBasics::RuntimeBuffer<std::uint8_t> bytes(static_cast<std::uint8_t*>(NXBasics::Runtime_AllocateWithNewHandler(fileSize)));

		if (!bytes)
			return false;

		file.Read(bytes.get(), fileSize);

		if (file.GetPosition() != fileSize)
			return false;

		sound = DecodeWave(*device, bytes, fileSize);

		if (!sound)
			return false;

		waveData = bytes.release();

		return true;
	}

	static void ReleaseWave(SSoundStorage*& sound, std::uint8_t*& waveData)
	{
		if (sound)
		{
			Sound_Destroy(sound);
			NXBasics::Runtime_Free(sound);
			sound = nullptr;
		}

		NXBasics::Runtime_Free(waveData);
		waveData = nullptr;
	}

	// Original function: FUN_00404aac
	void CManager::MainVolume_Set(std::int32_t volume)
	{
		if (volume < 0)
		{
			volume = 0;
		}
		else if (volume > 100)
		{
			volume = 100;
		}

		mMainVolume = static_cast<std::uint32_t>(volume);

		if (mInitialized == 0)
		{

			return;
		}

		for (std::uint32_t identifier = 0; identifier < std::size(mPreloadWaves); ++identifier)
		{
			SPreloadWave& entry = mPreloadWaves[identifier];

			if (entry.active != 0)
				ApplyRemasterSoundMix(entry.sound, gRemasterMix.preloadVolume[identifier], mMainVolume, gRemasterMix.preloadPan[identifier]);
		}

		for (std::uint32_t index = 0; index < std::size(mFireAndForgetWaves); ++index)
		{
			SFireAndForgetWave& slot = mFireAndForgetWaves[index];

			if (slot.active == 0)
				continue;

			const auto multiplier = gRemasterMix.transientOverride[index] ? gRemasterMix.transientMultiplier[index] : mMainVolume;
			ApplyRemasterSoundMix(slot.sound, gRemasterMix.transientVolume[index], multiplier, 64);
		}
	}

	// Original function: FUN_00404b62
	bool CManager::l_Device_Init()
	{
		SSoundFormat format{ 1, 11025, 8 };

		if (mQuality == 1)
		{
			format = { 1, 22050, 16 };
		}
		else if (mQuality == 2)
		{
			format = { 2, 44100, 16 };
		}

		mSoundDevice = SoundDevice_Open(mWindow, format);
		mInitialized = mSoundDevice != nullptr;

		return mInitialized != 0;
	}

	// Original function: FUN_00404bdb
	void CManager::l_Device_Exit()
	{
		if (mSoundDevice)
			SoundDevice_Close(mSoundDevice);

		mSoundDevice = nullptr;
		mInitialized = 0;
	}

	// Original function: FUN_00404bff
	bool CManager::PreloadWave_Load(const char* fileName, std::uint32_t* identifier)
	{
		*identifier = NXBasics::IntegerRange::UInt32Maximum;

		if (mInitialized == 0)
			return false;

		char resolvedFileName[260];

		if (!NXBasics::CFile::FileSystem_Tool_GetRealFilename(fileName, resolvedFileName))
			return false;

		const auto capacity = static_cast<std::uint32_t>(std::size(mPreloadWaves));
		std::uint32_t firstFree = capacity;

		for (std::uint32_t candidate = 0; candidate < capacity; ++candidate)
		{
			const SPreloadWave& entry = mPreloadWaves[candidate];

			if (entry.active == 0)
			{
				if (firstFree == capacity)
					firstFree = candidate;

				continue;
			}

			if (entry.fileName != nullptr && NXBasics::Runtime_CompareStringsIgnoreCase(fileName, entry.fileName) == 0)
			{
				*identifier = candidate;
				return true;
			}
		}

		const auto index = firstFree;

		if (index == capacity)
			return false;

		SPreloadWave& entry = mPreloadWaves[index];
		entry = { };
		gRemasterMix.preloadVolume[index] = 100;
		gRemasterMix.preloadPan[index] = 64;

		if (!LoadWave(mSoundDevice, resolvedFileName, entry.sound, entry.waveData))
		{
			entry.Exit();
			return false;
		}

		if (entry.sound != nullptr)
		{
			const std::uint32_t attenuationBits = (mMainVolume - 100u) * 5u * 4u;
			Sound_SetVolumeAndPan(entry.sound, NXBasics::Runtime_TimeSigned32(attenuationBits), 0);
		}

		entry.active = 1;

		entry.fileName = NXBasics::StringDuplicate(fileName);

		if (!entry.fileName)
		{
			entry.Exit();
			return false;
		}

		*identifier = index;

		return true;
	}

	void CManager::StartPlayback(SSoundStorage* sound, std::uint32_t repeatCount) const
	{
		if (!sound)
		{

			return;
		}

		const auto frequency = mFrequencyPercent * NRemaster::GetSoundPlaybackBaseRate() / 100u;
		Sound_SetFrequency(sound, frequency);

		// Counts above one select a continuous loop. Negative sentinels play once.
		Sound_Play(sound, NXBasics::Runtime_TimeSigned32(repeatCount) > 1);
	}

	// Original function: FUN_00404ced
	bool CManager::PreloadWave_Play(std::uint32_t identifier, std::uint32_t volume, std::uint32_t repeatCount, std::uint32_t pan, bool transitionRequested, std::uint32_t durationMilliseconds)
	{
		if (mInitialized == 0 || identifier >= std::size(mPreloadWaves))
			return false;

		auto* entry = &mPreloadWaves[identifier];

		if (entry->active == 0)
			return false;

		volume = ClampRemasterVolume(volume);
		const std::uint32_t volumeProduct = mMainVolume * volume;
		const std::uint32_t effectiveVolume = volumeProduct / 100u;

		if (effectiveVolume == 0)
			return true;

		if (entry->sound != nullptr && Sound_IsPlaying(entry->sound) != 0)
			return false;

		gRemasterMix.preloadVolume[identifier] = volume;
		gRemasterMix.preloadPan[identifier] = pan > 128u ? 128u : pan;

		for (SVolumeTransition& transition : mVolumeTransitions)
		{
			if (transition.identifier == identifier)
				transition.active = 0;
		}

		bool transitionCreated = false;

		if (transitionRequested && durationMilliseconds != 0)
		{
			std::uint32_t index = 0;

			while (index < std::size(mVolumeTransitions) && mVolumeTransitions[index].active != 0)
				++index;

			if (index != std::size(mVolumeTransitions))
			{
				SVolumeTransition* transition = &mVolumeTransitions[index];
				const std::uint32_t now = NRemaster::Platform::Milliseconds();

				transition->currentVolume = 0.0;
				transition->lastUpdate = now;
				transition->identifier = identifier;
				transition->targetVolume = NXBasics::Runtime_TimeSigned32(volume);
				transition->active = 1;

				transition->changePerMillisecond = static_cast<double>(volume) / static_cast<double>(durationMilliseconds);

				transitionCreated = true;
			}
		}

		if (transitionCreated)
			gRemasterMix.preloadVolume[identifier] = 0;

		ApplyRemasterSoundMix(entry->sound, gRemasterMix.preloadVolume[identifier], mMainVolume, gRemasterMix.preloadPan[identifier]);

		StartPlayback(entry->sound, repeatCount);

		return true;
	}

	// Original function: FUN_00404e2d
	bool CManager::PreloadWave_IsRunning(std::uint32_t identifier)
	{
		if (!mInitialized || identifier >= std::size(mPreloadWaves))
			return false;

		const auto& entry = mPreloadWaves[identifier];

		return entry.active && entry.sound && Sound_IsPlaying(entry.sound);
	}

	// Original function: FUN_00404e5c; remaster fades start from the current logical gain and retain pan.
	bool CManager::PreloadWave_ChangeVolume(std::uint32_t identifier, std::uint32_t volume, bool transitionRequested, std::uint32_t durationMilliseconds)
	{
		if (identifier >= std::size(mPreloadWaves) || !PreloadWave_IsRunning(identifier))
			return false;

		volume = ClampRemasterVolume(volume);
		SVolumeTransition* selected = nullptr;

		if (transitionRequested && durationMilliseconds != 0)
		{
			for (SVolumeTransition& transition : mVolumeTransitions)
			{
				if (transition.active != 0 && transition.identifier == identifier)
				{
					selected = &transition;
					break;
				}

				if (selected == nullptr && transition.active == 0)
					selected = &transition;
			}

			if (selected != nullptr)
			{
				const auto current = selected->active != 0 ? selected->currentVolume : static_cast<double>(gRemasterMix.preloadVolume[identifier]);
				selected->identifier = identifier;
				selected->targetVolume = static_cast<std::int32_t>(volume);
				selected->currentVolume = current;
				selected->changePerMillisecond = (static_cast<double>(volume) - current) / static_cast<double>(durationMilliseconds);
				selected->lastUpdate = NRemaster::Platform::Milliseconds();
				selected->active = 1;
				return true;
			}
		}
		// Immediate changes and a full fade table apply the requested value directly.

		for (SVolumeTransition& transition : mVolumeTransitions)
		{
			if (transition.identifier == identifier)
				transition.active = 0;
		}

		gRemasterMix.preloadVolume[identifier] = volume;

		if (volume == 0)
			return PreloadWave_Stop(identifier);

		ApplyRemasterSoundMix(mPreloadWaves[identifier].sound, volume, mMainVolume, gRemasterMix.preloadPan[identifier]);

		return true;
	}

	// Original function: FUN_00404f5c
	bool CManager::PreloadWave_Stop(std::uint32_t identifier)
	{
		if (mInitialized == 0 || identifier >= std::size(mPreloadWaves))
			return false;

		for (SVolumeTransition& transition : mVolumeTransitions)
		{
			if (transition.identifier == identifier)
				transition.active = 0;
		}

		auto& entry = mPreloadWaves[identifier];

		if (!entry.active)
			return false;

		if (entry.sound)
		{
			Sound_Stop(entry.sound);
			Sound_ResetPosition(entry.sound);
		}

		return true;
	}

	// Original function: FUN_00404f91
	bool CManager::PreloadWave_Unload(std::uint32_t identifier)
	{
		static_assert(offsetof(CManager, mPreloadWaves) == (sizeof(void*) == 8 ? 40 : 0x1C));
		static_assert(sizeof(mPreloadWaves) == 1000 * sizeof(SPreloadWave));

		if (!mInitialized || identifier >= std::size(mPreloadWaves))
			return false;

		auto* entry = &mPreloadWaves[identifier];

		if (entry->active != 0)
			entry->Exit();

		return true;
	}

	// Original function: FUN_00404fb7
	void SPreloadWave::Exit()
	{
		FreeData();

		NXBasics::Runtime_Free(fileName);
		fileName = nullptr;
		active = 0;
	}

	// Original function: FUN_00404fd6
	void SPreloadWave::FreeData()
	{
		ReleaseWave(sound, waveData);
	}

	// Original function: FUN_00405008
	bool CManager::FireAndForget_LoadAndPlay(const char* fileName, std::uint32_t volume, std::uint32_t identifier, std::uint32_t repeatCount, bool deferPlayback, bool useVolumeOverride, std::uint32_t volumeOverride)
	{
		static_assert(offsetof(CManager, mInitialized) == (sizeof(void*) == 8 ? 8 : 0x04));
		static_assert(offsetof(CManager, mSoundDevice) == (sizeof(void*) == 8 ? 16 : 0x08));
		static_assert(offsetof(CManager, mMainVolume) == (sizeof(void*) == 8 ? 28 : 0x10));
		static_assert(offsetof(CManager, mFrequencyPercent) == (sizeof(void*) == 8 ? 32 : 0x14));
		static_assert(offsetof(CManager, mNextSequence) == (sizeof(void*) == 8 ? 36 : 0x18));

		if (mInitialized == 0)
			return false;

		char resolvedFileName[260];

		if (!NXBasics::CFile::FileSystem_Tool_GetRealFilename(fileName, resolvedFileName))
			return false;

		volume = ClampRemasterVolume(volume);
		const std::uint32_t volumeMultiplier = useVolumeOverride ? ClampRemasterVolume(volumeOverride) : mMainVolume;
		const std::uint32_t volumeProduct = volume * volumeMultiplier;
		const std::uint32_t effectiveVolume = volumeProduct / 100u;

		if (effectiveVolume == 0)
			return true;

		const std::uint32_t slotIndex = l_FireAndForget_GetFreeSlot();
		SFireAndForgetWave& slot = mFireAndForgetWaves[slotIndex];

		if (!LoadWave(mSoundDevice, resolvedFileName, slot.sound, slot.waveData))
		{
			slot.Exit();
			return false;
		}

		gRemasterMix.transientVolume[slotIndex] = volume;
		gRemasterMix.transientMultiplier[slotIndex] = volumeMultiplier;
		gRemasterMix.transientOverride[slotIndex] = useVolumeOverride;
		ApplyRemasterSoundMix(slot.sound, volume, volumeMultiplier, 64);

		if (!deferPlayback)
			StartPlayback(slot.sound, repeatCount);

		slot.active = 1;
		slot.sequence = mNextSequence;
		slot.identifier = identifier;
		++mNextSequence;

		return true;
	}

	// Original function: FUN_00405119
	bool CManager::FireAndForget_IsRunning(std::uint32_t identifier)
	{
		for (const SFireAndForgetWave& slot : mFireAndForgetWaves)
		{
			if (slot.active != 0 && slot.identifier == identifier)
				return true;
		}

		return false;
	}

	// Original function: FUN_00405141
	bool CManager::FireAndForget_StopAll()
	{
		if (mInitialized == 0)
			return false;

		for (SFireAndForgetWave& slot : mFireAndForgetWaves)
		{
			if (slot.active != 0)
				slot.Exit();
		}

		return true;
	}

	// Original function: FUN_0040516c
	bool CManager::FireAndForget_Stop(std::uint32_t identifier)
	{
		if (mInitialized == 0)
			return false;

		for (SFireAndForgetWave& slot : mFireAndForgetWaves)
		{
			if (slot.active != 0 && slot.identifier == identifier)
				slot.Exit();
		}

		return true;
	}

	// Original function: FUN_004051a3
	std::uint32_t CManager::l_FireAndForget_GetFreeSlot()
	{
		static_assert(offsetof(CManager, mFireAndForgetWaves) == (sizeof(void*) == 8 ? 32040 : 0x3E9C));

		std::uint32_t oldestIndex = 0;
		std::uint32_t oldestAge = 0;
		std::uint32_t index = 0;

		while (index < std::size(mFireAndForgetWaves))
		{
			const SFireAndForgetWave& slot = mFireAndForgetWaves[index];

			if (slot.active == 0)
				break;

			// Unsigned subtraction keeps the age valid across a sequence counter wrap.
			const auto age = mNextSequence - slot.sequence;

			if (age > oldestAge)
			{
				oldestAge = age;
				oldestIndex = index;
			}

			++index;
		}

		if (index == std::size(mFireAndForgetWaves))
		{
			mFireAndForgetWaves[oldestIndex].Exit();
			index = oldestIndex;
		}

		SFireAndForgetWave& slot = mFireAndForgetWaves[index];

		slot = { };
		slot.identifier = NXBasics::IntegerRange::UInt32Maximum;

		return index;
	}

	// Original function: FUN_00405207
	void SFireAndForgetWave::Exit()
	{
		ReleaseWave(sound, waveData);

		active = 0;
	}

	// Original function: FUN_00485fdd
	void CManager::Jingle_Play(std::uint32_t event)
	{
		if (NMasterControlProgram::CMasterControlProgram::sTheObjectPtr->IsInMainMenuLifecycle())
			return;

		if (NMasterPropertyManager::CPropertyManager::sTheObjectPtr->Property_GetIntegerValue("fx_jingles_off") != 0)
			return;

		const std::uint32_t jingleEvent = event + 0x15u;

		if (NGameMusic::SelectedMode() == NGameMusic::Mode::Score)
			NGameMusic::Score()->Play(NXBasics::Runtime_TimeSigned32(jingleEvent), 0);

		if (sTheObjectPtr == nullptr || sTheObjectPtr->mInitialized == 0)
			return;

		const auto* effects = NC2E2::CE2StaticDataSoundFXManager::sTheObjectPtr;

		if (!effects || !effects->jingles)
			return;

		for (std::uint32_t index = 0; index < effects->jingleCount; ++index)
		{
			const auto& jingle = effects->jingles[index];

			if (jingle.event != jingleEvent)
				continue;

			const auto identifier = index + 0x87E85u;

			if (!sTheObjectPtr->FireAndForget_IsRunning(identifier))
				sTheObjectPtr->FireAndForget_LoadAndPlay(jingle.fileName, jingle.volume, identifier, 1, false, false, 100);

			return;
		}
	}
}

namespace NC2GuiToolsBase
{
	// Original function: FUN_004e2b8d
	void FXTool_ClickConfirm()
	{
		auto* manager = NDSManager::CManager::sTheObjectPtr;

		if (manager != nullptr)
			manager->FireAndForget_LoadAndPlay("data\\engine2d\\bin\\sounds\\gui\\click_confirm.wav", 100u, NXBasics::IntegerRange::UInt32Maximum, 1u, false, false, 100u);
	}

	// Original function: FUN_004e2bae
	void FXTool_Fail()
	{
		auto* manager = NDSManager::CManager::sTheObjectPtr;

		if (manager != nullptr)
			manager->FireAndForget_LoadAndPlay("data\\engine2d\\bin\\sounds\\gui\\click_fail.wav", 100u, NXBasics::IntegerRange::UInt32Maximum, 1u, false, false, 100u);
	}

	// Original function: FUN_004e2bcf
	void FXTool_Chat()
	{
		auto* manager = NDSManager::CManager::sTheObjectPtr;

		if (manager != nullptr)
		{
			manager->FireAndForget_LoadAndPlay("data\\engine2d\\bin\\sounds\\gui\\chat_incoming.wav", 100u, NXBasics::IntegerRange::UInt32Maximum, 1u, false, false, 100u);
		}
	}

}