#include "RendererFrameProfile.h"
#include "C2LifetimeAccess.h"
#include "SwitchIdentifiers.h"
#include "RemasterLog.h"
#include "X2DApplication.h"

#include <array>
#include <cstddef>
#include <chrono>

namespace NRemaster::Rendering
{
	namespace
	{
		constexpr std::array<const char*, static_cast<std::size_t>(EHumanAiPhase::Count)> AiNames{ "conditions", "movement", "exploration", "animal_claim", "perform", "machine", "start", "finish", "failure" };

		struct SHumanAiProfile
		{
			std::array<std::uint64_t, AiNames.size()> ticks{ };
			std::array<std::uint32_t, AiNames.size()> calls{ };
			std::uint64_t peak = 0;
			std::uint64_t scoutTicks = 0;
			std::uint32_t scoutCalls = 0, maxScoutRadius = 0;
			std::size_t peakPhase = 0;
			std::uint32_t human = 0, job = 0, task = 0, step = 0, parameter = 0, action = 0;
		};

		struct SFrameProfile
		{
			std::array<std::uint64_t, static_cast<std::size_t>(EFramePhase::Count)> ticks{ };
			EFramePhase phase = EFramePhase::Count;
			std::uint64_t phaseStarted = 0, lastFrame = 0, frame = 0;
			double millisecondsPerTick = 0;
			bool focusEvent = false;
			std::uint32_t gameTicks = 0;
			SHumanAiProfile ai;
			std::uint64_t projections = 0, landscapes = 0;
			std::uint64_t computed = 0, skipped = 0;
		};

		thread_local SFrameProfile gFrameProfile;
		thread_local CHumanAiScope* gAiScope = nullptr;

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

	CHumanAiScope::CHumanAiScope(EHumanAiPhase phase, const void* human) noexcept : mPhase(phase)
	{
		// The task machine is also called outside the moveable tick.

		if (gFrameProfile.phase != EFramePhase::TickHumanAi || !gFrameProfile.millisecondsPerTick)
		{

			return;
		}

		// Capture the inputs before the callback can replace the task or remove the human.
		using NC2Lifetime::Read;
		mHuman = Read<std::uint32_t>(human, NC2Layout::HumanOffset::HumanId);
		mJob = Read<std::uint32_t>(human, NC2Layout::HumanOffset::JobType);
		mTask = Read<std::uint32_t>(human, NC2Layout::HumanOffset::CurrentTask);
		mStep = Read<std::uint32_t>(human, NC2Layout::HumanOffset::CurrentTaskStep);
		mParameter = Read<std::uint32_t>(human, NC2Layout::HumanOffset::CurrentTaskParameter);
		mAction = Read<std::uint32_t>(human, NC2Layout::HumanOffset::AtomicAction);

		if (phase == EHumanAiPhase::Exploration && mJob == SwitchIds::HumanJob::Scout)
		{
			auto& ai = gFrameProfile.ai;
			++ai.scoutCalls;
			const auto radius = Read<std::uint32_t>(human, NC2Layout::HumanOffset::ExplorationRadius);

			if (radius > ai.maxScoutRadius)
				ai.maxScoutRadius = radius;
		}

		mParent = gAiScope;
		gAiScope = this;
		mStart = ReadClock();
	}

	CHumanAiScope::~CHumanAiScope()
	{
		if (gAiScope != this)
		{

			return;
		}

		const auto elapsed = ReadClock() - mStart;
		gAiScope = mParent;

		if (mParent)
			mParent->mChildren += elapsed;

		const auto exclusive = elapsed - mChildren;
		auto& ai = gFrameProfile.ai;
		const auto index = static_cast<std::size_t>(mPhase);
		++ai.calls[index];
		ai.ticks[index] += exclusive;

		if (mPhase == EHumanAiPhase::Exploration && mJob == SwitchIds::HumanJob::Scout)
			ai.scoutTicks += exclusive;

		if (exclusive > ai.peak)
		{
			ai.peak = exclusive;
			ai.peakPhase = index;
			ai.human = mHuman;
			ai.job = mJob;
			ai.task = mTask;
			ai.step = mStep;
			ai.parameter = mParameter;
			ai.action = mAction;
		}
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

	std::uint64_t CurrentProfileFrame() noexcept
	{

		return gFrameProfile.millisecondsPerTick && gFrameProfile.lastFrame ? gFrameProfile.frame + 1 : 0;
	}

	void ResetFrameProfile() noexcept
	{
		auto& profile = gFrameProfile;
		profile.lastFrame = 0;
		profile.focusEvent = false;
		profile.gameTicks = 0;
		profile.ai = { };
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
			Logging::Event(Logging::ECategory::Renderer, "frame_profile", "revision=46 frame=%llu size=%dx%d hardware_world=%u hardware_hud=%u video=%u verify=%u frame_ms=%.3f terrain_ms=%.3f terrain_inputs_ms=%.3f terrain_submit_ms=%.3f sprites_ms=%.3f readback_ms=%.3f readback_queue_ms=%.3f present_ms=%.3f present_probe_ms=%.3f gpu_prev_before=%d gpu_prev_after=%d gpu_current_before=%d gpu_current_after=%d gpu_marker=%llu gpu_pending_before=%d gpu_pending_after=%d gpu_oldest_before_ms=%.3f gpu_oldest_after_ms=%.3f gpu_oldest_frame_before=%llu gpu_oldest_frame_after=%llu dxgi_present=%lld dxgi_displayed_before=%lld dxgi_displayed_after=%lld dxgi_stats=0x%08X sprite_bins=%d matrix_fusion=%d matrix_dispatches=%u fused_dispatches=%u saved_dispatches=%u game_logic_ms=%.3f game_ticks=%u tick_moveables_ms=%.3f tick_human_ms=%.3f tick_animal_ms=%.3f tick_vehicle_ms=%.3f tick_path_ms=%.3f tick_ai_ms=%.3f tick_houses_ms=%.3f tick_construction_ms=%.3f tick_bio_ms=%.3f tick_landscape_ms=%.3f tick_control_ms=%.3f tick_callbacks_ms=%.3f gui_ms=%.3f gui_input_ms=%.3f gui_desktop_ms=%.3f gui_snapshot_ms=%.3f gui_labels_ms=%.3f world_setup_ms=%.3f static_update_ms=%.3f world_copy_ms=%.3f foreground_ms=%.3f landscape_background_ms=%.3f landscape_foreground_ms=%.3f reused_projections=%llu reused_landscapes=%llu computed_projections=%llu skipped_projections=%llu downsample_ms=%.3f minimap_ms=%.3f frame_capture_ms=%.3f presentation_setup_ms=%.3f messages_ms=%.3f focus_ms=%.3f inactive_wait_ms=%.3f audio_ms=%.3f window_active=%u app_active=%u focus_event=%u other_ms=%.3f vsync=%u present=0x%08X", static_cast<unsigned long long>(++profile.frame), width, height, static_cast<unsigned>(hardwareWorld), static_cast<unsigned>(hardwareHud), static_cast<unsigned>(video), static_cast<unsigned>(verify), static_cast<double>(frameTicks) * profile.millisecondsPerTick, ms(EFramePhase::Terrain), ms(EFramePhase::TerrainInputs), ms(EFramePhase::TerrainSubmit), ms(EFramePhase::Sprites), ms(EFramePhase::Readback), ms(EFramePhase::ReadbackQueue), ms(EFramePhase::Present), ms(EFramePhase::PresentProbe), present.previousBefore, present.previousAfter, present.currentBefore, present.currentAfter, static_cast<unsigned long long>(present.marker), present.pendingBefore, present.pendingAfter, present.oldestBefore, present.oldestAfter, static_cast<unsigned long long>(present.oldestFrameBefore), static_cast<unsigned long long>(present.oldestFrameAfter), static_cast<long long>(present.presentId), static_cast<long long>(present.displayedBefore), static_cast<long long>(present.displayedAfter), present.statisticsStatus, present.spriteBins, present.matrixFusion, present.matrixDispatches, present.fusedDispatches, present.savedDispatches, logic, profile.gameTicks, moveables, human, animal, vehicle, path, ai, ms(EFramePhase::TickHouses), ms(EFramePhase::TickConstruction), ms(EFramePhase::TickBio), ms(EFramePhase::TickLandscape), ms(EFramePhase::TickControl), ms(EFramePhase::TickCallbacks), gui, ms(EFramePhase::GuiInput), ms(EFramePhase::GuiDesktop), ms(EFramePhase::GuiSnapshot), ms(EFramePhase::GuiLabels), ms(EFramePhase::WorldSetup), ms(EFramePhase::StaticUpdate), ms(EFramePhase::WorldCopy), ms(EFramePhase::Foreground), ms(EFramePhase::LandscapeBackground), ms(EFramePhase::LandscapeForeground), static_cast<unsigned long long>(profile.projections), static_cast<unsigned long long>(profile.landscapes), static_cast<unsigned long long>(profile.computed), static_cast<unsigned long long>(profile.skipped), ms(EFramePhase::Downsample), ms(EFramePhase::Minimap), ms(EFramePhase::FrameCapture), ms(EFramePhase::PresentationSetup), ms(EFramePhase::Messages), ms(EFramePhase::Focus), ms(EFramePhase::InactiveWait), ms(EFramePhase::Audio), static_cast<unsigned>(app && app->IsWindowActive()), static_cast<unsigned>(app && app->IsApplicationActive()), static_cast<unsigned>(profile.focusEvent), static_cast<double>(other) * profile.millisecondsPerTick, static_cast<unsigned>(vsync), static_cast<unsigned>(presentStatus));
			const auto& detail = profile.ai;

			if (detail.calls[static_cast<std::size_t>(EHumanAiPhase::Conditions)] != 0)
			{
				const auto duration = [&](EHumanAiPhase phase)
				{

					return static_cast<double>(detail.ticks[static_cast<std::size_t>(phase)]) * profile.millisecondsPerTick;
				};
				const auto calls = [&](EHumanAiPhase phase)
				{

					return detail.calls[static_cast<std::size_t>(phase)];
				};
				// Keep the movement total comparable to revision 42.
				const double movement = duration(EHumanAiPhase::Movement) + duration(EHumanAiPhase::Exploration) + duration(EHumanAiPhase::AnimalClaim);
				Logging::Event(Logging::ECategory::Renderer, "human_ai_profile", "revision=46 frame=%llu conditions_ms=%.4f movement_ms=%.4f movement_other_ms=%.4f exploration_ms=%.4f animal_claim_ms=%.4f scout_exploration_ms=%.4f exploration_calls=%u animal_claim_calls=%u scout_calls=%u scout_radius_max=%u perform_ms=%.4f machine_ms=%.4f start_ms=%.4f finish_ms=%.4f failure_ms=%.4f conditions=%u movement=%u perform=%u machine=%u start=%u finish=%u failure=%u peak_ms=%.4f peak_phase=%s human=%u job=%u task=%u step=%u parameter=%u action=%u", static_cast<unsigned long long>(profile.frame), duration(EHumanAiPhase::Conditions), movement, duration(EHumanAiPhase::Movement), duration(EHumanAiPhase::Exploration), duration(EHumanAiPhase::AnimalClaim), static_cast<double>(detail.scoutTicks) * profile.millisecondsPerTick, calls(EHumanAiPhase::Exploration), calls(EHumanAiPhase::AnimalClaim), detail.scoutCalls, detail.maxScoutRadius, duration(EHumanAiPhase::Perform), duration(EHumanAiPhase::Machine), duration(EHumanAiPhase::Start), duration(EHumanAiPhase::Finish), duration(EHumanAiPhase::Failure), calls(EHumanAiPhase::Conditions), calls(EHumanAiPhase::Movement), calls(EHumanAiPhase::Perform), calls(EHumanAiPhase::Machine), calls(EHumanAiPhase::Start), calls(EHumanAiPhase::Finish), calls(EHumanAiPhase::Failure), static_cast<double>(detail.peak) * profile.millisecondsPerTick, AiNames[detail.peakPhase], detail.human, detail.job, detail.task, detail.step, detail.parameter, detail.action);
			}
		}

		profile.ticks = { };
		profile.lastFrame = now;
		profile.focusEvent = false;
		profile.gameTicks = 0;
		profile.ai = { };
		profile.projections = profile.landscapes = 0;
		profile.computed = profile.skipped = 0;
	}
}