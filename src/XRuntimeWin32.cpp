#include "XRuntimePlatform.h"

#ifdef _WIN32
#include "RemasterLog.h"
#include "platform/NativeFiles.h"
#include <Windows.h>
#include <array>
#include <cerrno>
#include <cstdlib>
#include <cstring>
#include <cwchar>
#include <direct.h>
#include <fcntl.h>
#include <io.h>
#include <new.h>
#include <share.h>

namespace NRemaster::Logging
{
	unsigned long ProcessId() noexcept
	{

		return ::GetCurrentProcessId();
	}

	void ReportError(const char* message) noexcept
	{
		::OutputDebugStringA(message);
	}
}

namespace NXBasics
{
	std::filesystem::path NativePath(std::string name)
	{

		return std::filesystem::path(name);
	}

	std::filesystem::path ExecutableFile(const char* name)
	{
		std::array<wchar_t, 32768> module{ };
		const auto length = ::GetModuleFileNameW(nullptr, module.data(), static_cast<DWORD>(module.size()));

		if (!length || length >= module.size())
			return { };

		return std::filesystem::path(module.data()).parent_path() / name;
	}

	std::FILE* OpenAppendFile(const std::filesystem::path& path)
	{

		return _wfopen(path.c_str(), L"ab");
	}

	bool SyncFile(std::FILE* file)
	{

		return _commit(_fileno(file)) == 0;
	}

	std::uint32_t FileLength(std::FILE* file)
	{

		return Runtime_GetFileSize(static_cast<std::uint32_t>(_fileno(file)));
	}

	namespace
	{
		bool CopyLegacyFindData(const _finddata32i64_t& native, RuntimeFindData* result)
		{
			// Remaster: keep the 280-byte ABI without truncating large file sizes.

			if (native.size < 0 || static_cast<std::uint64_t>(native.size) >= UINT32_MAX)
			{
				errno = EOVERFLOW;
				return false;
			}

			result->attrib = native.attrib;
			result->time_create = native.time_create;
			result->time_access = native.time_access;
			result->time_write = native.time_write;
			result->size = static_cast<std::uint32_t>(native.size);
			std::memcpy(result->name, native.name, sizeof(result->name));
			result->name[sizeof(result->name) - 1] = '\0';

			return true;
		}
	}

	RuntimeNewHandler Runtime_SetNewHandler(RuntimeNewHandler handler)
	{

		return _set_new_handler(handler);
	}

	std::int32_t Runtime_SetNewHandlerMode(std::int32_t mode)
	{

		return _set_new_mode(mode);
	}

	RuntimeNewHandler RuntimePlatform::AllocationFailureHandler(bool requested)
	{
		// In new mode the UCRT already tried the handler inside malloc.

		return requested && _query_new_mode() == 0 ? _query_new_handler() : nullptr;
	}

	// Native process exit runs registered callbacks in reverse order.
	RuntimeOnExitCallback Runtime_RegisterOnExit(RuntimeOnExitCallback callback)
	{

		return _onexit(callback);
	}

	char* Runtime_DuplicateString(const char* source)
	{

		return _strdup(source);
	}

	wchar_t* Runtime_DuplicateWideString(const wchar_t* source)
	{

		return _wcsdup(source);
	}

	std::int32_t Runtime_CompareStringsIgnoreCase(const char* first, const char* second)
	{

		return _stricmp(first, second);
	}

	std::int32_t Runtime_CompareStringsIgnoreCaseN(const char* first, const char* second, std::uint32_t count)
	{

		return _strnicmp(first, second, count);
	}

	char* Runtime_LowercaseString(char* text)
	{

		return _strlwr(text);
	}

	char* Runtime_LongToString(std::int32_t value, char* destination, std::int32_t radix)
	{

		return _ltoa(value, destination, radix);
	}

	std::int32_t RuntimePlatform::FormatString(char* destination, std::int32_t capacity, const char* format, va_list arguments)
	{

		return _vsnprintf(destination, static_cast<std::size_t>(capacity), format, arguments);
	}

	std::int32_t Runtime_Open(const char* fileName, std::uint32_t flags, std::uint32_t permissions)
	{

		return _sopen(fileName, static_cast<int>(flags), _SH_DENYNO, static_cast<int>(permissions));
	}

	std::int32_t Runtime_Close(std::uint32_t descriptor)
	{

		return _close(static_cast<int>(descriptor));
	}

	std::int32_t Runtime_Read(std::uint32_t descriptor, void* destination, std::uint32_t byteCount)
	{

		return _read(static_cast<int>(descriptor), destination, byteCount);
	}

	std::int32_t Runtime_Write(std::uint32_t descriptor, const void* data, std::uint32_t byteCount)
	{

		return _write(static_cast<int>(descriptor), data, byteCount);
	}

	std::uint32_t Runtime_Seek(std::uint32_t descriptor, std::int32_t offset, std::uint32_t origin)
	{

		return static_cast<std::uint32_t>(_lseek(static_cast<int>(descriptor), offset, static_cast<int>(origin)));
	}

	std::uint32_t Runtime_GetFileSize(std::uint32_t descriptor)
	{
		const auto size = _filelengthi64(static_cast<int>(descriptor));

		if (size < 0 || size >= UINT32_MAX)
		{
			if (size >= UINT32_MAX)
				errno = EOVERFLOW;

			return UINT32_MAX;
		}

		return static_cast<std::uint32_t>(size);
	}

	std::int32_t Runtime_CreateDirectory(const char* path)
	{

		return _mkdir(path);
	}

	std::int32_t Runtime_RemoveFile(const char* fileName)
	{

		return std::remove(fileName);
	}

	bool Runtime_ReplaceFile(const char* source, const char* destination)
	{

		return MoveFileExA(source, destination, MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) != 0;
	}

	std::int32_t Runtime_RenameFile(const char* oldFileName, const char* newFileName)
	{

		return std::rename(oldFileName, newFileName);
	}

	void Runtime_SplitPath(const char* path, char* drive, char* directory, char* baseName, char* extension)
	{
		_splitpath(path, drive, directory, baseName, extension);
	}

	void Runtime_MakePath(char* path, const char* drive, const char* directory, const char* baseName, const char* extension)
	{
		_makepath(path, drive, directory, baseName, extension);
	}

	std::intptr_t Runtime_FindFirst(const char* pattern, RuntimeFindData* result)
	{
		static_assert(sizeof(_finddata32_t) == sizeof(RuntimeFindData));
		static_assert(offsetof(_finddata32_t, name) == offsetof(RuntimeFindData, name));

		if (pattern == nullptr || result == nullptr)
		{
			errno = EINVAL;
			return -1;
		}

		_finddata32i64_t native{ };
		const auto handle = _findfirst32i64(pattern, &native);

		if (handle == -1)
			return -1;

		do
		{
			if (CopyLegacyFindData(native, result))
				return handle;
		} while (_findnext32i64(handle, &native) == 0);
		_findclose(handle);

		return -1;
	}

	std::int32_t Runtime_FindNext(std::intptr_t searchHandle, RuntimeFindData* result)
	{
		if (result == nullptr)
		{
			errno = EINVAL;
			return -1;
		}

		_finddata32i64_t native{ };

		while (_findnext32i64(searchHandle, &native) == 0)
			if (CopyLegacyFindData(native, result))
				return 0;

		return -1;
	}

	std::int32_t Runtime_FindClose(std::intptr_t searchHandle)
	{

		return _findclose(searchHandle);
	}

	char* Runtime_GetLocalTimeString(char* destination)
	{
		SYSTEMTIME time;
		GetLocalTime(&time);
		std::sprintf(destination, "%02u:%02u:%02u", static_cast<unsigned>(time.wHour), static_cast<unsigned>(time.wMinute), static_cast<unsigned>(time.wSecond));

		return destination;
	}

	std::FILE* RuntimePlatform::OpenStream(const char* fileName, const char* mode)
	{

		return std::fopen(fileName, mode);
	}

	std::FILE* RuntimePlatform::CreateTemporaryStream()
	{
		// UCRT tmpfile uses the drive root. Use the user's writable temp directory instead.
		wchar_t directory[MAX_PATH];
		wchar_t path[MAX_PATH];
		const auto length = GetTempPathW(MAX_PATH, directory);

		if (length == 0 || length >= MAX_PATH || GetTempFileNameW(directory, L"OVK", 0, path) == 0)
		{
			errno = EIO;
			return nullptr;
		}

		const auto handle = CreateFileW(path, GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_TEMPORARY | FILE_FLAG_DELETE_ON_CLOSE, nullptr);

		if (handle == INVALID_HANDLE_VALUE)
		{
			DeleteFileW(path);
			errno = EIO;
			return nullptr;
		}

		const auto descriptor = _open_osfhandle(reinterpret_cast<std::intptr_t>(handle), _O_RDWR | _O_BINARY);

		if (descriptor == -1)
		{
			CloseHandle(handle);
			return nullptr;
		}

		const auto file = _fdopen(descriptor, "w+b");

		if (file == nullptr)
		{
			_close(descriptor);
			return nullptr;
		}

		return file;
	}
}
#endif