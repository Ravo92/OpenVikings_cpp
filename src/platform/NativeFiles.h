#pragma once

#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <string>

namespace NXBasics
{
	// Convert game paths only at the boundary with the host file system.
	std::filesystem::path NativePath(std::string name);
	std::filesystem::path ExecutableFile(const char* name);
	std::FILE* OpenAppendFile(const std::filesystem::path& path);
	// The stream must already be flushed before syncing its file descriptor.
	bool SyncFile(std::FILE* file);
	// Uses the same UINT32_MAX failure sentinel as Runtime_GetFileSize.
	std::uint32_t FileLength(std::FILE* file);
}