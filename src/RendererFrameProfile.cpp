#include "RendererFrameProfile.h"
#include "RemasterLog.h"
#include "X2DApplication.h"

#include <array>
#include <cstddef>
#include <chrono>

namespace NRemaster::Rendering
{
	namespace
	{
		struct SFrameProfile
		{
			std::array<std::uint64_t, static_cast<std::size_t>(EFramePhase::Count)> ticks{ };
			EFramePhase phase = EFramePhase::Count;
			std::uint64_t phaseStarted = 0, lastFrame = 0, frame = 0;
			double millisecondsPerTick = 0;
			bool focusEvent = false;
			std::uint32_t gameTicks = 0;
			std::uint64_t projections = 0, landscapes = 0;
			std::uint64_t computed = 0, skipped = 0;
		};

		thread_local SFrameProfile gFrameProfile;

		std::uint64_t ReadClock() noexcept
		{

			return std::chrono::steady_clock::now().time_since_epoch().count();
		}

		void AccumulatePhase(std::uint64_t now) noexcept
		{
			auto& profile = gFrameProfile;

			if (profile.phase != EFramePhase::Count && profile.phaseStarted != 0 && now >= profile.phaseStarted)
				profile.ticks[static_cast<std::size_t>(profile.phase)] += now - profile.phaseStarted;

			profile.phaseStarted = now;
		}
	}

	CFramePhaseScope::CFramePhaseScope(EFramePhase phase) noexcept
	{
		auto& profile = gFrameProfile;

		if (profile.millisecondsPerTick == 0)
		{

			return;
		}

		AccumulatePhase(ReadClock());
		mPrevious = profile.phase;
		profile.phase = phase;

		if (phase == EFramePhase::Focus)
			profile.focusEvent = true;

		if (phase == EFramePhase::TickMoveables)
			++profile.gameTicks;

		mActive = true;
	}

	CFramePhaseScope::~CFramePhaseScope()
	{
		End();
	}

	void CFramePhaseScope::End() noexcept
	{
		if (!mActive)
		{

			return;
		}

		AccumulatePhase(ReadClock());
		gFrameProfile.phase = mPrevious;
		mActive = false;
	}

	void RecordFieldReuse(std::uint32_t projections, std::uint32_t landscapes, std::uint32_t computed, std::uint32_t skipped) noexcept
	{
		gFrameProfile.projections += projections;
		gFrameProfile.landscapes += landscapes;
		gFrameProfile.computed += computed;
		gFrameProfile.skipped += skipped;
	}

	void EnableFrameProfile(bool enabled) noexcept
	{
		using Tick = std::chrono::steady_clock::period;
		gFrameProfile.millisecondsPerTick = enabled && Logging::Enabled(Logging::ECategory::Renderer)
		                                        ? 1000.0 * Tick::num / Tick::den
		                                        : 0.0;
		ResetFrameProfile();
	}

	void ResetFrameProfile() noexcept
	{
		auto& profile = gFrameProfile;
		profile.lastFrame = 0;
		profile.focusEvent = false;
		profile.gameTicks = 0;
		profile.projections = profile.landscapes = 0;
		profile.computed = profile.skipped = 0;
		profile.ticks = { };
		profile.phaseStarted = profile.phase == EFramePhase::Count ? 0 : ReadClock();
	}

	void LogFrameProfile(int width, int height, bool hardwareWorld, bool hardwareHud, bool video, bool verify, bool vsync, std::uint32_t presentStatus, const SPresentProfile& present) noexcept
	{
		auto& profile = gFrameProfile;

		if (profile.millisecondsPerTick == 0)
		{

			return;
		}

		const auto now = ReadClock();
		AccumulatePhase(now);

		if (profile.lastFrame != 0 && now >= profile.lastFrame)
		{
			const auto frameTicks = now - profile.lastFrame;
			std::uint64_t phaseTicks = 0;

			for (const auto ticks : profile.ticks)
			{
				phaseTicks += ticks;
			}

			const auto ms = [&](EFramePhase phase)
			{

				return static_cast<double>(profile.ticks[static_cast<std::size_t>(phase)]) * profile.millisecondsPerTick;
			};
			// Keep the revision 39 totals comparable. Child timings are a
			// breakdown of those totals and were accumulated exclusively.
			const auto human = ms(EFramePhase::TickHuman) + ms(EFramePhase::TickHumanPath) + ms(EFramePhase::TickHumanAi);
			const auto animal = ms(EFramePhase::TickAnimal) + ms(EFramePhase::TickAnimalPath) + ms(EFramePhase::TickAnimalAi);
			const auto vehicle = ms(EFramePhase::TickVehicle) + ms(EFramePhase::TickVehiclePath) + ms(EFramePhase::TickVehicleAi);
			const auto moveables = ms(EFramePhase::TickMoveables) + human + animal + vehicle;
			const auto path = ms(EFramePhase::TickHumanPath) + ms(EFramePhase::TickAnimalPath) + ms(EFramePhase::TickVehiclePath);
			const auto ai = ms(EFramePhase::TickHumanAi) + ms(EFramePhase::TickAnimalAi) + ms(EFramePhase::TickVehicleAi);
			const auto logic = ms(EFramePhase::GameLogic) + moveables + ms(EFramePhase::TickHouses) + ms(EFramePhase::TickConstruction) + ms(EFramePhase::TickBio) + ms(EFramePhase::TickLandscape) + ms(EFramePhase::TickControl) + ms(EFramePhase::TickCallbacks);
			const auto gui = ms(EFramePhase::Gui) + ms(EFramePhase::GuiInput) + ms(EFramePhase::GuiDesktop) + ms(EFramePhase::GuiLabels) + ms(EFramePhase::GuiSnapshot);
			const auto* app = NXSys2DApp::CApplication::sTheObjectPtr;
			const auto other = frameTicks > phaseTicks ? frameTicks - phaseTicks : 0;
			Logging::Event(Logging::ECategory::Renderer, "frame_profile", "revision=41 frame=%llu size=%dx%d hardware_world=%u hardware_hud=%u video=%u verify=%u frame_ms=%.3f terrain_ms=%.3f terrain_inputs_ms=%.3f terrain_submit_ms=%.3f sprites_ms=%.3f readback_ms=%.3f readback_queue_ms=%.3f present_ms=%.3f present_probe_ms=%.3f gpu_prev_before=%d gpu_prev_after=%d gpu_current_before=%d gpu_current_after=%d sprite_bins=%d game_logic_ms=%.3f game_ticks=%u tick_moveables_ms=%.3f tick_human_ms=%.3f tick_animal_ms=%.3f tick_vehicle_ms=%.3f tick_path_ms=%.3f tick_ai_ms=%.3f tick_houses_ms=%.3f tick_construction_ms=%.3f tick_bio_ms=%.3f tick_landscape_ms=%.3f tick_control_ms=%.3f tick_callbacks_ms=%.3f gui_ms=%.3f gui_input_ms=%.3f gui_desktop_ms=%.3f gui_snapshot_ms=%.3f gui_labels_ms=%.3f world_setup_ms=%.3f static_update_ms=%.3f world_copy_ms=%.3f foreground_ms=%.3f landscape_background_ms=%.3f landscape_foreground_ms=%.3f reused_projections=%llu reused_landscapes=%llu computed_projections=%llu skipped_projections=%llu downsample_ms=%.3f minimap_ms=%.3f frame_capture_ms=%.3f presentation_setup_ms=%.3f messages_ms=%.3f focus_ms=%.3f inactive_wait_ms=%.3f audio_ms=%.3f window_active=%u app_active=%u focus_event=%u other_ms=%.3f vsync=%u present=0x%08X", static_cast<unsigned long long>(++profile.frame), width, height, static_cast<unsigned>(hardwareWorld), static_cast<unsigned>(hardwareHud), static_cast<unsigned>(video), static_cast<unsigned>(verify), static_cast<double>(frameTicks) * profile.millisecondsPerTick, ms(EFramePhase::Terrain), ms(EFramePhase::TerrainInputs), ms(EFramePhase::TerrainSubmit), ms(EFramePhase::Sprites), ms(EFramePhase::Readback), ms(EFramePhase::ReadbackQueue), ms(EFramePhase::Present), ms(EFramePhase::PresentProbe), present.previousBefore, present.previousAfter, present.currentBefore, present.currentAfter, present.spriteBins, logic, profile.gameTicks, moveables, human, animal, vehicle, path, ai, ms(EFramePhase::TickHouses), ms(EFramePhase::TickConstruction), ms(EFramePhase::TickBio), ms(EFramePhase::TickLandscape), ms(EFramePhase::TickControl), ms(EFramePhase::TickCallbacks), gui, ms(EFramePhase::GuiInput), ms(EFramePhase::GuiDesktop), ms(EFramePhase::GuiSnapshot), ms(EFramePhase::GuiLabels), ms(EFramePhase::WorldSetup), ms(EFramePhase::StaticUpdate), ms(EFramePhase::WorldCopy), ms(EFramePhase::Foreground), ms(EFramePhase::LandscapeBackground), ms(EFramePhase::LandscapeForeground), static_cast<unsigned long long>(profile.projections), static_cast<unsigned long long>(profile.landscapes), static_cast<unsigned long long>(profile.computed), static_cast<unsigned long long>(profile.skipped), ms(EFramePhase::Downsample), ms(EFramePhase::Minimap), ms(EFramePhase::FrameCapture), ms(EFramePhase::PresentationSetup), ms(EFramePhase::Messages), ms(EFramePhase::Focus), ms(EFramePhase::InactiveWait), ms(EFramePhase::Audio), static_cast<unsigned>(app && app->IsWindowActive()), static_cast<unsigned>(app && app->IsApplicationActive()), static_cast<unsigned>(profile.focusEvent), static_cast<double>(other) * profile.millisecondsPerTick, static_cast<unsigned>(vsync), static_cast<unsigned>(presentStatus));
		}

		profile.ticks = { };
		profile.lastFrame = now;
		profile.focusEvent = false;
		profile.gameTicks = 0;
		profile.projections = profile.landscapes = 0;
		profile.computed = profile.skipped = 0;
	}
}