#pragma once

#include <cstdint>

namespace NRemaster::Rendering
{
	enum class EFramePhase : std::uint8_t
	{
		GameLogic,
		Gui,
		WorldSetup,
		StaticUpdate,
		WorldCopy,
		Foreground,
		LandscapeBackground,
		LandscapeForeground,
		Downsample,
		Minimap,
		FrameCapture,
		PresentationSetup,
		Terrain,
		TerrainInputs,
		TerrainSubmit,
		Sprites,
		Readback,
		ReadbackQueue,
		Present,
		Messages,
		Focus,
		InactiveWait,
		Audio,
		Count
	};

	class CFramePhaseScope
	{
	  public:
		explicit CFramePhaseScope(EFramePhase phase) noexcept;
		~CFramePhaseScope();
		CFramePhaseScope(const CFramePhaseScope&) = delete;
		CFramePhaseScope& operator=(const CFramePhaseScope&) = delete;
		void End() noexcept;

	  private:
		EFramePhase mPrevious = EFramePhase::Count;
		bool mActive = false;
	};

	void RecordFieldReuse(std::uint32_t projections, std::uint32_t landscapes) noexcept;
	void EnableFrameProfile(bool enabled) noexcept;
	void ResetFrameProfile() noexcept;
	void LogFrameProfile(int width, int height, bool hardwareWorld, bool hardwareHud, bool video, bool verify, bool vsync, std::uint32_t presentStatus) noexcept;
}