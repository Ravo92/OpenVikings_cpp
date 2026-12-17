#include "RemasterLog.h"
#include "XCrtFileAccess.h"
#include "platform/LocalTime.h"
#include "platform/NativeFiles.h"

#include <array>
#include <atomic>
#include <condition_variable>
#include <cstdarg>
#include <cstdio>
#include <deque>
#include <filesystem>
#include <mutex>
#include <string>
#include <thread>
#include <utility>

namespace NRemaster::Logging
{
	namespace
	{
		constexpr std::size_t CategoryCount = static_cast<std::size_t>(ECategory::Count);

		struct SCategoryFile
		{
			const char* directory;
			const char* extension;
		};

		constexpr std::array<SCategoryFile, CategoryCount> CategoryFiles{ SCategoryFile{ "Network", ".log" }, SCategoryFile{ "AI", ".jsonl" }, SCategoryFile{ "Renderer", ".log" } };

		using NRemaster::Platform::LocalTimestamp;
		using NRemaster::Platform::STimestamp;

		struct SRecord
		{
			ECategory category;
			std::uint64_t sequence;
			STimestamp time;
			std::string message;
		};

		struct SLogger
		{
			std::atomic<std::uint32_t> categories{ 0 };
			std::mutex mutex;
			std::condition_variable ready;
			// The writer drains accepted records in sequence order at shutdown.
			std::deque<SRecord> queue;
			std::filesystem::path directory;
			STimestamp started{ };
			std::thread writer;
			std::uint64_t sequence = 0;
			bool accepting = false;

			~SLogger()
			{
				Stop();
			}

			void Stop() noexcept
			{
				{
					std::lock_guard<std::mutex> lock(mutex);
					accepting = false;
					categories.store(0);
				}
				ready.notify_one();

				if (writer.joinable())
					writer.join();
			}
		};

		SLogger& Log()
		{
			static SLogger instance;

			return instance;
		}

		std::uint32_t Bit(ECategory category)
		{
			const auto index = static_cast<std::uint32_t>(category);

			return index < CategoryCount ? 1u << index : 0;
		}

		std::uint32_t Categories(const char* commandLine)
		{
			std::uint32_t result = 0;

			if (commandLine == nullptr)
				return result;

			const char* cursor = commandLine;

			while (*cursor != 0)
			{
				while (*cursor == ' ' || *cursor == '\t')
					++cursor;

				std::string argument;
				bool quoted = false;

				while (*cursor != 0 && (quoted || (*cursor != ' ' && *cursor != '\t')))
				{
					if (*cursor == '"')
					{
						quoted = !quoted;
					}
					else
					{
						argument += *cursor;
					}

					++cursor;
				}

				if (NXBasics::Runtime_CompareStringsIgnoreCase(argument.c_str(), "-log:network") == 0)
				{
					result |= Bit(ECategory::Network);
				}
				else if (NXBasics::Runtime_CompareStringsIgnoreCase(argument.c_str(), "-log:ai") == 0)
				{
					result |= Bit(ECategory::AI);
				}
				else if (NXBasics::Runtime_CompareStringsIgnoreCase(argument.c_str(), "-log:renderer") == 0)
				{
					result |= Bit(ECategory::Renderer);
				}
			}

			return result;
		}

		void WriteAll(std::FILE* file, const std::string& text)
		{
			std::size_t written = 0;

			while (written < text.size())
			{
				const auto count = std::fwrite(text.data() + written, 1, text.size() - written, file);

				if (count == 0)
					throw 0;

				written += count;
			}
		}

		std::filesystem::path CreateLogPath(const SLogger& log, std::size_t category)
		{
			const auto& file = CategoryFiles[category];
			const auto directory = log.directory / file.directory;
			std::filesystem::create_directories(directory);
			const auto& time = log.started;
			std::array<char, 64> name{ };

			if (std::snprintf(name.data(), name.size(), "%04u%02u%02u_%02u%02u%02u%s", time.year, time.month, time.day, time.hour, time.minute, time.second, file.extension) < 0)
				throw 0;

			return directory / name.data();
		}

		void Run() noexcept
		{
			auto& log = Log();
			std::array<std::FILE*, CategoryCount> files{ };

			try
			{
				for (;;)
				{
					std::deque<SRecord> batch;
					{
						std::unique_lock<std::mutex> lock(log.mutex);
						log.ready.wait(lock, [&]
						               {

							               return !log.accepting || !log.queue.empty();
						               });

						if (log.queue.empty() && !log.accepting)
							break;

						batch.swap(log.queue);
					}

					for (const auto& record : batch)
					{
						const auto index = static_cast<std::size_t>(record.category);

						if (files[index] == nullptr)
						{
							files[index] = NXBasics::OpenAppendFile(CreateLogPath(log, index));

							if (files[index] == nullptr)
								throw 0;
						}

						char prefix[160];

						if (record.category == ECategory::AI && !record.message.empty() && record.message.front() == '{')
						{
							std::snprintf(prefix, sizeof(prefix), "{\"sequence\":%llu,", static_cast<unsigned long long>(record.sequence));
							WriteAll(files[index], std::string(prefix) + record.message.substr(1));
						}
						else
						{
							std::snprintf(prefix, sizeof(prefix), "[%04u-%02u-%02u %02u:%02u:%02u.%03u] [%llu] ", record.time.year, record.time.month, record.time.day, record.time.hour, record.time.minute, record.time.second, record.time.milliseconds, static_cast<unsigned long long>(record.sequence));
							WriteAll(files[index], std::string(prefix) + record.message + (record.message.empty() || record.message.back() != '\n' ? "\n" : ""));
						}
					}

					for (auto* file : files)
					{
						if (file != nullptr && std::fflush(file) != 0)
							throw 0;
					}
				}
			}
			catch (...)
			{
				{
					std::lock_guard<std::mutex> lock(log.mutex);
					log.accepting = false;
					log.categories.store(0);
					// A later session must never write records from a failed session.
					log.queue.clear();
				}
				ReportError("OpenVikings: logging failed; queued records could not all be saved (file system or memory error).\n");
			}

			for (auto* file : files)
			{
				if (file == nullptr)
					continue;

				if (std::fflush(file) != 0 || !NXBasics::SyncFile(file))
					ReportError("OpenVikings: final log flush failed.\n");

				if (std::fclose(file) != 0)
					ReportError("OpenVikings: closing log file failed.\n");
			}
		}
	}

	void Initialize(const char* commandLine) noexcept
	{
		try
		{
			const auto categories = Categories(commandLine);

			if (categories == 0)
				return; // No directory, file or writer thread when logging is disabled.

			auto& log = Log();

			if (log.writer.joinable())
			{

				return;
			}

			log.directory = std::filesystem::current_path() / "logs";
			log.started = LocalTimestamp();
			log.accepting = true;
			log.sequence = 0;

			try
			{
				log.writer = std::thread(Run);
				log.categories.store(categories);
			}
			catch (...)
			{
				log.accepting = false;
				log.categories.store(0);
				throw;
			}

			for (std::size_t i = 0; i < CategoryCount; ++i)
			{
				const auto category = static_cast<ECategory>(i);

				if (category != ECategory::AI)
					Event(category, "log_start", "process=%lu build=%s %s", ProcessId(), __DATE__, __TIME__);
			}
		}
		catch (...)
		{
			ReportError("OpenVikings: logging initialization failed.\n");
		}
	}

	bool Enabled(ECategory category) noexcept
	{

		return (Log().categories.load() & Bit(category)) != 0;
	}

	bool Write(ECategory category, std::string message) noexcept
	{
		if (!Enabled(category))
			return false;

		try
		{
			auto& log = Log();
			{
				std::lock_guard<std::mutex> lock(log.mutex);

				if (!log.accepting || (log.categories.load() & Bit(category)) == 0)
					return false;

				const auto time = LocalTimestamp();
				log.queue.push_back(SRecord{ category, ++log.sequence, time, std::move(message) });
			}
			log.ready.notify_one();
			return true;
		}
		catch (...)
		{
			ReportError("OpenVikings: could not queue a log record (memory allocation failed).\n");

			return false;
		}
	}

	void Event(ECategory category, const char* event, const char* format, ...) noexcept
	{
		if (!Enabled(category))
			return;

		try
		{
			va_list args;
			va_start(args, format);
			const auto count = std::vsnprintf(nullptr, 0, format, args);
			va_end(args);

			if (count < 0)
			{

				return;
			}

			std::string text(static_cast<std::size_t>(count) + 1, '\0');
			va_start(args, format);
			std::vsnprintf(text.data(), text.size(), format, args);
			va_end(args);
			text.resize(static_cast<std::size_t>(count));
			Write(category, std::string(event) + ": " + text);
		}
		catch (...)
		{
			ReportError("OpenVikings: could not format a log record.\n");
		}
	}

	void Shutdown() noexcept
	{
		for (std::size_t i = 0; i < CategoryCount; ++i)
		{
			const auto category = static_cast<ECategory>(i);

			if (category != ECategory::AI)
				Event(category, "log_end", "normal shutdown; draining all accepted records");
		}

		Log().Stop();
	}
}