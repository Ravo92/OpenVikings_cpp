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

	enum class EHumanAiPhase : std::uint8_t
	{
		Conditions,
		Movement,
		Exploration,
		AnimalClaim,
		Perform,
		Machine,
		Start,
		Finish,
		Failure,
		Count
	};

	class CHumanAiScope
	{
	  public:
		CHumanAiScope(EHumanAiPhase phase, const void* human) noexcept;
		~CHumanAiScope();
		CHumanAiScope(const CHumanAiScope&) = delete;
		CHumanAiScope& operator=(const CHumanAiScope&) = delete;

	  private:
		CHumanAiScope* mParent = nullptr;
		std::uint64_t mStart = 0, mChildren = 0;
		std::uint32_t mHuman, mJob, mTask, mStep, mParameter, mAction;
		EHumanAiPhase mPhase;
	};

	struct SPresentProfile
	{
		int spriteBins = -1;
		int matrixFusion = -1;
		std::uint32_t matrixDispatches = 0, fusedDispatches = 0, savedDispatches = 0;
		int previousBefore = -1, previousAfter = -1;
		int currentBefore = -1, currentAfter = -1;
		std::uint64_t marker = 0;
		std::uint64_t oldestFrameBefore = 0, oldestFrameAfter = 0;
		int pendingBefore = -1, pendingAfter = -1;
		double oldestBefore = -1, oldestAfter = -1;
		std::int64_t presentId = -1, displayedBefore = -1, displayedAfter = -1;
		std::uint32_t statisticsStatus = 0;
	};

	void RecordFieldReuse(std::uint32_t projections, std::uint32_t landscapes, std::uint32_t computed, std::uint32_t skipped) noexcept;
	void EnableFrameProfile(bool enabled) noexcept;
	std::uint64_t CurrentProfileFrame() noexcept;
	void ResetFrameProfile() noexcept;
	void LogFrameProfile(int width, int height, bool hardwareWorld, bool hardwareHud, bool video, bool verify, bool vsync, std::uint32_t presentStatus, const SPresentProfile& present) noexcept;
}