#pragma once

#include "C2MapGuid.h"

#include <cstddef>
#include <cstdint>
#include <type_traits>

namespace NXBasics
{
	class CBitmap;
	class CFont;
	class CPalette;
}

namespace NC2Logic
{
	struct SGameControlStartupPlayerStorage
	{
		std::uint32_t type, colorId, networkPlayerId;
	};

	struct alignas(4) SGameControlStartupData
	{
		void Reset();
		std::int32_t LocalPlayerIndex() const;

		std::uint32_t mMode{ };
		SCleanMapGuid mSingleMapGuid{ };
		std::uint32_t mSavegameId{ };
		SCleanMapGuid mMultiplayerMapGuid{ };
		std::uint32_t mLocalNetworkPlayerId{ };
		SGameControlStartupPlayerStorage mPlayers[20]{ };
		std::uint32_t mDifficultyLevel{ };
	};

	static_assert(sizeof(SGameControlStartupPlayerStorage) == 12);
	static_assert(offsetof(SGameControlStartupPlayerStorage, colorId) == 4);
	static_assert(offsetof(SGameControlStartupPlayerStorage, networkPlayerId) == 8);
	static_assert(std::is_trivially_copyable_v<SGameControlStartupData>);
	static_assert(offsetof(SGameControlStartupData, mSingleMapGuid) == 0x04);
	static_assert(offsetof(SGameControlStartupData, mSavegameId) == 0x14);
	static_assert(offsetof(SGameControlStartupData, mMultiplayerMapGuid) == 0x18);
	static_assert(offsetof(SGameControlStartupData, mLocalNetworkPlayerId) == 0x28);
	static_assert(offsetof(SGameControlStartupData, mPlayers) == 0x2C);
	static_assert(offsetof(SGameControlStartupData, mDifficultyLevel) == 0x11C);
	static_assert(sizeof(SGameControlStartupData) == 288);
	static_assert(alignof(SGameControlStartupData) == 4);
}

namespace NMasterControlProgram
{
	// The active program state owns the player for the entire movie sequence.
	struct SMoviePlayback
	{
		std::uint8_t requested;
		char stem[200];
		std::uint8_t active, cursorHideRequested;

		void Request(const char* name);
		void ConsumeProperty(const char* property);
		void SetResolution() const;
		static NXBasics::CBitmap* CreateScreen();
		bool Start(NXBasics::CBitmap& screen);
		bool IsPlaying() const;
		void Update() const;
		void Stop();
		void Release();
	};

	struct SPreIngameFmvStorage
	{
		SMoviePlayback movie;
		std::byte unresolvedCB;
		NXBasics::CBitmap* screenBitmap;
	};

	struct STitleScreenStorage
	{
		SMoviePlayback movie;
		std::uint8_t nextIntroPending, prePictureSequence, postPictureSequence;
		std::byte unresolvedCE[2];
		std::uint32_t pictureIndex, pictureStartedAtMilliseconds;
		NXBasics::CBitmap* pictureBitmap;
		NXBasics::CBitmap* screenBitmap;
		NXBasics::CFont* font;
		NXBasics::CPalette* grayscalePalette;
	};

	static_assert(sizeof(SMoviePlayback) == 203);
	static_assert(offsetof(SMoviePlayback, stem) == 1);
	static_assert(offsetof(SMoviePlayback, active) == 201);
	static_assert(offsetof(SPreIngameFmvStorage, screenBitmap) == (sizeof(void*) == 8 ? 208 : 204));
	static_assert(offsetof(STitleScreenStorage, nextIntroPending) == 203);
	static_assert(offsetof(STitleScreenStorage, pictureBitmap) == 216);
	static_assert(sizeof(SPreIngameFmvStorage) == (sizeof(void*) == 8 ? 216 : 208));
	static_assert(sizeof(STitleScreenStorage) == (sizeof(void*) == 8 ? 248 : 232));
}