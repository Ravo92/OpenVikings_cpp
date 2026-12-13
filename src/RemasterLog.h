#pragma once

#include <cstdint>
#include <string>

namespace NRemaster::Logging
{
	enum class ECategory : std::uint8_t
	{
		Network,
		AI,
		Renderer,
		Count
	};

	// The application starts the writer in the game data directory before creating producers.
	void Initialize(const char* commandLine) noexcept;
	unsigned long ProcessId() noexcept;
	// Immediate diagnostic output is available even when the file writer is stopped.
	void ReportError(const char* message) noexcept;
	bool Enabled(ECategory category) noexcept;
	bool Write(ECategory category, std::string message) noexcept;
	void Event(ECategory category, const char* event, const char* format, ...) noexcept;
	// Call after the last producer stops. Waits for queued records to reach disk.
	void Shutdown() noexcept;
}
