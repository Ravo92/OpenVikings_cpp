#include "GameApplication.h"
#include "RemasterCrashDumps.h"
#include "X2DApplication.h"

namespace
{
	// Original functions: FUN_0047a9a4 and FUN_0047a9d9.
	class SingleInstanceGuard
	{
	  public:
		explicit SingleInstanceGuard(const char* name) : mMutex(CreateMutexA(nullptr, FALSE, name))
		{
			// A failed creation still allows startup. Only an existing mutex prevents it.
			mAlreadyRunning = mMutex && GetLastError() == ERROR_ALREADY_EXISTS;
		}

		~SingleInstanceGuard()
		{
			if (mMutex)
				CloseHandle(mMutex);
		}

		SingleInstanceGuard(const SingleInstanceGuard&) = delete;
		SingleInstanceGuard& operator=(const SingleInstanceGuard&) = delete;

		bool AlreadyRunning() const
		{

			return mAlreadyRunning;
		}

	  private:
		HANDLE mMutex;
		bool mAlreadyRunning;
	};
}

int NRemaster::RunGame(EGameVariant variant, HINSTANCE instance, HINSTANCE previousInstance, LPSTR commandLine, int showCommand, IGameServices* services)
{
	int helperExitCode = 0;

	if (CrashDumps::RunHelperIfRequested(commandLine, helperExitCode))
		return helperExitCode;

	if (services && services->RequestRelaunch())
		return 0;

	CrashDumps::Initialize();

	if (variant == EGameVariant::Northland)
	{
		MessageBoxW(nullptr, L"The Northland launcher is ready, but its game-data loading is not implemented yet.", L"OpenVikings - Northland", MB_OK | MB_ICONINFORMATION);
		return ERROR_NOT_SUPPORTED;
	}

	SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
	InitializeGame(variant);
	const SingleInstanceGuard guard(GetGameMutexName());

	if (guard.AlreadyRunning())
		return 0;

	NXSys2DApp::SApplicationControl control;
	control.instance = instance;
	control.previousInstance = previousInstance;
	control.commandLine = commandLine;
	control.showCommand = showCommand;
	control.fullscreen = true;
	RunGame(control, services);

	return 0;
}