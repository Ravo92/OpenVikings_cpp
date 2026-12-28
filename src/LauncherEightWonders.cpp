#include "GameApplication.h"
#include "RemasterLog.h"

#include <cstdlib>
#include <filesystem>
#include <string>

class ISteamUtils;

namespace
{
	// Optional remaster integration. Use the Steamworks flat C API (SDK 1.59 or newer).
	constexpr unsigned int AppId = 351870;
#ifdef _WIN64
	constexpr wchar_t SteamLibrary[] = L"steam_api64.dll";
#else
	constexpr wchar_t SteamLibrary[] = L"steam_api.dll";
#endif

	using NRemaster::Logging::ECategory;
	using NRemaster::Logging::Event;

	class SteamSession final : public NRemaster::IGameServices
	{
	  public:
		SteamSession() = default;
		SteamSession(const SteamSession&) = delete;
		SteamSession& operator=(const SteamSession&) = delete;

		~SteamSession()
		{
			if (mActive)
				mShutdown();

			if (mLibrary)
				FreeLibrary(mLibrary);
		}

		bool RequestRelaunch() override
		{
			for (int i = 1; i < __argc; ++i)
			{
				if (lstrcmpiA(__argv[i], "-nosteam") == 0)
					return false;
			}

			wchar_t context[32]{ };
			const DWORD length = GetEnvironmentVariableW(L"SteamAppId", context, ARRAYSIZE(context));

			if (length && (length >= ARRAYSIZE(context) || lstrcmpW(context, L"351870") != 0))
			{
				mStatus = "unexpected_app_id";

				return false;
			}

			std::wstring path(32768, L'\0');
			const DWORD count = GetModuleFileNameW(nullptr, path.data(), static_cast<DWORD>(path.size()));

			if (!count || count >= path.size())
			{
				mStatus = "executable_path_failed";

				return false;
			}

			path.resize(count);
			const std::filesystem::path executable(path);
			const auto directory = executable.parent_path();
			// A Visual Studio working directory can point to Steam even for a different executable.
			const auto common = directory.parent_path();
			const auto manifest = common.parent_path() / L"appmanifest_351870.acf";
			const bool game = lstrcmpiW(executable.filename().c_str(), L"Game.exe") == 0 && lstrcmpiW(directory.filename().c_str(), L"Cultures 8th Wonder") == 0;
			const bool installed = game && lstrcmpiW(common.filename().c_str(), L"common") == 0 && GetFileAttributesW(manifest.c_str()) != INVALID_FILE_ATTRIBUTES;
			const bool relaunch = !length && installed && !IsDebuggerPresent() && __argc == 1;

			if (!length && !relaunch && GetFileAttributesW(L"steam_appid.txt") == INVALID_FILE_ATTRIBUTES)
			{
				mStatus = "standalone";

				return false;
			}

			const auto runtime = directory / SteamLibrary;
			mLibrary = LoadLibraryExW(runtime.c_str(), nullptr, LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_SYSTEM32);

			if (!mLibrary)
			{
				mError = GetLastError();
				mStatus = "runtime_unavailable";

				return false;
			}

			const auto restart = Resolve<bool(__cdecl*)(unsigned int)>("SteamAPI_RestartAppIfNecessary");
			mInit = Resolve<decltype(mInit)>("SteamAPI_InitFlat");
			mShutdown = Resolve<decltype(mShutdown)>("SteamAPI_Shutdown");
			mRunCallbacks = Resolve<decltype(mRunCallbacks)>("SteamAPI_RunCallbacks");
			mUtils = Resolve<decltype(mUtils)>("SteamAPI_SteamUtils_v011");

			if (!mUtils)
				mUtils = Resolve<decltype(mUtils)>("SteamAPI_SteamUtils_v010");

			mGetAppId = Resolve<decltype(mGetAppId)>("SteamAPI_ISteamUtils_GetAppID");
			mOverlayEnabled = Resolve<decltype(mOverlayEnabled)>("SteamAPI_ISteamUtils_IsOverlayEnabled");

			if (!restart || !mInit || !mShutdown || !mRunCallbacks || !mUtils || !mGetAppId || !mOverlayEnabled)
			{
				mInit = nullptr;
				mStatus = "incompatible_runtime";

				return false;
			}

			// Steam must be able to acquire the game mutex in the relaunched process.

			return relaunch && restart(AppId);
		}

		void Initialize() override
		{
			if (!mInit)
			{
				Event(ECategory::Renderer, "steam_start", "status=%s win32=%lu", mStatus, mError);

				return;
			}

			char error[1024]{ };
			const int result = mInit(&error);

			if (result != 0)
			{
				Event(ECategory::Renderer, "steam_start", "status=init_failed result=%d detail=%.1023s", result, error);

				return;
			}

			const auto utils = mUtils();
			const auto id = utils ? mGetAppId(utils) : 0u;

			if (id != AppId)
			{
				mShutdown();
				Event(ECategory::Renderer, "steam_start", "status=unexpected_app_id actual=%u", id);

				return;
			}

			mActive = true;
			Event(ECategory::Renderer, "steam_start", "status=ready app_id=%u", id);
		}

		void RunCallbacks() override
		{
			if (!mActive)
				return;

			mRunCallbacks();

			if (!NRemaster::Logging::Enabled(ECategory::Renderer))
				return;

			const auto now = GetTickCount64();

			if (now < mNextCheck)
				return;

			mNextCheck = now + 1000;
			const auto utils = mUtils();

			if (!utils)
			{

				return;
			}

			const int available = mOverlayEnabled(utils) ? 1 : 0;

			if (available != mLastOverlayState)
			{
				Event(ECategory::Renderer, "steam_overlay", "available=%d", available);
				mLastOverlayState = available;
			}
		}

	  private:
		template <typename T>
		T Resolve(const char* name) const
		{

			return reinterpret_cast<T>(GetProcAddress(mLibrary, name));
		}

		HMODULE mLibrary = nullptr;
		int(__cdecl* mInit)(char (*)[1024]) = nullptr;
		void(__cdecl* mShutdown)() = nullptr;
		void(__cdecl* mRunCallbacks)() = nullptr;
		ISteamUtils*(__cdecl* mUtils)() = nullptr;
		unsigned int(__cdecl* mGetAppId)(ISteamUtils*) = nullptr;
		bool(__cdecl* mOverlayEnabled)(ISteamUtils*) = nullptr;
		const char* mStatus = "disabled";
		DWORD mError = 0;
		bool mActive = false;
		ULONGLONG mNextCheck = 0;
		int mLastOverlayState = -1;
	};
}

int WINAPI WinMain(_In_ HINSTANCE instance, _In_opt_ HINSTANCE previousInstance, _In_ LPSTR commandLine, _In_ int showCommand)
{
	SteamSession steam;

	return NRemaster::RunGame(NRemaster::EGameVariant::EighthWonder, instance, previousInstance, commandLine, showCommand, &steam);
}