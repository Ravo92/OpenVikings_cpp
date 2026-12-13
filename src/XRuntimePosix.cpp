#include "XRuntimePlatform.h"

#ifndef _WIN32
#include "RemasterLog.h"
#include "platform/NativeFiles.h"
#include <SDL3/SDL_filesystem.h>
#include <algorithm>
#include <atomic>
#include <cctype>
#include <cerrno>
#include <charconv>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <cwchar>
#include <filesystem>
#include <fcntl.h>
#include <fnmatch.h>
#include <mutex>
#include <new>
#include <string>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>
#include <vector>

namespace NRemaster::Logging
{
	unsigned long ProcessId() noexcept
	{

		return static_cast<unsigned long>(::getpid());
	}

	void ReportError(const char* message) noexcept
	{
		std::fputs(message, stderr);
	}
}

namespace NXBasics
{
	namespace fs = std::filesystem;

	// Keep DOS spelling in archive keys. Resolve loose files at the OS boundary only.
	fs::path NativePath(std::string name)
	{
		std::replace(name.begin(), name.end(), '\\', '/');
		const fs::path path(name);
		std::error_code error;

		if (fs::exists(path, error))
			return path;

		fs::path resolved = path.root_path();

		for (const auto& part : path.relative_path())
		{
			auto next = resolved / part;

			if (!part.empty() && !fs::exists(next, error))
			{
				fs::directory_iterator entry(resolved.empty() ? "." : resolved, error);

				for (; entry != fs::directory_iterator(); entry.increment(error))
				{
					if (Runtime_CompareStringsIgnoreCase(entry->path().filename().c_str(), part.c_str()) == 0)
					{
						next = entry->path();
						break;
					}
				}
			}

			resolved = next;
		}

		return resolved;
	}

	fs::path ExecutableFile(const char* name)
	{
		const auto* base = SDL_GetBasePath();

		return base ? NativePath(std::string(base) + name) : fs::path{ };
	}

	std::FILE* OpenAppendFile(const fs::path& path)
	{

		return std::fopen(path.c_str(), "ab");
	}

	bool SyncFile(std::FILE* file)
	{

		return ::fsync(::fileno(file)) == 0;
	}

	std::uint32_t FileLength(std::FILE* file)
	{

		return Runtime_GetFileSize(static_cast<std::uint32_t>(::fileno(file)));
	}

	namespace
	{
		struct DirectorySearch
		{
			fs::directory_iterator entry;
			std::string mask;
		};

		std::atomic<RuntimeNewHandler> allocationFailureHandler{ };
		std::atomic<int> mallocHandlerMode{ };
	}

	RuntimeNewHandler Runtime_SetNewHandler(RuntimeNewHandler handler)
	{

		return allocationFailureHandler.exchange(handler);
	}

	std::int32_t Runtime_SetNewHandlerMode(std::int32_t mode)
	{
		if (mode != 0 && mode != 1)
		{
			errno = EINVAL;
			return -1;
		}

		return mallocHandlerMode.exchange(mode);
	}

	RuntimeNewHandler RuntimePlatform::AllocationFailureHandler(bool requested)
	{

		return (requested || mallocHandlerMode.load()) ? allocationFailureHandler.load() : nullptr;
	}

	// Native process exit runs registered callbacks in reverse order.
	RuntimeOnExitCallback Runtime_RegisterOnExit(RuntimeOnExitCallback callback)
	{
		// One trampoline per registration preserves ordering with other atexit users.
		static std::mutex mutex;
		static std::vector<RuntimeOnExitCallback> callbacks;
		const std::lock_guard<std::mutex> lock(mutex);

		if (!callback)
			return nullptr;

		try
		{
			callbacks.push_back(callback);
		}
		catch (const std::bad_alloc&)
		{
			return nullptr;
		}

		if (std::atexit([]
		                {
			                RuntimeOnExitCallback next;
			                {
				                const std::lock_guard<std::mutex> guard(mutex);
				                next = callbacks.back();
				                callbacks.pop_back();
			                }
			                next();
		                }) != 0)
		{
			callbacks.pop_back();
			return nullptr;
		}

		return callback;
	}

	char* Runtime_DuplicateString(const char* source)
	{

		return ::strdup(source);
	}

	wchar_t* Runtime_DuplicateWideString(const wchar_t* source)
	{

		return ::wcsdup(source);
	}

	std::int32_t Runtime_CompareStringsIgnoreCase(const char* first, const char* second)
	{

		return ::strcasecmp(first, second);
	}

	std::int32_t Runtime_CompareStringsIgnoreCaseN(const char* first, const char* second, std::uint32_t count)
	{

		return ::strncasecmp(first, second, count);
	}

	char* Runtime_LowercaseString(char* text)
	{
		for (char* p = text; *p; ++p)
		{
			*p = static_cast<char>(std::tolower(static_cast<unsigned char>(*p)));
		}

		return text;
	}

	char* Runtime_LongToString(std::int32_t value, char* destination, std::int32_t radix)
	{
		if (radix < 2 || radix > 36)
		{
			errno = EINVAL;
			return nullptr;
		}

		char buffer[33];
		auto end = radix == 10 ? std::to_chars(buffer, buffer + 32, value).ptr
		                       : std::to_chars(buffer, buffer + 32, static_cast<std::uint32_t>(value), radix).ptr;
		*end = '\0';

		return std::strcpy(destination, buffer);
	}

	std::int32_t RuntimePlatform::FormatString(char* destination, std::int32_t capacity, const char* format, va_list arguments)
	{
		// UCRT allows the last character to occupy the terminator slot.
		va_list copy;
		va_copy(copy, arguments);
		const auto length = std::vsnprintf(destination, capacity, format, arguments);

		if (capacity > 0 && length >= capacity)
		{
			std::vector<char> truncated(static_cast<std::size_t>(capacity) + 1);
			std::vsnprintf(truncated.data(), truncated.size(), format, copy);
			std::memcpy(destination, truncated.data(), capacity);
		}

		va_end(copy);

		return length > capacity ? -1 : length;
	}

	char* Runtime_GetLocalTimeString(char* destination)
	{
		const auto now = std::time(nullptr);
		std::tm local{ };

		if (!localtime_r(&now, &local) || !std::strftime(destination, 9, "%H:%M:%S", &local))
			return nullptr;

		return destination;
	}

	std::FILE* RuntimePlatform::OpenStream(const char* fileName, const char* mode)
	{

		return std::fopen(NativePath(fileName).c_str(), mode);
	}

	std::FILE* RuntimePlatform::CreateTemporaryStream()
	{

		return std::tmpfile();
	}

	std::int32_t Runtime_Open(const char* fileName, std::uint32_t flags, std::uint32_t permissions)
	{
		// The engine passes UCRT access, append, create, truncate, exclusive and binary flags.
		int mode = flags & 3;

		if (flags & 0x0008)
			mode |= O_APPEND;

		if (flags & 0x0100)
			mode |= O_CREAT;

		if (flags & 0x0200)
			mode |= O_TRUNC;

		if (flags & 0x0400)
			mode |= O_EXCL;

		return ::open(NativePath(fileName).c_str(), mode | O_CLOEXEC, permissions & 0600);
	}

	std::int32_t Runtime_Close(std::uint32_t descriptor)
	{

		return ::close(descriptor);
	}

	std::int32_t Runtime_Read(std::uint32_t descriptor, void* destination, std::uint32_t byteCount)
	{

		return ::read(descriptor, destination, byteCount);
	}

	std::int32_t Runtime_Write(std::uint32_t descriptor, const void* data, std::uint32_t byteCount)
	{

		return ::write(descriptor, data, byteCount);
	}

	std::uint32_t Runtime_Seek(std::uint32_t descriptor, std::int32_t offset, std::uint32_t origin)
	{
		const auto position = ::lseek(descriptor, offset, origin);

		if (position >= UINT32_MAX)
		{
			errno = EOVERFLOW;
			return UINT32_MAX;
		}

		return static_cast<std::uint32_t>(position);
	}

	std::uint32_t Runtime_GetFileSize(std::uint32_t descriptor)
	{
		struct stat info{ };

		if (::fstat(descriptor, &info) != 0)
			return UINT32_MAX;

		if (info.st_size < 0 || info.st_size >= UINT32_MAX)
		{
			errno = EOVERFLOW;
			return UINT32_MAX;
		}

		return static_cast<std::uint32_t>(info.st_size);
	}

	std::int32_t Runtime_CreateDirectory(const char* path)
	{

		return ::mkdir(NativePath(path).c_str(), 0777);
	}

	std::int32_t Runtime_RemoveFile(const char* fileName)
	{

		return ::unlink(NativePath(fileName).c_str());
	}

	bool Runtime_ReplaceFile(const char* source, const char* destination)
	{
		const auto from = NativePath(source);
		const auto to = NativePath(destination);
		const auto parent = to.has_parent_path() ? to.parent_path() : fs::path(".");
		const int directory = ::open(parent.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC);

		if (directory < 0)
			return false;

		const bool committed = ::rename(from.c_str(), to.c_str()) == 0 && ::fsync(directory) == 0;
		::close(directory);

		return committed;
	}

	std::int32_t Runtime_RenameFile(const char* oldFileName, const char* newFileName)
	{
		auto source = NativePath(oldFileName);
		auto target = NativePath(newFileName);

		return ::renameat2(AT_FDCWD, source.c_str(), AT_FDCWD, target.c_str(), RENAME_NOREPLACE);
	}

	void Runtime_SplitPath(const char* path, char* drive, char* directory, char* baseName, char* extension)
	{
		const std::string name(path);
		const auto prefix = name.size() > 1 && name[1] == ':' ? 2u : 0u;
		const auto file = std::max<std::size_t>(prefix, name.find_last_of("\\/") + 1);
		auto dot = name.find_last_of('.');

		if (dot == std::string::npos || dot < file)
			dot = name.size();

		if (drive)
			std::strcpy(drive, name.substr(0, prefix).c_str());

		if (directory)
			std::strcpy(directory, name.substr(prefix, file - prefix).c_str());

		if (baseName)
			std::strcpy(baseName, name.substr(file, dot - file).c_str());

		if (extension)
			std::strcpy(extension, name.c_str() + dot);
	}

	void Runtime_MakePath(char* path, const char* drive, const char* directory, const char* baseName, const char* extension)
	{
		std::string name;

		if (drive && *drive)
			name = std::string(1, *drive) + ':';

		if (directory && *directory)
		{
			name += directory;

			if (name.back() != '\\' && name.back() != '/')
				name += '\\';
		}

		if (baseName)
			name += baseName;

		if (extension && *extension)
		{
			if (*extension != '.')
				name += '.';

			name += extension;
		}

		std::strcpy(path, name.c_str());
	}

	std::intptr_t Runtime_FindFirst(const char* pattern, RuntimeFindData* result)
	{
		if (!pattern || !result)
		{
			errno = EINVAL;
			return -1;
		}

		std::string name(pattern);
		const auto file = name.find_last_of("\\/") + 1;
		std::error_code error;
		fs::directory_iterator entry(NativePath(file ? name.substr(0, file) : "."), error);

		if (error)
		{
			errno = error.value();
			return -1;
		}

		auto search = std::make_unique<DirectorySearch>();
		search->entry = std::move(entry);
		search->mask = name.substr(file);

		if (search->mask == "*.*")
			search->mask = "*";

		const auto handle = reinterpret_cast<std::intptr_t>(search.get());

		if (Runtime_FindNext(handle, result) != 0)
			return -1;

		search.release();

		return handle;
	}

	std::int32_t Runtime_FindNext(std::intptr_t handle, RuntimeFindData* result)
	{
		if (!result || handle == -1 || !handle)
		{
			errno = EINVAL;
			return -1;
		}

		auto& search = *reinterpret_cast<DirectorySearch*>(handle);
		auto& data = *result;
		std::error_code error;

		while (search.entry != fs::directory_iterator())
		{
			const auto path = search.entry->path();
			search.entry.increment(error);
			const auto name = path.filename().string();

			if (name.size() >= sizeof(data.name) || fnmatch(search.mask.c_str(), name.c_str(), FNM_CASEFOLD))
				continue;

			struct stat info{ };

			if (::stat(path.c_str(), &info) != 0 || info.st_size < 0 || info.st_size >= UINT32_MAX)
				continue;

			data.attrib = S_ISDIR(info.st_mode) ? 0x10u : 0u;
			data.time_create = -1; // POSIX stat has no creation time.
			data.time_write = static_cast<std::int32_t>(info.st_mtime);
			data.time_access = static_cast<std::int32_t>(info.st_atime);
			data.size = static_cast<std::uint32_t>(info.st_size);
			std::strcpy(data.name, name.c_str());
			return 0;
		}

		errno = error ? error.value() : ENOENT;

		return -1;
	}

	std::int32_t Runtime_FindClose(std::intptr_t handle)
	{
		if (!handle || handle == -1)
		{
			errno = EINVAL;
			return -1;
		}

		delete reinterpret_cast<DirectorySearch*>(handle);

		return 0;
	}
}
#endif