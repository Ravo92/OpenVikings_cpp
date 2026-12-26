#pragma once

#include <cstdint>

namespace NRemaster::Rendering
{
	enum class EFramePhase : std::uint8_t
	{
		GameLogic,
		Gui,
		TickMoveables,
		TickHuman,
		TickHumanPath,
		TickHumanAi,
		TickAnimal,
		TickAnimalPath,
		TickAnimalAi,
		TickVehicle,
		TickVehiclePath,
		TickVehicleAi,
		TickHouses,
		TickConstruction,
		TickBio,
		TickLandscape,
		TickControl,
		TickCallbacks,
		GuiInput,
		GuiDesktop,
		GuiSnapshot,
		GuiLabels,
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
		PresentProbe,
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

	struct SPresentProfile
	{
		int spriteBins = -1;
		int previousBefore = -1, previousAfter = -1;
		int currentBefore = -1, currentAfter = -1;
	};

	void RecordFieldReuse(std::uint32_t projections, std::uint32_t landscapes, std::uint32_t computed, std::uint32_t skipped) noexcept;
	void EnableFrameProfile(bool enabled) noexcept;
	void ResetFrameProfile() noexcept;
	void LogFrameProfile(int width, int height, bool hardwareWorld, bool hardwareHud, bool video, bool verify, bool vsync, std::uint32_t presentStatus, const SPresentProfile& present) noexcept;
}