#pragma once

#include <cstdint>

namespace NGameMusic
{
	// Property and save-game values.
	enum class Mode : std::int32_t
	{
		Off = 1,
		Score = 2,
		Disc = 3
	};

	// Borrowed game-thread interfaces. A missing backend or disabled manager
	// returns nullptr. Neither the UI nor world callbacks own playback resources.
	struct IScore
	{
		virtual void Play(std::int32_t event, std::uint32_t variant) = 0;
		virtual bool PendingOrPlaying() const = 0;
		virtual int Volume() const = 0;
		virtual void SetVolume(int percent) = 0;

	  protected:
		~IScore() = default;
	};

	struct ICompactDisc
	{
		virtual std::uint32_t ReadTrackCount() = 0;
		virtual std::uint32_t CurrentTrack() = 0;
		virtual void Start(std::uint32_t track) = 0;
		virtual void Stop() = 0;
		virtual int Volume() = 0;
		virtual void SetVolume(int percent) = 0;

	  protected:
		~ICompactDisc() = default;
	};

	IScore* Score();
	ICompactDisc* Disc();
	Mode SelectedMode();

	// Master control owns both managers. Join the worker before engine teardown,
	// keeping the managers available until outstanding callbacks unregister.
	void StartUp();
	void Update();
	void StopWorker();
	void ShutDown();

	void StopScore();
	void StartCdTrack(std::uint32_t track);
	void StopCdIfPlaying();
}