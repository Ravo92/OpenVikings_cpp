#pragma once

#include <mutex>
#ifdef _WIN32
#include <Windows.h>
#include <objbase.h>
#include <process.h>
#else
#include <SDL3/SDL_thread.h>
#include <chrono>
#include <condition_variable>
#include <system_error>
#include <thread>
#endif

namespace NRemaster::Platform
{
	// The driver needs periodic updates even when no playback requests arrive.
	class MusicThread
	{
		static constexpr unsigned UpdateIntervalMs = 20;
		using Entry = void (*)(void* context, const char* startupError);

#ifdef _WIN32
		HANDLE thread = nullptr;
		HANDLE wake = nullptr;
		Entry entry = nullptr;
		void* context = nullptr;

		static unsigned __stdcall Run(void* data)
		{
			auto& worker = *static_cast<MusicThread*>(data);
			// Creation, playback, message dispatch and driver teardown share one STA.
			const HRESULT apartment = CoInitialize(nullptr);
			worker.entry(worker.context, FAILED(apartment) ? "DMManager: music thread COM initialization failed." : nullptr);

			if (SUCCEEDED(apartment))
				CoUninitialize();

			return 0;
		}
#else
		std::thread thread;
		std::condition_variable wake;

		static void Run(Entry run, void* data)
		{
			run(data, nullptr);
			// A std::thread must release its SDL thread-local storage before exiting.
			SDL_CleanupTLS();
		}
#endif

	  public:
		MusicThread() = default;
		MusicThread(const MusicThread&) = delete;
		MusicThread& operator=(const MusicThread&) = delete;

		bool Start(Entry run, void* data)
		{
#ifdef _WIN32
			wake = CreateEventW(nullptr, FALSE, FALSE, nullptr);

			if (!wake)
				return false;

			entry = run;
			context = data;
			thread = reinterpret_cast<HANDLE>(_beginthreadex(nullptr, 0, Run, this, 0, nullptr));

			if (thread)
				return true;

			CloseHandle(wake);
			return false;
#else

			try
			{
				thread = std::thread(Run, run, data);
				return true;
			}
			catch (const std::system_error&)
			{

				return false;
			}
#endif
		}

		void Notify()
		{
#ifdef _WIN32
			SetEvent(wake);
#else
			wake.notify_one();
#endif
		}

		bool PumpMessages()
		{
#ifdef _WIN32
			MSG message;

			while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE))
			{
				if (message.message == WM_QUIT)
					return false;

				TranslateMessage(&message);
				DispatchMessageW(&message);
			}
#endif

			return true;
		}

		template <class Predicate>
		bool Wait(std::mutex& mutex, Predicate ready)
		{
#ifdef _WIN32
			// The auto-reset event retains a wake sent before the wait begins.
			(void)mutex;
			(void)ready;
			return MsgWaitForMultipleObjectsEx(1, &wake, UpdateIntervalMs, QS_ALLINPUT, MWMO_INPUTAVAILABLE) != WAIT_FAILED;
#else
			std::unique_lock<std::mutex> lock(mutex);
			wake.wait_for(lock, std::chrono::milliseconds(UpdateIntervalMs), ready);

			return true;
#endif
		}

		void Join()
		{
#ifdef _WIN32
			// Allow COM calls on the game thread while the worker releases the driver.
			DWORD signaled = 0;

			if (FAILED(CoWaitForMultipleHandles(0, INFINITE, 1, &thread, &signaled)))
				WaitForSingleObject(thread, INFINITE);

			CloseHandle(thread);
			CloseHandle(wake);
#else
			thread.join();
#endif
		}
	};
}